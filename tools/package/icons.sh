#!/usr/bin/env bash
# Regenerates the committed icon files from deploy/icons/clack.svg. Run it on
# macOS (iconutil makes the .icns) after changing the SVG:
#
#   brew install imagemagick
#   tools/package/icons.sh
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
icons="${root}/deploy/icons"
stage="$(mktemp -d)"
trap 'rm -rf "${stage}"' EXIT

# One 2048 px master (the SVG is 512 px at 96 dpi), scaled down per size.
master="${stage}/master.png"
magick -background none -density 384 "${icons}/clack.svg" "${master}"

render() {  # <pixels> <out.png>
    magick "${master}" -resize "$1x$1" -strip -define png:color-type=6 "$2"
}

render 256 "${icons}/clack-256.png"
render 512 "${icons}/clack-512.png"

for px in 16 24 32 48 64 128 256; do
    render "${px}" "${stage}/${px}.png"
done
# PNG-compressed entries (Windows Vista and newer): ImageMagick would store
# them uncompressed and add 350 KB to clack.exe.
python3 - "${stage}" "${icons}/clack.ico" <<'PY'
import struct, sys
stage, out = sys.argv[1:]
sizes = [16, 24, 32, 48, 64, 128, 256]
images = [open(f"{stage}/{px}.png", "rb").read() for px in sizes]
offset = 6 + 16 * len(sizes)
head = struct.pack("<HHH", 0, 1, len(sizes))
for px, data in zip(sizes, images):
    head += struct.pack("<BBBBHHII", px % 256, px % 256, 0, 0, 1, 32, len(data), offset)
    offset += len(data)
open(out, "wb").write(head + b"".join(images))
PY

iconset="${stage}/clack.iconset"
mkdir -p "${iconset}"
for px in 16 32 128 256 512; do
    render "${px}" "${iconset}/icon_${px}x${px}.png"
    render $((px * 2)) "${iconset}/icon_${px}x${px}@2x.png"
done
iconutil -c icns -o "${icons}/clack.icns" "${iconset}"
ls -la "${icons}"
