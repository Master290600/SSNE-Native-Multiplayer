"""Generate the bundled transparent HD crosshair presets from geometry."""

import argparse
import math
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter

SIZE = 512
DESIGN = 64
SUPERSAMPLE = 3
FACTOR = SIZE * SUPERSAMPLE / DESIGN
CANVAS = (SIZE * SUPERSAMPLE,) * 2
WHITE = (255, 255, 255)


def pt(x, y):
    return round((x + DESIGN / 2) * FACTOR), round((y + DESIGN / 2) * FACTOR)


class Sight:
    def __init__(self):
        self.mask = Image.new("L", CANVAS)
        self.draw = ImageDraw.Draw(self.mask)

    def lines(self, points, width, opacity=255):
        self.draw.line([pt(x, y) for x, y in points], fill=opacity, width=round(width * FACTOR), joint="curve")

    def dot(self, radius, opacity=255):
        self.draw.ellipse((*pt(-radius, -radius), *pt(radius, radius)), fill=opacity)

    def arc(self, r, start=0, stop=360, width=2, opacity=255):
        half = r + width / 2
        self.draw.arc((*pt(-half, -half), *pt(half, half)), start, stop,
                      fill=opacity, width=round(width * FACTOR))

    def radial(self, angles, inner, outer, width):
        for angle in angles:
            a = math.radians(angle)
            dx, dy = math.cos(a), math.sin(a)
            self.lines([(inner * dx, inner * dy), (outer * dx, outer * dy)], width)

    def brackets(self, edge=23, tip=13, width=2):
        for x in (-1, 1):
            for y in (-1, 1):
                self.lines([(x*tip, y*edge), (x*edge, y*edge), (x*edge, y*tip)], width)

    def diamond(self, radius, width):
        def points(r):
            return [pt(0, -r), pt(r, 0), pt(0, r), pt(-r, 0)]

        offset = width / math.sqrt(2)
        self.draw.polygon(points(radius + offset), fill=255)
        self.draw.polygon(points(radius - offset), fill=0)

    def broken_hexagon(self, radius, width):
        corners = [(radius * math.cos(i * math.pi / 3), radius * math.sin(i * math.pi / 3)) for i in range(6)]
        for (x1, y1), (x2, y2) in zip(corners, corners[1:] + corners[:1]):
            dx, dy = x2 - x1, y2 - y1
            inset = 0.15
            self.lines([(x1 + dx * inset, y1 + dy * inset),
                        (x2 - dx * inset, y2 - dy * inset)], width)

    def finish(self, *, stroke=0.6, glow=0, symmetry=4):
        # Reflect after rasterization and filtering to remove rounding asymmetry.
        def symmetric(mask):
            mask = ImageChops.lighter(mask, mask.transpose(Image.Transpose.FLIP_LEFT_RIGHT))
            if symmetry >= 2:
                mask = ImageChops.lighter(mask, mask.transpose(Image.Transpose.FLIP_TOP_BOTTOM))
            if symmetry == 4:
                mask = ImageChops.lighter(mask, mask.transpose(Image.Transpose.ROTATE_90))
            return mask

        core = symmetric(self.mask.resize((SIZE, SIZE), Image.Resampling.LANCZOS))
        halo = core.filter(ImageFilter.MaxFilter(2 * round(stroke * SIZE / DESIGN) + 1))
        if glow:
            bloom = core.filter(ImageFilter.GaussianBlur(glow * SIZE / DESIGN))
            halo = ImageChops.lighter(halo, bloom.point(lambda a: min(255, int(a * 1.65))))
            back_color = WHITE
        else:
            halo = halo.point(lambda a: int(a * 0.9))
            back_color = (16, 16, 16)
        background = Image.new("RGBA", (SIZE, SIZE), (*back_color, 0))
        background.putalpha(symmetric(halo))
        foreground = Image.new("RGBA", (SIZE, SIZE), (*WHITE, 0))
        foreground.putalpha(core)
        image = Image.alpha_composite(background, foreground)
        # Trimming black fringes at tiny alpha keeps the game-size calculation stable.
        image.putalpha(image.getchannel("A").point(lambda a: a if a >= 6 else 0))
        return image


def presets():
    cardinals = (0, 90, 180, 270)
    diagonals = (45, 135, 225, 315)

    s = Sight()
    s.brackets(24, 12, 1.75)
    s.dot(2.85)
    yield "Bracket-Dot", s.finish()

    s = Sight()
    for radius, opacity in ((26, 24), (22, 38), (18, 60), (13, 54)):
        s.dot(radius, opacity)
    s.arc(23, width=1.5, opacity=160)
    s.dot(2.35)
    yield "Bullseye", s.finish(stroke=0.3)

    s = Sight()
    s.arc(23, width=1.65)
    s.dot(3.2)
    yield "Circle-Dot", s.finish()

    s = Sight()
    s.brackets(23, 12, 1.7)
    yield "Corner-Brackets", s.finish(stroke=0.8)

    s = Sight()
    s.arc(20, width=2.2)
    s.radial(diagonals, 13, 26, 2.1)
    yield "Cross-Ring", s.finish()

    s = Sight()
    s.dot(10.5, 65)
    s.dot(5.4)
    yield "Dot", s.finish(stroke=0.55)

    s = Sight()
    s.arc(24, width=2)
    s.arc(19, width=1.35, opacity=165)
    s.dot(2.65)
    yield "Double-Ring", s.finish()

    s = Sight()
    s.arc(23, width=1.2)
    s.dot(2.15)
    yield "Fine-Ring-Dot", s.finish(stroke=0.3)

    s = Sight()
    s.radial(cardinals, 0, 17, 1.7)
    s.dot(2.15)
    yield "Glow-Cross", s.finish(glow=2.1)

    s = Sight()
    s.radial(diagonals, 0, 16, 1.9)
    s.dot(2.45)
    yield "Glow-X", s.finish(glow=2.2)

    s = Sight()
    s.radial(cardinals, 8, 24, 1.5)
    yield "Open-Cross", s.finish(stroke=0.5)

    s = Sight()
    s.arc(16, width=1.5)
    s.radial(cardinals, 8, 26, 2.4)
    s.dot(2.1)
    yield "Precision-Sight", s.finish()

    s = Sight()
    s.arc(20, width=5.0)
    s.arc(21.3, width=1.05, opacity=228)
    yield "Ring", s.finish(stroke=0.65)

    s = Sight()
    for side in (-1, 1):
        s.lines([(-16, side*23), (16, side*23)], 2.5)
        s.lines([(side*23, -16), (side*23, 16)], 2.5)
    yield "Square", s.finish(stroke=0.85)

    s = Sight()
    for a in map(math.radians, cardinals):
        dx, dy = math.cos(a), math.sin(a)
        s.lines([(23*dx-7*dy, 23*dy+7*dx), (23*dx+7*dy, 23*dy-7*dx)], 1.7)
    s.radial(cardinals, 15, 23, 1.7)
    yield "T-Sight", s.finish()

    s = Sight()
    for a in (90, 210, 330):
        s.arc(23, a-12, a+12, 1.7)
    s.radial((90, 210, 330), 7, 16, 2.25)
    for a in (30, 150, 270):
        s.arc(23, a-8, a+8, 1.7)
    yield "Tri-Sight", s.finish(symmetry=1)

    s = Sight()
    s.lines([(0, -19), (-23, 19), (23, 19), (0, -19)], 1.95)
    s.dot(1.95, 160)
    yield "Triangle", s.finish(symmetry=1)

    s = Sight()
    s.lines([(-16, -3), (0, -14), (16, -3)], 2.5)
    s.lines([(-10, 14), (0, 7), (10, 14)], 1.6)
    yield "Chevron", s.finish(symmetry=1)

    s = Sight()
    s.diamond(22, 1.7)
    s.dot(2.65)
    yield "Diamond-Dot", s.finish()

    s = Sight()
    for a in diagonals:
        s.arc(22, a-27, a+27, 2.4)
    s.dot(2.1)
    yield "Split-Ring", s.finish()

    s = Sight()
    s.radial(diagonals, 7, 21, 1.55)
    yield "Minimal-X", s.finish(stroke=0.45)

    s = Sight()
    s.arc(18, width=1.25, opacity=200)
    s.radial(cardinals, 21, 26, 2)
    s.radial(diagonals, 23, 26, 1.2)
    s.dot(1.9)
    yield "Compass", s.finish()

    s = Sight()
    s.broken_hexagon(23, 2.25)
    s.diamond(2.9, 1.35)
    yield "Hex-Lock", s.finish(symmetry=2)

    s = Sight()
    s.radial((0, 180), 9, 25, 2)
    for x in (-18, 18):
        s.lines([(x, -4), (x, 4)], 1.35)
    s.dot(2.35)
    yield "Horizon", s.finish(symmetry=2)

    s = Sight()
    s.radial((90,), 9, 23, 2.25)
    s.radial((0, 180), 10, 20, 1.8)
    s.lines([(-7, -11), (0, -17), (7, -11)], 1.8)
    yield "Trident", s.finish(symmetry=1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    folder = parser.parse_args().output
    folder.mkdir(parents=True, exist_ok=True)
    for name, image in presets():
        image.save(folder / (name + ".png"), optimize=True)


if __name__ == "__main__":
    main()
