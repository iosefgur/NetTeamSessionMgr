"""Render the application icons from their SVG sources.

    python frontend/resources/icons/make_icons.py      (needs: pip install pymupdf)

app.svg    -> app.ico    (embedded in visio_designer.exe, desktop shortcut)
              app_<n>.png (window / taskbar icon, Qt resource :/icons/app_<n>.png)
server.svg -> server.ico (embedded too, as the exe's second icon; server shortcut)
              server_<n>.png

The outputs are committed, so building the client does not need Python.
"""
import struct
from pathlib import Path

import pymupdf

HERE = Path(__file__).resolve().parent
ICO_SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
PNG_SIZES = [16, 24, 32, 48, 64, 128, 256]


def render(svg: bytes, size: int) -> bytes:
    doc = pymupdf.open(stream=svg, filetype="svg")
    page = doc[0]
    zoom = size / page.rect.width
    pix = page.get_pixmap(matrix=pymupdf.Matrix(zoom, zoom), alpha=True)
    assert pix.width == size and pix.height == size, (pix.width, size)
    return pix.tobytes("png")


def write_ico(path: Path, images: dict[int, bytes]) -> None:
    """ICO with PNG-compressed entries (Windows Vista and later)."""
    sizes = sorted(images)
    header = struct.pack("<HHH", 0, 1, len(sizes))
    offset = 6 + 16 * len(sizes)
    entries, blobs = b"", b""
    for s in sizes:
        data = images[s]
        dim = 0 if s >= 256 else s  # 0 means 256
        entries += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(data), offset)
        blobs += data
        offset += len(data)
    path.write_bytes(header + entries + blobs)


def main() -> None:
    for name in ("app", "server"):
        svg = (HERE / f"{name}.svg").read_bytes()
        images = {s: render(svg, s) for s in sorted(set(ICO_SIZES) | set(PNG_SIZES))}
        write_ico(HERE / f"{name}.ico", {s: images[s] for s in ICO_SIZES})
        for s in PNG_SIZES:
            (HERE / f"{name}_{s}.png").write_bytes(images[s])
        print(f"wrote {name}.ico and {len(PNG_SIZES)} PNGs")


if __name__ == "__main__":
    main()
