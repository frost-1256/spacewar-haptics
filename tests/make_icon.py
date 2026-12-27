# SPDX-License-Identifier: MIT
"""Draws src/studio/studio.ico (needs Pillow). The result is checked in."""
import sys
from PIL import Image, ImageDraw

N = 1024
WHITE = (244, 248, 255, 255)
image = Image.new("RGBA", (N, N))
draw = ImageDraw.Draw(image)
draw.rounded_rectangle((20, 20, N - 20, N - 20), 220, fill=(0, 0, 0, 255), outline=(70, 76, 85, 255), width=16)
for x, half in ((190, 90), (330, 190), (694, 190), (834, 90)):     # the motor between two waves
    draw.rounded_rectangle((x - 36, 512 - half, x + 36, 512 + half), 36, fill=WHITE)
draw.ellipse((512 - 84, 512 - 84, 512 + 84, 512 + 84), fill=(215, 25, 33, 255))
image.save(sys.argv[1], sizes=[(s, s) for s in (16, 20, 24, 32, 48, 64, 128, 256)])
