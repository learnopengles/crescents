#!/usr/bin/env python3
"""Prepare the scanned textures the page loads.

Usage: python3 tools/prepare_textures.py

Reads Poly Haven originals (CC0) from assets/<id>/<id>_{diff,nor_gl,arm}_2k.jpg,
downloaded from
  https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/<id>/<id>_<map>_2k.jpg
and writes platforms/web/assets/<name>_{diff,nor,arm}.webp: the colour and the
normal map (OpenGL convention) at the material's side, ambient occlusion /
roughness / metal at 1024 px.
"""
import os
import shutil
import subprocess
import tempfile

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "assets")
OUT = os.path.join(ROOT, "platforms", "web", "assets")

# (name the page uses, Poly Haven id, side of colour and normal in pixels,
#  WebP quality of diff, nor, arm). Each quality is the lowest whose file is no
#  worse than the earlier JPEG (diff 82, nor 90, arm 80, 4:2:0) on RMS error
#  (mean angle for normals) and SSIM against the resized original, at full and
#  at half size. Half size stands for the mips: colour maps matched at full size
#  alone rendered further from the original than the JPEG once minified.
#  cwebp's sharp RGB to YUV conversion meets that bar with smaller normals and
#  packed maps than Pillow's encoder.
MATERIALS = [
    ("bark", "sakura_bark", 2048, (82, 80, 52)),          # the tree's wood, shrub stems
    ("lawn", "forrest_ground_01", 2048, (75, 53, 47)),    # the floor under the grass
    ("stone", "rock_surface", 2048, (84, 79, 61)),        # the path's flags and setts
    ("gravel", "gravel_floor_02", 2048, (83, 69, 40)),    # round the bench
    ("rock", "mossy_rock", 1024, (74, 82, 67)),           # the boulders
    ("soil", "excavated_soil_wall", 1024, (89, 72, 62)),  # the slab's cut sides
    ("wood", "oak_veneer_01", 1024, (89, 90, 41)),        # the bench's slats
]
# (map in the original's name, map in the output's name)
MAPS = [("diff", "diff"), ("nor_gl", "nor"), ("arm", "arm")]
ARM_SIDE = 1024


def main():
    if not shutil.which("cwebp"):
        raise SystemExit("cwebp not found: install libwebp. See docs/checks.md.")
    os.makedirs(OUT, exist_ok=True)
    total = 0
    for name, source, side, qualities in MATERIALS:
        for (src_map, out_map), quality in zip(MAPS, qualities):
            img = Image.open(os.path.join(SRC, source, f"{source}_{src_map}_2k.jpg")).convert("RGB")
            want = ARM_SIDE if out_map == "arm" else side
            if img.size != (want, want):
                img = img.resize((want, want), Image.LANCZOS)
            path = os.path.join(OUT, f"{name}_{out_map}.webp")
            with tempfile.NamedTemporaryFile(suffix=".png") as png:
                img.save(png.name)
                subprocess.run(["cwebp", "-quiet", "-q", str(quality), "-m", "6", "-sharp_yuv",
                                "-metadata", "none", png.name, "-o", path], check=True)
            size = os.path.getsize(path)
            total += size
            print(f"{name}_{out_map}.webp: {want} x {want}, q{quality}, {size / 1e6:.2f} MB")
    print(f"total: {total / 1e6:.2f} MB")


if __name__ == "__main__":
    try:
        main()
    except FileNotFoundError as error:
        raise SystemExit(f"Missing texture file: {error.filename}. See docs/checks.md for the originals.") from None
