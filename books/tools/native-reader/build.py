"""Build the isolated readers for Linux hosts or the target cross toolchain.

Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit
3b450a4a35 (sonix-player/tools/native-reader/build.py); adapted for the books
addon: output into the addon assets/bin, glibc 2.16 check, local uvx cmake
fallback and no release zip."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import zipfile

HERE = Path(__file__).resolve().parent
ADDON = HERE.parents[1]
REPO = HERE.parents[2]
PLAYER = REPO / "sonix-player" / "sonix-player"
SOURCES = json.loads((HERE / "sources.json").read_text())


def run(*args, cwd=None, env=None):
    print("+", " ".join(map(str, args)), flush=True)
    subprocess.run(list(map(str, args)), cwd=cwd, env=env, check=True)


def checkout(name, spec, work):
    source = work / "src" / (name + "-" + spec["commit"][:12])
    if not (source / ".git").exists():
        source.mkdir(parents=True, exist_ok=True)
        run("git", "init", source)
        run("git", "-C", source, "remote", "add", "origin", spec["url"])
        run("git", "-C", source, "fetch", "--depth=1", "origin", spec["commit"])
        run("git", "-C", source, "checkout", "--detach", "FETCH_HEAD")
    actual = subprocess.check_output(["git", "-C", str(source), "rev-parse", "HEAD"], text=True).strip()
    if actual != spec["commit"]:
        raise ValueError("native source pin mismatch: " + name)
    if spec.get("recursive"):
        run("git", "-C", source, "submodule", "update", "--init", "--recursive", "--depth=1")
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=("host", "target"), default="host")
    parser.add_argument("--work", type=Path, default=REPO / "build" / "native-books")
    parser.add_argument("--output", type=Path, default=None)
    parser.add_argument("--jobs", type=int, default=2)
    args = parser.parse_args()
    if args.output is None:
        args.output = (ADDON / "assets" / "bin") if args.target == "target" else (REPO / "build" / "host" / "books-native")
    work, output = args.work.resolve(), args.output.resolve()
    build = work / args.target
    prefix = build / "prefix"
    prefix.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    cpu_flags = []
    compiler = None
    if args.target == "target":
        compiler = PLAYER / "rockbox-toolchain/bin/mipsel-rockbox-linux-gnu-"
        cc, cxx, ar, strip, ranlib = (str(compiler) + tool for tool in ("gcc", "g++", "ar", "strip", "ranlib"))
        if not Path(cc).is_file():
            raise ValueError("restore/build the existing player cross toolchain first")
        env["PATH"] = str(Path(cc).parent) + os.pathsep + env.get("PATH", "")
        cpu_flags = ["-march=mips32r2", "-mno-madd4", "-mplt", "-include", str(PLAYER / "src/system/core/glibc_compat.h")]
    else:
        cc, cxx, ar, strip, ranlib = "gcc", "g++", "ar", "strip", "ranlib"
    flags = " ".join(["-Os", "-ffunction-sections", "-fdata-sections"] + cpu_flags)
    cmake_bin = ["cmake"] if shutil.which("cmake") else (["uvx", "cmake"] if shutil.which("uvx") else ["cmake"])
    sources = {name: checkout(name, spec, work) for name, spec in SOURCES.items()}

    archive_build = build / "archive"
    options = ["OPENSSL", "MBEDTLS", "NETTLE", "CNG", "MD", "ZLIB", "BZip2", "LIBB2", "LZMA", "ZSTD", "LZ4", "LZO", "LIBXML2", "EXPAT", "ICONV", "ACL", "XATTR", "TEST", "TAR", "CPIO", "CAT", "UNZIP"]
    cmake = [*cmake_bin, "-S", sources["libarchive"], "-B", archive_build,
             "-DCMAKE_BUILD_TYPE=MinSizeRel", "-DCMAKE_INSTALL_PREFIX=" + str(prefix),
             "-DBUILD_SHARED_LIBS=OFF", "-DCMAKE_C_COMPILER=" + cc, "-DCMAKE_C_FLAGS=" + flags]
    cmake += ["-DENABLE_" + name + "=OFF" for name in options]
    if args.target == "target":
        # Link feature probes with the target compiler. Static-only probes can
        # incorrectly report missing libc functions and host libraries present.
        (archive_build / "CMakeCache.txt").unlink(missing_ok=True)
        # The cross sysroot is newer than the R1 runtime. In particular
        # explicit_bzero was detected by the failed build but was introduced
        # in glibc 2.25. Use libarchive's own portable secure-zero fallback.
        cmake += ["-DHAVE_EXPLICIT_BZERO=OFF",
                  "-DCMAKE_SYSTEM_NAME=Linux", "-DCMAKE_SYSTEM_PROCESSOR=mipsel",
                  "-DCMAKE_FIND_ROOT_PATH=" + str(prefix) + ";" + str(PLAYER / "rockbox-toolchain/mipsel-rockbox-linux-gnu/sysroot"),
                  "-DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY", "-DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY",
                  "-DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY"]
    run(*cmake, env=env)
    run(*cmake_bin, "--build", archive_build, "--parallel", args.jobs, env=env)
    run(*cmake_bin, "--install", archive_build, env=env)

    mobi = sources["libmobi"]
    if not (mobi / "configure").exists():
        run("autoreconf", "-fi", cwd=mobi, env=env)
    mobi_build = build / "mobi"
    mobi_build.mkdir(parents=True, exist_ok=True)
    mobi_env = dict(env, CC=cc, AR=ar, RANLIB=ranlib, CFLAGS=flags)
    if not (mobi_build / "Makefile").exists():
        options = [str(mobi / "configure"), "--prefix=" + str(prefix), "--disable-shared", "--enable-static",
                   "--enable-tools-static", "--disable-encryption", "--with-zlib=no", "--with-libxml2=no"]
        if args.target == "target":
            options.append("--host=mipsel-rockbox-linux-gnu")
        run(*options, cwd=mobi_build, env=mobi_env)
    run("make", "-j" + str(args.jobs), cwd=mobi_build, env=mobi_env)
    run("make", "install", cwd=mobi_build, env=mobi_env)

    mupdf = sources["mupdf"]
    common = ["build=small", "build_prefix=sonix-books-" + args.target + "-", "tofu=yes", "tofu_cjk=yes",
              "mujs=no", "brotli=no", "extract=no", "archive=yes", "HAVE_X11=no", "HAVE_GLUT=no", "HAVE_CURL=no", "HAVE_LIBCRYPTO=no",
              "USE_SYSTEM_LIBS=no", "HAVE_SYS_LIBARCHIVE=yes", "SYS_LIBARCHIVE_CFLAGS=-I" + str(prefix / "include"),
              "SYS_LIBARCHIVE_LIBS=" + str(prefix / "lib/libarchive.a")]
    if args.target == "target":
        # MuPDF otherwise uses the build host's ld to wrap raw font files.
        # Compile generated C resources with the target compiler instead.
        common.append("HAVE_OBJCOPY=no")
        marker = build / "portable-font-objects-v1"
        if not marker.exists():
            for old in (mupdf / "build").glob("sonix-books-target-*"):
                for pattern in ("**/*.cff.o", "**/*.otf.o", "**/*.ttf.o", "**/*.ttc.o", "**/*.zip.o"):
                    for obj in old.glob(pattern):
                        obj.unlink()
                for name in ("libmupdf.a", "source/fitz/noto.o", "source/fitz/hyphen.o"):
                    (old / name).unlink(missing_ok=True)
            marker.write_text("C resource objects use the R1 compiler.\n")
    run("make", "generate", "-j" + str(args.jobs), *common, "CC=gcc", "CXX=g++", "AR=ar", "RANLIB=ranlib", cwd=mupdf, env=env)
    extra = flags + " -DFZ_ENABLE_ICC=0 -DFZ_ENABLE_SPOT_RENDERING=0 -DFZ_PLOTTERS_CMYK=0 -DFZ_ENABLE_OCR_OUTPUT=0 -DFZ_ENABLE_ODT_OUTPUT=0"
    run("make", "libs", "-j" + str(args.jobs), *common, "CC=" + cc, "CXX=" + cxx, "AR=" + ar, "RANLIB=" + ranlib,
        "XCFLAGS=" + extra, "XCXXFLAGS=" + extra, cwd=mupdf, env=env)
    mupdf_lib = mupdf / ("build/sonix-books-" + args.target + "-small-tofu-tofu_cjk-archive")
    if not (mupdf_lib / "libmupdf.a").exists():
        matches = list((mupdf / "build").glob("sonix-books-" + args.target + "-*/libmupdf.a"))
        if len(matches) != 1:
            raise ValueError("could not identify pinned MuPDF output")
        mupdf_lib = matches[0].parent
    tools = output
    tools.mkdir(parents=True, exist_ok=True)
    obj = build / "booktool.o"
    run(cc, "-std=c11", "-Wall", "-Wextra", "-Werror", *flags.split(), "-I" + str(ADDON), "-I" + str(mupdf / "include"),
        "-I" + str(prefix / "include"), "-c", HERE / "booktool.c", "-o", obj, env=env)
    static_cxx = ["-static-libstdc++", "-static-libgcc"] if args.target == "target" else []
    run(cxx, "-Wl,--gc-sections", *static_cxx, *cpu_flags, obj,
        mupdf_lib / "libmupdf.a", mupdf_lib / "libmupdf-third.a", prefix / "lib/libarchive.a", prefix / "lib/libmobi.a",
        "-lm", "-lpthread", "-ldl", "-o", tools / "sonix_booktool", env=env)
    shutil.copy2(prefix / "bin/mobitool", tools / "mobitool")
    run(strip, tools / "sonix_booktool", tools / "mobitool", env=env)
    for name, source in sources.items():
        for filename in source.rglob("*"):
            relative = filename.relative_to(source)
            if any(p in {".git", "build"} for p in relative.parts) or not filename.is_file():
                continue
            if filename.name.upper().startswith(("COPYING", "LICENSE", "NOTICE", "OFL")):
                destination = tools / "licenses" / name / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(filename, destination)
    own_source = tools / "source"
    own_source.mkdir(parents=True, exist_ok=True)
    # .txt suffix keeps the addon Makefile's wildcard from compiling the
    # packaged copy as an addon source.
    for filename in ("booktool.c", "build.py", "sources.json"):
        shutil.copy2(HERE / filename, own_source / (filename + ".txt"))
    metadata = {"protocol": "BK01", "target": args.target, "sources": SOURCES, "binaries": {},
                "sonix_source": "https://github.com/lilblock1/Sonix-Books/tree/" + os.environ.get("GITHUB_SHA", "codex/common-book-formats")}
    for filename in (tools / "sonix_booktool", tools / "mobitool"):
        metadata["binaries"][filename.name] = {"sha256": hashlib.sha256(filename.read_bytes()).hexdigest(), "bytes": filename.stat().st_size}
    (tools / "native-reader-sources.json").write_text(json.dumps(metadata, indent=2) + "\n")
    if args.target == "target":
        import re
        report = subprocess.check_output([str(compiler) + "readelf", "--dyn-syms", "-W", str(tools / "sonix_booktool")], text=True)
        newer = sorted({tuple(map(int, v)) for v in re.findall(r"GLIBC_(\d+)\.(\d+)", report) if tuple(map(int, v)) > (2, 16)})
        if newer:
            raise ValueError("sonix_booktool requires newer glibc: " + ", ".join("%d.%d" % v for v in newer))
        report = subprocess.check_output([str(compiler) + "readelf", "--dyn-syms", "-W", str(tools / "mobitool")], text=True)
        newer = sorted({tuple(map(int, v)) for v in re.findall(r"GLIBC_(\d+)\.(\d+)", report) if tuple(map(int, v)) > (2, 16)})
        if newer:
            raise ValueError("mobitool requires newer glibc: " + ", ".join("%d.%d" % v for v in newer))
    print(json.dumps(metadata, indent=2))


if __name__ == "__main__":
    main()
