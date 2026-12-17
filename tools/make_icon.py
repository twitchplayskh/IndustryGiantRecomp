#!/usr/bin/env python3
"""Draws assets/launcher.ico and assets/launcher.png (our own art: a factory with smoking
chimneys under an evening sky). Needs Pillow; the .ico is kept in the tree."""
import os
from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
S = 1024
# rounded tile with an evening sky, warm at the horizon
grad = Image.new('RGBA', (S, S))
gd = ImageDraw.Draw(grad)
stops = [(0.0, (30, 38, 84)), (0.55, (150, 84, 110)), (0.8, (255, 150, 84)), (1.0, (255, 196, 120))]
for y in range(S):
    t = y / S
    for (t0, c0), (t1, c1) in zip(stops, stops[1:]):
        if t0 <= t <= t1:
            k = (t - t0) / (t1 - t0)
            gd.line([(0, y), (S, y)], fill=(*[int(c0[i] + (c1[i] - c0[i]) * k) for i in range(3)], 255))
            break
mask = Image.new('L', (S, S), 0)
ImageDraw.Draw(mask).rounded_rectangle([40, 40, S - 40, S - 40], radius=220, fill=255)
art = grad.copy()

# smoke: soft grey puffs rising from the two chimneys, drifting right
smoke = Image.new('RGBA', (S, S), (0, 0, 0, 0))
sd = ImageDraw.Draw(smoke)
for cx, top in ((330, 330), (560, 250)):
    for k in range(7):
        r = 34 + k * 14
        x, y = cx + k * 34, top - k * 48
        sd.ellipse([x - r, y - r, x + r, y + r], fill=(225, 222, 230, 215 - k * 24))
smoke = smoke.filter(ImageFilter.GaussianBlur(14))
art.alpha_composite(smoke)

d = ImageDraw.Draw(art)
dark, mid, light, win = (34, 30, 44, 255), (58, 52, 70, 255), (84, 76, 98, 255), (255, 206, 110, 255)
# chimneys with a red band
for x0, w, top in ((300, 60, 340), (530, 66, 260)):
    d.rectangle([x0, top, x0 + w, 700], fill=mid)
    d.rectangle([x0 - 8, top - 18, x0 + w + 8, top + 6], fill=dark)
    d.rectangle([x0, top + 40, x0 + w, top + 70], fill=(200, 64, 60, 255))
# factory hall with a saw-tooth roof
base_y = 860
d.rectangle([150, 620, 880, base_y], fill=dark)
for k in range(5):
    x = 150 + k * 146
    d.polygon([(x, 620), (x + 146, 620), (x + 146, 540)], fill=mid)
    d.polygon([(x + 146, 540), (x + 146, 620), (x + 120, 620)], fill=light)
# lit windows
for row in range(2):
    for col in range(8):
        x, y = 190 + col * 84, 660 + row * 90
        d.rectangle([x, y, x + 46, y + 54], fill=win)
# ground
d.rectangle([40, base_y, S - 40, S - 40], fill=(26, 24, 34, 255))
d.rectangle([40, base_y, S - 40, base_y + 10], fill=(70, 62, 84, 255))

img = Image.new('RGBA', (S, S), (0, 0, 0, 0))
img.paste(art, (0, 0), mask)
os.makedirs(os.path.join(ROOT, 'assets'), exist_ok=True)
img.resize((256, 256), Image.LANCZOS).save(os.path.join(ROOT, 'assets', 'launcher.png'))
img.save(os.path.join(ROOT, 'assets', 'launcher.ico'), sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
print('wrote assets/launcher.ico and assets/launcher.png')
