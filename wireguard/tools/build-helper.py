#!/usr/bin/env python3
"""Build the WireGuard SOCKS5 helper (wireproxy) from its pinned source.

The helper is a Go program. For the device it is a static linux/mipsle
softfloat binary placed in wireguard/assets/bin/wireproxy (never committed);
for the simulator it is a host binary in build/host/wireguard-native/wireproxy.

Source: windtf/wireproxy, master, commit e00074911d2e8b23bac6b74703fa1a2b522cff2b
(ISC). See wireguard/tools/sources.json and wireguard/NOTICE.md.

Go: the player's docker image has no Go compiler, so when a suitable Go (1.25.x)
is not on PATH this script fetches the pinned go1.25.7 toolchain (checksum
verified) into the build work directory. Nothing is installed system-wide.
Go 1.26+ is deliberately NOT used: its crypto/internal/fips140/drbg.memory
adds a 32 MiB .noptrbss to every binary that pulls crypto/rand, and on this
57 MiB board the kernel kills the process at startup. wireproxy's go.mod asks
for go 1.26; the build lowers that directive to 1.25.0 (the code builds and
runs unchanged under 1.25.7).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
ADDON = HERE.parent
REPO = HERE.parents[1]
SOURCES = json.loads((HERE / "sources.json").read_text())
WIREPROXY = SOURCES["wireproxy"]
GO_VERSION = SOURCES["go_toolchain"]

# Pinned Go toolchain archives: https://go.dev/dl/?mode=json&include=all
GO_DOWNLOADS = {
    "linux-amd64": {
        "url": "https://go.dev/dl/go1.25.7.linux-amd64.tar.gz",
        "sha256": "12e6d6a191091ae27dc31f6efc630e3a3b8ba409baf3573d955b196fdf086005",
        "bytes": 59768749,
    },
    "linux-arm64": {
        "url": "https://go.dev/dl/go1.25.7.linux-arm64.tar.gz",
        "sha256": "ba611a53534135a81067240eff9508cd7e256c560edd5d8c2fef54f083c07129",
        "bytes": 57276329,
    },
}

# Only Go 1.25.x: Go 1.26+ adds a 32 MiB .noptrbss to crypto/rand binaries
# (FIPS drbg scratch memory), which this 57 MiB board cannot load.
MIN_GO = (1, 25)
MAX_GO = (1, 25)


def run(*args, cwd=None, env=None):
    print("+", " ".join(str(a) for a in args), flush=True)
    subprocess.run([str(a) for a in args], cwd=cwd, env=env, check=True)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def parse_go_version(text: str) -> tuple[int, int]:
    # e.g. "go version go1.27.5-X:nodwarf5 linux/amd64" or "go version go1.26.12 linux/amd64"
    for word in text.split():
        if word.startswith("go") and not word.startswith("go1."):
            continue
        if word.startswith("go") and len(word) >= 4 and word[2].isdigit():
            version = word[2:]
            parts = version.split(".")[:2]
            digits = []
            for part in parts:
                num = ""
                for ch in part:
                    if ch.isdigit():
                        num += ch
                    else:
                        break
                if num:
                    digits.append(int(num))
            if len(digits) >= 2:
                return digits[0], digits[1]
    return (0, 0)


def go_is_suitable(exe: str) -> tuple[bool, str, tuple[int, int]]:
    try:
        out = subprocess.check_output([exe, "version"], text=True, stderr=subprocess.STDOUT).strip()
    except (OSError, subprocess.CalledProcessError):
        return False, "", (0, 0)
    ver = parse_go_version(out)
    return MIN_GO <= ver <= MAX_GO, out, ver


def download(url: str, dest: Path, expected_bytes: int, expected_sha: str) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    part = dest.with_suffix(dest.suffix + ".part")
    print(f"+ download {url}", flush=True)

    wget = shutil.which("wget")
    curl = shutil.which("curl")
    if wget:
        # Same recipe the other long downloads in CI use: resume, retry and a
        # read timeout so a stalled foreign host does not hang the job.
        subprocess.run([wget, "-c", "-t", "5", "-T", "60", "-nv", "-O", str(part), url], check=True)
    elif curl:
        subprocess.run([curl, "-fL", "--retry", "3", "-C", "-", "-o", str(part), url], check=True)
    else:
        last_error: Exception | None = None
        for attempt in range(4):
            try:
                req = urllib.request.Request(url, headers={"User-Agent": "sonix-wireguard-helper-build/1"})
                with urllib.request.urlopen(req, timeout=120) as resp, part.open("wb") as f:
                    while True:
                        chunk = resp.read(1024 * 256)
                        if not chunk:
                            break
                        f.write(chunk)
                last_error = None
                break
            except Exception as e:  # noqa: BLE001 - retried, then reported
                last_error = e
                if attempt < 3:
                    time.sleep(2 * (attempt + 1))
        if last_error is not None:
            part.unlink(missing_ok=True)
            raise last_error

    size = part.stat().st_size
    if expected_bytes and size != expected_bytes:
        part.unlink(missing_ok=True)
        raise RuntimeError(f"Go download size mismatch: got {size}, expected {expected_bytes}")
    digest = sha256_file(part)
    if digest != expected_sha:
        part.unlink(missing_ok=True)
        raise RuntimeError(f"Go download sha256 mismatch: got {digest}, expected {expected_sha}")
    part.replace(dest)


def ensure_go(work: Path, explicit: str | None) -> tuple[str, str, bool]:
    """Returns (go executable, version line, is_system_toolchain)."""
    candidate = explicit or os.environ.get("WIREGUARD_GO") or shutil.which("go")
    if candidate:
        ok, out, ver = go_is_suitable(candidate)
        if ok:
            return candidate, out, True
        if explicit or os.environ.get("WIREGUARD_GO"):
            raise RuntimeError(f"{candidate} is Go {ver[0]}.{ver[1]}, need 1.25.x (1.26+ FIPS BSS too big for the device)")

    arch = platform.machine()
    arch_map = {"x86_64": "amd64", "amd64": "amd64", "aarch64": "arm64", "arm64": "arm64"}
    key = f"linux-{arch_map.get(arch, arch)}"
    pin = GO_DOWNLOADS.get(key)
    if not pin:
        raise RuntimeError(f"no pinned Go toolchain for {key}; install Go >= 1.26 or set WIREGUARD_GO")

    toolchain = work / f"toolchain-{GO_VERSION}-{key}"
    go_bin = toolchain / "bin" / "go"
    if go_bin.is_file():
        ok, out, _ = go_is_suitable(str(go_bin))
        if ok:
            return str(go_bin), out, False

    archive = work / "downloads" / pin["url"].rsplit("/", 1)[-1]
    if not archive.is_file() or sha256_file(archive) != pin["sha256"]:
        download(pin["url"], archive, pin["bytes"], pin["sha256"])

    tmp = work / (toolchain.name + ".extracting")
    if tmp.exists():
        shutil.rmtree(tmp)
    tmp.mkdir(parents=True)
    print(f"+ extract {archive}", flush=True)
    with tarfile.open(archive, "r:gz") as tar:
        tar.extractall(tmp)
    if toolchain.exists():
        shutil.rmtree(toolchain)
    (tmp / "go").replace(toolchain)
    tmp.rmdir()
    if not go_bin.is_file():
        raise RuntimeError(f"Go toolchain extracted without {go_bin}")
    ok, out, ver = go_is_suitable(str(go_bin))
    if not ok:
        raise RuntimeError(f"downloaded Go is {ver[0]}.{ver[1]}, need 1.25.x")
    return str(go_bin), out, False


def checkout_source(work: Path) -> Path:
    source = work / "src" / ("wireproxy-" + WIREPROXY["commit"][:12])
    if not (source / ".git").exists():
        source.mkdir(parents=True, exist_ok=True)
        run("git", "init", source)
        run("git", "-C", source, "remote", "add", "origin", WIREPROXY["url"])
        run("git", "-C", source, "fetch", "--depth=1", "origin", WIREPROXY["commit"])
        run("git", "-C", source, "checkout", "--detach", "FETCH_HEAD")
    actual = subprocess.check_output(["git", "-C", str(source), "rev-parse", "HEAD"], text=True).strip()
    if actual != WIREPROXY["commit"]:
        raise RuntimeError(f"wireproxy source pin mismatch: {actual} != {WIREPROXY['commit']}")
    return source


# Small memory patches for the 57 MiB board, applied through Go's -overlay so
# no module cache file is modified. wireguard-go allocates one 64 KB message
# buffer per packet in a receive batch (IdealBatchSize=128 => 8 MB of heap
# touched under load) and go-socks5's buffer pool is sized 256 KB per
# connection by wireproxy. Both are oversized for a ~50 KB/s tunnel.
HELPER_PATCHES = [
    (
        "golang.zx2c4.com/wireguard",
        "conn/conn.go",
        "IdealBatchSize = 128 // maximum number of packets handled per read and write",
        "IdealBatchSize = 8 // maximum number of packets handled per read and write",
    ),
    (
        "golang.zx2c4.com/wireguard",
        "device/queueconstants_default.go",
        "QueueOutboundSize          = 1024",
        "QueueOutboundSize          = 64",
    ),
    (
        "golang.zx2c4.com/wireguard",
        "device/queueconstants_default.go",
        "QueueInboundSize           = 1024",
        "QueueInboundSize           = 64",
    ),
    (
        "golang.zx2c4.com/wireguard",
        "device/queueconstants_default.go",
        "QueueHandshakeSize         = 1024",
        "QueueHandshakeSize         = 16",
    ),
    (
        None,  # wireproxy's own checkout
        "routine.go",
        "socks5.WithBufferPool(bufferpool.NewPool(256 * 1024))",
        "socks5.WithBufferPool(bufferpool.NewPool(4 * 1024))",
    ),
]


def make_patch_overlay(work: Path, source: Path, go_exe: str, env: dict[str, str]) -> Path:
    """Builds a go -overlay JSON that swaps in the memory-capped copies.

    Go refuses -overlay replacements beneath GOMODCACHE, so dependencies are
    vendored into the build checkout first and the vendor copies are patched.
    """
    run(go_exe, "mod", "vendor", cwd=source, env=env)
    overlay_dir = work / "overlay"
    overlay_dir.mkdir(parents=True, exist_ok=True)
    replace: dict[str, str] = {}
    for index, (mod, rel, old, new) in enumerate(HELPER_PATCHES):
        base = source if mod is None else source / "vendor" / mod
        target = (base / rel).resolve()
        if str(target) in replace:
            # Several replacements may touch the same file: start from the
            # copy produced by the earlier one.
            target_for_read = Path(replace[str(target)])
        else:
            target_for_read = target
        text = target_for_read.read_text()
        if old not in text:
            if new in text:
                patched = text
            else:
                raise RuntimeError(f"helper patch target missing in {target}: {old!r}")
        else:
            patched = text.replace(old, new, 1)
        if new not in patched:
            raise RuntimeError(f"helper patch did not apply in {target}: {old!r}")
        dest = overlay_dir / f"{index}-{target.name}"
        dest.write_text(patched)
        replace[str(target)] = str(dest.resolve())
    overlay = overlay_dir / "overlay.json"
    overlay.write_text(json.dumps({"Replace": replace}, indent=2) + "\n")
    return overlay


def check_elf_header(path: Path, target: str) -> None:
    head = path.read_bytes()[:64]
    if head[:4] != b"\x7fELF":
        raise RuntimeError(f"{path} is not an ELF binary")
    elf_class = head[4]  # 1 = 32-bit, 2 = 64-bit
    endian = head[5]  # 1 = little
    e_machine = int.from_bytes(head[18:20], "little" if endian == 1 else "big")
    if target == "target":
        if elf_class != 1 or endian != 1 or e_machine != 8:
            raise RuntimeError(f"{path} is not a 32-bit little-endian MIPS executable")
    elif endian != 1:
        raise RuntimeError(f"{path} is not a little-endian executable")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=("host", "target"), default="host")
    parser.add_argument("--work", type=Path, default=REPO / "build" / "native-wireguard")
    parser.add_argument("--output", type=Path, default=None)
    parser.add_argument("--go", default=None, help="Go executable to use (default: go on PATH, else pinned download)")
    args = parser.parse_args()

    if args.output is None:
        args.output = (ADDON / "assets" / "bin") if args.target == "target" else (REPO / "build" / "host" / "wireguard-native")
    work = args.work.resolve()
    output = args.output.resolve()
    work.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)

    source = checkout_source(work)
    go_exe, go_version_line, system_go = ensure_go(work, args.go)

    env = os.environ.copy()
    env["CGO_ENABLED"] = "0"
    # wireproxy's go.mod asks for go 1.26; lower it for the pinned 1.25.x build.
    run(go_exe, "mod", "edit", "-go=1.25.0", cwd=source, env=env)
    env["GOOS"] = "linux"
    env["GOTOOLCHAIN"] = "local"
    env["GOCACHE"] = str(work / "gocache")
    env.setdefault("GOPROXY", "https://proxy.golang.org,direct")
    if not system_go:
        env["GOMODCACHE"] = str(work / "gomodcache")
    if args.target == "target":
        env["GOARCH"] = "mipsle"
        env["GOMIPS"] = "softfloat"
    else:
        env["GOARCH"] = "amd64" if platform.machine() in ("x86_64", "amd64") else "arm64"
        env.pop("GOMIPS", None)

    overlay = make_patch_overlay(work, source, go_exe, env)

    binary = output / "wireproxy"
    cmd = [
        go_exe,
        "build",
        "-mod=vendor",
        "-overlay",
        str(overlay),
        "-trimpath",
        "-buildvcs=false",
        "-ldflags",
        f"-s -w -X main.version={WIREPROXY['commit'][:8]}",
        "-o",
        str(binary),
        "./cmd/wireproxy",
    ]
    run(*cmd, cwd=source, env=env)
    binary.chmod(0o755)
    check_elf_header(binary, args.target)

    licenses = output / "licenses" / "wireproxy"
    licenses.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source / "LICENSE", licenses / "LICENSE")

    metadata = {
        "helper": "wireproxy",
        "source": {
            "repository": WIREPROXY["url"],
            "branch": WIREPROXY["branch"],
            "commit": WIREPROXY["commit"],
            "license": WIREPROXY["license"],
        },
        "target": args.target,
        "go": go_version_line,
        "binary": {
            "file": binary.name,
            "bytes": binary.stat().st_size,
            "sha256": sha256_file(binary),
        },
    }
    (output / "wireguard-helper-sources.json").write_text(json.dumps(metadata, indent=2) + "\n")
    print(json.dumps(metadata, indent=2))


if __name__ == "__main__":
    main()
