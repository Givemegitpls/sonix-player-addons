# Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon:
# host-side generator for the atelier PNG -> ARGB8888 C icon descriptors.
#!/usr/bin/env python3
"""Generate the Arcade card icon descriptors from the Ribbon-UI PNGs.

The fork's own tools/svg_to_lvgl.py turns the 404x404 atelier PNGs into 56x56
ARGB8888 lv_image_dsc_t tables. The addon carries the same PNGs in assets/icons
and this script writes the same shape of data into src/gui/arcade/arcade_icons.c
so the build compiles them into addon.so without any runtime PNG decoding.

Run from the addon's folder:  python3 tools/gen_icons.py
Requires Pillow (host-only; the addon build does not run this script).
"""

from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
ICON_DIR = ROOT / "assets" / "icons"
OUT_C = ROOT / "src" / "gui" / "arcade" / "arcade_icons.c"
OUT_H = ROOT / "src" / "gui" / "arcade" / "arcade_icons.h"
SIZE = 56

# Asset filename, descriptor name.  Kept in step with the fork's atelier icons
# we use: block mosaic (blockblast), breakwater, prism, ribbondrop, towerblast
# and word.  The games tile icon is addon/icon.png and not baked into the .so.
ICONS = [
    ("atelier-blockblast.png", "arcade_icon_blockblast"),
    ("atelier-breakwater.png", "arcade_icon_breakwater"),
    ("atelier-prism.png", "arcade_icon_prism"),
    ("atelier-ribbondrop.png", "arcade_icon_ribbondrop"),
    ("atelier-towerblast.png", "arcade_icon_towerblast"),
    ("atelier-word.png", "arcade_icon_word"),
]

PROVENANCE = (
    "// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon:\n"
    "// ARGB8888 card icons generated from the fork's assets/icons/atelier-*.png at 56x56\n"
    "// (the same sizes its tools/svg_to_lvgl.py emits), by tools/gen_icons.py.\n"
)


def c_array(data: bytes) -> str:
    lines = []
    for i in range(0, len(data), 12):
        lines.append("\t" + ", ".join("0x%02x" % b for b in data[i : i + 12]) + ",")
    return "\n".join(lines)


def render(path: Path, size: int) -> bytes:
    with Image.open(path) as source:
        image = source.convert("RGBA")
        if image.size != (size, size):
            image = image.resize((size, size), Image.Resampling.LANCZOS)
        raw = image.tobytes()
    out = bytearray()
    for i in range(0, len(raw), 4):
        # LVGL ARGB8888 in memory is blue, green, red, alpha.
        out += bytes((raw[i + 2], raw[i + 1], raw[i], raw[i + 3]))
    return bytes(out)


def main() -> None:
    c_parts = [PROVENANCE, "#include \"arcade_icons.h\"\n"]
    h_parts = [
        PROVENANCE.rstrip(),
        "",
        "#ifndef ARCADE_ICONS_H",
        "#define ARCADE_ICONS_H",
        "",
        "#include \"lvgl/lvgl.h\"",
        "",
    ]
    for filename, name in ICONS:
        path = ICON_DIR / filename
        if not path.exists():
            raise SystemExit(f"missing icon: {path}")
        data = render(path, SIZE)
        c_parts.append(
            f"// {filename}, {SIZE}x{SIZE}\n"
            f"static const uint8_t {name}_data[] = {{\n{c_array(data)}\n}};\n\n"
            f"const lv_image_dsc_t {name} = {{\n"
            f"\t.header = {{\n"
            f"\t\t.magic = LV_IMAGE_HEADER_MAGIC,\n"
            f"\t\t.cf = LV_COLOR_FORMAT_ARGB8888,\n"
            f"\t\t.w = {SIZE},\n"
            f"\t\t.h = {SIZE},\n"
            f"\t\t.stride = {SIZE * 4},\n"
            f"\t}},\n"
            f"\t.data_size = sizeof({name}_data),\n"
            f"\t.data = {name}_data,\n"
            f"}};\n"
        )
        h_parts.append(f"extern const lv_image_dsc_t {name};")
    h_parts += ["", "#endif // ARCADE_ICONS_H", ""]

    OUT_C.write_text("\n".join(c_parts))
    OUT_H.write_text("\n".join(h_parts))
    print(f"wrote {OUT_C.relative_to(ROOT)} and {OUT_H.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
