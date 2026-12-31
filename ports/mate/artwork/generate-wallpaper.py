#!/usr/bin/env python3
# Original artwork for the dreamyOS project.
"""Draw dreamyOS Night on a 480x270 grid and export integer-scaled PNGs.

Requires Pillow only when regenerating the artwork. Desktop builds install
the committed PNG and do not need an image generator or extra Python modules.
"""
from pathlib import Path
import random

from PIL import Image, ImageDraw

OUT = Path(__file__).resolve().parent
W, H = 480, 270
RNG = random.Random(8020)
COLORS = {
    'sky': '#090d19', 'sky_mid': '#0c1120', 'sky_low': '#10182a',
    'cloud': '#121a2c', 'cloud_light': '#162036',
    'star': '#424d6b', 'star_bright': '#737e9d',
    'moon': '#bdc1db', 'moon_shade': '#929bbb',
    'far': '#26314c', 'far_shade': '#1b263e', 'snow': '#35425e',
    'middle': '#182338', 'middle_shade': '#131e31',
    'near': '#0e1829', 'edge': '#233147',
    'water': '#0b1323', 'ripple': '#18243a', 'glint': '#293650',
    'reflection': '#35415d', 'bank': '#080f1b', 'trees': '#060c16',
    'wordmark': '#7c88a5',
}


def main():
    image = Image.new('RGB', (W, H), COLORS['sky'])
    draw = ImageDraw.Draw(image)

    # Large quiet regions leave room for desktop icons and open windows.
    draw.rectangle((0, 65, W, 123), fill=COLORS['sky_mid'])
    draw.rectangle((0, 124, W, 182), fill=COLORS['sky_low'])
    for y, upper, lower in ((65, 'sky', 'sky_mid'), (124, 'sky_mid', 'sky_low')):
        for x in range(W):
            if (x // 2) % 2:
                draw.point((x, y), fill=COLORS[upper])
            if x % 4 == 0:
                draw.point((x, y - 1), fill=COLORS[lower])

    # Short angular cloud ribbons, with the moon surrounded by clear sky.
    for polygon in (
            [(153, 79), (165, 79), (165, 77), (190, 77), (190, 75),
             (208, 75), (208, 78), (224, 78), (224, 81), (153, 81)],
            [(391, 110), (402, 110), (402, 107), (427, 107), (427, 105),
             (441, 105), (441, 108), (463, 108), (463, 112), (391, 112)],
            [(58, 113), (73, 113), (73, 111), (107, 111), (107, 114),
             (123, 114), (123, 116), (58, 116)]):
        draw.polygon(polygon, fill=COLORS['cloud'])

    for _ in range(42):
        x, y = RNG.randrange(24, W - 20), RNG.randrange(18, 124)
        if (x - 354) ** 2 + (y - 63) ** 2 < 37 ** 2:
            continue
        draw.point((x, y), fill=COLORS['star'])
    for x, y in ((222, 32), (289, 92), (435, 40), (145, 48)):
        draw.point((x, y), fill=COLORS['star_bright'])
        draw.point((x - 1, y), fill=COLORS['star'])
        draw.point((x + 1, y), fill=COLORS['star'])
        draw.point((x, y - 1), fill=COLORS['star'])
        draw.point((x, y + 1), fill=COLORS['star'])

    # The crescent has a hard pixel silhouette and two flat tones.
    moon_mask = Image.new('1', (W, H))
    md = ImageDraw.Draw(moon_mask)
    md.ellipse((335, 44, 373, 82), fill=1)
    md.ellipse((346, 37, 380, 72), fill=0)
    moon = Image.new('RGB', (W, H), COLORS['moon'])
    ImageDraw.Draw(moon).rectangle((330, 72, 380, 85), fill=COLORS['moon_shade'])
    image.paste(moon, mask=moon_mask)
    draw = ImageDraw.Draw(image)

    far = [(0, 166), (22, 151), (42, 157), (78, 126), (108, 149),
           (136, 116), (171, 149), (198, 137), (231, 163), (262, 151),
           (291, 124), (314, 140), (341, 112), (375, 140), (395, 132),
           (429, 158), (454, 145), (480, 162), (480, 188), (0, 188)]
    draw.polygon(far, fill=COLORS['far'])
    for face in (
            [(78, 126), (78, 143), (61, 156), (108, 171), (108, 149)],
            [(136, 116), (133, 137), (155, 156), (171, 149)],
            [(291, 124), (284, 143), (310, 161), (314, 140)],
            [(341, 112), (338, 139), (356, 150), (375, 140)]):
        draw.polygon(face, fill=COLORS['far_shade'])
    for snow in (
            [(78, 126), (67, 136), (75, 133), (78, 136), (81, 131), (89, 135)],
            [(136, 116), (125, 128), (133, 125), (137, 129), (141, 124), (147, 128)],
            [(291, 124), (281, 135), (288, 132), (292, 136), (296, 131)],
            [(341, 112), (329, 125), (338, 122), (341, 127), (346, 120), (352, 125)]):
        draw.polygon(snow, fill=COLORS['snow'])

    middle = [(0, 173), (27, 159), (52, 174), (93, 149), (116, 165),
              (148, 150), (179, 174), (207, 165), (238, 178), (266, 167),
              (302, 171), (322, 153), (357, 166), (389, 149),
              (421, 174), (455, 162), (480, 172), (480, 191), (0, 191)]
    draw.polygon(middle, fill=COLORS['middle'])
    for face in (
            [(93, 149), (90, 164), (120, 181), (138, 179), (116, 165)],
            [(148, 150), (145, 165), (162, 180), (179, 174)],
            [(389, 149), (385, 167), (403, 182), (421, 174)]):
        draw.polygon(face, fill=COLORS['middle_shade'])

    draw.rectangle((0, 184, W, H), fill=COLORS['water'])
    draw.line((0, 183, W, 183), fill=COLORS['edge'])
    # Broad dark reflections keep the lake dimensional without smooth shading.
    draw.polygon([(0, 186), (124, 186), (90, 200), (105, 204), (34, 215), (0, 213)],
                 fill=COLORS['near'])
    draw.polygon([(285, 186), (444, 186), (470, 207), (423, 201),
                  (413, 212), (362, 199), (336, 204)], fill=COLORS['near'])
    for y in range(188, 260, 3):
        for _ in range(3 if y < 222 else 2):
            x = RNG.randrange(8, W - 12)
            length = RNG.randrange(2, 12 if y < 218 else 21)
            draw.line((x, y, min(W - 1, x + length), y), fill=COLORS['ripple'])
    for y in range(190, 245, 3):
        span = 6 + (y - 190) // 3
        center = 354 + RNG.randrange(-3, 4)
        for _ in range(2):
            x = center + RNG.randrange(-span, span)
            length = RNG.randrange(2, 10)
            draw.line((x, y, x + length, y),
                      fill=COLORS['reflection' if y < 214 else 'glint'])

    draw.polygon([(0, 228), (24, 224), (40, 228), (61, 226), (72, 232),
                  (97, 234), (120, 244), (145, 249), (157, 255),
                  (174, 257), (181, 264), (209, 270), (0, 270)], fill=COLORS['bank'])
    draw.polygon([(480, 230), (458, 229), (444, 236), (425, 239),
                  (411, 246), (392, 248), (380, 259), (359, 265),
                  (348, 270), (480, 270)], fill=COLORS['bank'])

    def pine(x, foot, height):
        color = COLORS['trees']
        draw.line((x, foot - height, x, foot), fill=color)
        for step in range(5):
            yy = foot - height + 4 + step * (height - 8) // 5
            radius = 2 + step * height // 20
            draw.polygon([(x, yy - 5), (x - radius, yy + 5),
                          (x - 1, yy + 4), (x + radius, yy + 5)], fill=color)

    for x, foot, height in ((8, 241, 40), (23, 236, 29), (38, 244, 52),
                             (53, 245, 34), (74, 252, 44), (91, 255, 29),
                             (463, 244, 36), (479, 251, 49)):
        pine(x, foot, height)

    # Original compact bitmap lettering. Every glyph is placed on the same grid.
    glyphs = {
        'd': ['00010', '00010', '01110', '10010', '10010', '10010', '01110'],
        'r': ['00000', '00000', '10110', '11000', '10000', '10000', '10000'],
        'e': ['00000', '00000', '01110', '10001', '11111', '10000', '01110'],
        'a': ['00000', '00000', '01110', '00001', '01111', '10001', '01111'],
        'm': ['00000', '00000', '11010', '10101', '10101', '10101', '10101'],
        'y': ['00000', '00000', '10001', '10001', '01111', '00001', '01110'],
        'O': ['01110', '10001', '10001', '10001', '10001', '10001', '01110'],
        'S': ['01111', '10000', '10000', '01110', '00001', '00001', '11110'],
    }
    text = 'dreamyOS'
    left, top = W - 29 - len(text) * 6 + 1, H - 23
    for index, char in enumerate(text):
        for y, row in enumerate(glyphs[char]):
            for x, bit in enumerate(row):
                if bit == '1':
                    draw.point((left + index * 6 + x, top + y), fill=COLORS['wordmark'])

    image.save(OUT/'dreamyos-night-pixel.png', optimize=True)
    for scale, label in ((4, '1920x1080'), (8, '3840x2160')):
        image.resize((W * scale, H * scale), Image.Resampling.NEAREST).save(
            OUT/f'dreamyos-night-{label}.png', optimize=True)
    print(f'Created dreamyOS Night, {len(image.getcolors(W * H))} colors on a {W}x{H} grid')


if __name__ == '__main__':
    main()
