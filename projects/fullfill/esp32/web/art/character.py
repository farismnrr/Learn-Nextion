"""Redraws the person in the scene illustrations with realistic proportions.

The scenes in art/source/ come from the design package; their person is drawn with
a short neck, a boxy trunk, a tiny hand and a sleeve that sits on the chest. This
module keeps the face, hair, props and every pose (where the hand has to be), and
draws the rest again from a skeleton:

    head      ~ 1/7.5 of the standing height (the figure is cropped at the thigh)
    neck      long enough to show, leaning forward
    shoulder  under the ear, a little below the chin
    trunk     bust, waist and hip curves of a standing woman, seen from the side
    arm       upper arm and forearm that reach the hand's place by two-bone IK
    hand      about 0.8 of a head long, with a thumb and curled fingers

Proportions follow the usual figure-drawing canon (a head is 1/7.5 to 1/8 of the
height, the wrist hangs at crotch height, the elbow at the waist). The scene is a
stylised vector drawing, not a trace of any picture.

    python3 web/art/character.py out_dir     # redraw every scene into out_dir
"""

import math
import pathlib
import re
import sys

ART = pathlib.Path(__file__).resolve().parent

# Body landmarks, in scene units, for the figure facing left. The head keeps its place.
SHOULDER = (527.0, 230.0)   # centre of the shoulder joint
UPPER_ARM, FOREARM = 128.0, 116.0
LEAN_ORIGIN = (517.0, 329.0)


def smooth(points, closed=True, tension=0.5):
    """A path through the points: Catmull-Rom curves written as cubic Beziers."""
    n = len(points)
    get = (lambda i: points[i % n]) if closed else (lambda i: points[max(0, min(n - 1, i))])
    out = [f"M{points[0][0]:.1f} {points[0][1]:.1f}"]
    for i in range(n if closed else n - 1):
        p0, p1, p2, p3 = get(i - 1), get(i), get(i + 1), get(i + 2)
        c1 = (p1[0] + (p2[0] - p0[0]) * tension / 3 * 2 * 0.5, p1[1] + (p2[1] - p0[1]) * tension / 3 * 2 * 0.5)
        c2 = (p2[0] - (p3[0] - p1[0]) * tension / 3 * 2 * 0.5, p2[1] - (p3[1] - p1[1]) * tension / 3 * 2 * 0.5)
        out.append(f"C{c1[0]:.1f} {c1[1]:.1f} {c2[0]:.1f} {c2[1]:.1f} {p2[0]:.1f} {p2[1]:.1f}")
    return "".join(out) + ("Z" if closed else "")


def unit(a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    length = math.hypot(dx, dy) or 1.0
    return dx / length, dy / length


def tube(a, ra, b, rb, bulge=0.0, steps=6):
    """Outline of a limb segment from a to b, round at both ends, widest `bulge` px in the middle."""
    ux, uy = unit(a, b)
    nx, ny = -uy, ux
    left, right = [], []
    for i in range(steps + 1):
        t = i / steps
        x, y = a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t
        r = ra + (rb - ra) * t + bulge * math.sin(math.pi * t)
        left.append((x + nx * r, y + ny * r))
        right.append((x - nx * r, y - ny * r))
    cap_b = [(b[0] + ux * rb * 0.8 + nx * rb * 0.45, b[1] + uy * rb * 0.8 + ny * rb * 0.45),
             (b[0] + ux * rb * 0.8 - nx * rb * 0.45, b[1] + uy * rb * 0.8 - ny * rb * 0.45)]
    cap_a = [(a[0] - ux * ra * 0.8 - nx * ra * 0.45, a[1] - uy * ra * 0.8 - ny * ra * 0.45),
             (a[0] - ux * ra * 0.8 + nx * ra * 0.45, a[1] - uy * ra * 0.8 + ny * ra * 0.45)]
    return smooth(left + cap_b + right[::-1] + cap_a, True, 0.9)


def rotate(point, angle_deg, origin):
    a = math.radians(angle_deg)
    x, y = point[0] - origin[0], point[1] - origin[1]
    return (origin[0] + x * math.cos(a) - y * math.sin(a), origin[1] + x * math.sin(a) + y * math.cos(a))


def lean_point(point, lean):
    tx, ty, angle = lean
    x, y = rotate(point, angle, LEAN_ORIGIN)
    return (x + tx, y + ty)


def two_bone(shoulder, wrist, hint, upper=UPPER_ARM, lower=FOREARM):
    """Elbow position for a shoulder and a wrist; of the two solutions, the one nearer `hint`."""
    dx, dy = wrist[0] - shoulder[0], wrist[1] - shoulder[1]
    d = min(math.hypot(dx, dy), upper + lower - 0.5)
    d = max(d, abs(upper - lower) + 0.5)
    along = (upper * upper - lower * lower + d * d) / (2 * d)
    height = math.sqrt(max(upper * upper - along * along, 0.0))
    ux, uy = dx / (math.hypot(dx, dy) or 1), dy / (math.hypot(dx, dy) or 1)
    base = (shoulder[0] + ux * along, shoulder[1] + uy * along)
    options = [(base[0] - uy * height, base[1] + ux * height), (base[0] + uy * height, base[1] - ux * height)]
    return min(options, key=lambda e: math.hypot(e[0] - hint[0], e[1] - hint[1]))


# ── pieces of the body ────────────────────────────────────────────────────────

PANTS = 'fill="url(#pants)" stroke="#74624F" stroke-width="1.2" stroke-linecap="round" stroke-linejoin="round"'
SHIRT = 'fill="url(#shirt)" stroke="#9B8E81" stroke-width="1.3" stroke-linecap="round" stroke-linejoin="round"'
SKIN = 'fill="url(#skin)" stroke="#B68166" stroke-width="0.9" stroke-linecap="round" stroke-linejoin="round"'


def legs():
    """Hips and legs from the side, after the reference: waist at 2.9 heads, a round seat at 3.6, a tapering thigh."""
    pants = smooth([(495, 366), (545, 368), (556, 400), (574, 440), (570, 478), (558, 512), (552, 548), (549, 560),
                    (486, 560), (484, 540), (484, 505), (486, 470), (490, 425), (492, 392)], True, 0.5)
    seam = smooth([(527, 494), (526, 530), (525, 560)], False)
    return (f'<path d="{pants}" {PANTS}/>'
            f'<path d="{seam}" fill="none" stroke="#8E765E" stroke-width="1.4" stroke-linecap="round"/>'
            '<path d="M497 432Q510 442 523 434M553 424Q564 444 560 474" fill="none" stroke="#8E765E" stroke-width="1.3" stroke-linecap="round"/>')


def bag():
    return ('<path d="M570 330Q596 366 610 410L626 476Q598 488 562 478L556 430Z" fill="#233847" stroke="#152630" '
            'stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/>'
            '<path d="M531 210Q560 226 564 290Q568 360 590 414" fill="none" stroke="#263746" stroke-width="11" '
            'stroke-linecap="round" stroke-linejoin="round"/>'
            '<path d="M536 213Q562 232 567 294Q571 358 592 410" fill="none" stroke="#5B6E79" stroke-width="2" '
            'stroke-linecap="round" stroke-linejoin="round"/>')


def neck():
    path = smooth([(499, 152), (525, 148), (530, 188), (533, 210), (514, 224), (500, 222), (505, 196), (501, 172)])
    shade = smooth([(502, 168), (516, 172), (523, 160), (527, 168), (514, 186), (505, 184)])
    return (f'<path d="{path}" {SKIN}/>'
            f'<path d="{shade}" fill="#B9856B" stroke="none" opacity=".35"/>')


def blouse():
    """A tucked blouse: a small bust, a straight back, a waist below the middle of the trunk."""
    body = smooth([(503, 215), (528, 208), (543, 218), (552, 244), (554, 282), (550, 320), (546, 352), (546, 374),
                   (519, 381), (494, 374), (494, 356), (488, 334), (478, 312), (472, 294), (474, 274), (485, 247)], True, 0.5)
    collar = 'M513 214L499 233L514 245L528 219M528 219L543 232L531 250'
    bust = 'M480 304Q494 312 504 304M506 262Q512 288 500 308'
    folds = 'M536 330Q543 346 540 364M498 364Q512 370 526 364'
    belt = ('<path d="M492 372Q519 382 548 372" fill="none" stroke="#59493E" stroke-width="5" stroke-linecap="round"/>'
            '<rect x="500" y="368" width="15" height="9" rx="2" fill="#B1A28C"/>')
    return (f'<path d="{body}" {SHIRT}/>'
            f'<path d="{collar}" fill="none" stroke="#9D8E7E" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"/>'
            f'<path d="{bust}" fill="none" stroke="#B9A995" stroke-width="1.5" stroke-linecap="round"/>'
            f'<path d="{folds}" fill="none" stroke="#B9A995" stroke-width="1.5" stroke-linecap="round"/>{belt}')


def face_skin():
    """Profile of the face, facing left, in the original drawing's units.

    Thirds hold: hairline y103, brow y127, base of the nose y153, chin y174. The
    forehead leans back a little, the nose has a bridge and a tip that points
    forward, the lips sit under it, and the chin reaches as far forward as the
    lower lip, over a jaw that turns up to the ear in one firm line.
    """
    profile = [(496, 86), (470, 102), (466.5, 116), (464.8, 126.5), (467, 131.5), (467.6, 135), (465, 140.5), (461.5, 145.5),
               (457.4, 149.8), (458.6, 152.8), (463, 154), (463.6, 156.2), (461.3, 158.6), (462.6, 160.6), (461.6, 163),
               (464.4, 165.6), (462.2, 169.4), (465.2, 173.8), (474, 176), (489, 175.2), (503, 168), (513, 155),
               (520, 144), (525, 122), (525, 100), (512, 87)]
    return (f'<path d="{smooth(profile, True, 0.5)}" fill="url(#skin)" stroke="#B7856E" stroke-width="0.9" '
            'stroke-linecap="round" stroke-linejoin="round"/>')


def face_features():
    """Nose, lips and chin, drawn on the profile above."""
    mouth = "#81514B"
    return (
        # nostril and the wing of the nose
        '<path d="M460.4 151.2Q463 148.8 465.6 151" fill="none" stroke="#87584B" stroke-width="0.85" stroke-linecap="round"/>'
        '<path d="M463.4 144.5Q467 146.5 466 151" fill="none" stroke="#C99278" stroke-width="0.6" stroke-linecap="round" opacity=".6"/>'
        # upper lip, lower lip, and the line between them
        '<path d="M463.4 156.6Q460.8 158.2 462.5 159.6Q468 160.4 475 158.2Q469 157.4 463.4 156.6Z" fill="#A9655E" opacity=".9"/>'
        '<path d="M462.6 160.8Q461.2 162.8 463.8 164Q469.5 165 473.6 161.8Q468 162 462.6 160.8Z" fill="#D18D80"/>'
        f'<path d="M462.6 160.5Q468.5 161.7 475.4 158.4" fill="none" stroke="{mouth}" stroke-width="0.7" stroke-linecap="round"/>'
        # the dip under the lip, and the shadow under the jaw
        '<path d="M466.5 167Q470 168 473 166.4" fill="none" stroke="#BA866F" stroke-width="0.6" stroke-linecap="round" opacity=".7"/>'
        '<path d="M470 174.6Q488 177 504 166Q496 173 480 175.6Z" fill="#9A6650" opacity=".28"/>')


def head(face):
    """The original face, hair and ear, a little smaller, set on the new neck."""
    return ('<g transform="translate(12 6) rotate(-1 505 165) translate(505 165) scale(.95) translate(-505 -165)">'
            + face + '</g>')


# ── arm ────────────────────────────────────────────────────────────────────────

def hand(grip):
    """A hand with its wrist at the origin and the fingers pointing down (+y)."""
    palm = 'M-11 -2Q-14 14 -12 30Q-9 44 0 46Q11 44 13 30Q14 14 11 -2Z'
    fingers = ('M-12 30Q-13 46 -8 56Q-3 60 0 54Q2 60 7 57Q12 52 12 40M-4 40L-4 54M2 41L3 56M8 38L9 52'
               if grip else
               'M-12 30Q-13 50 -9 62Q-5 66 -2 60Q0 66 4 63Q8 59 9 52Q12 46 12 38M-5 44L-5 60M1 44L2 62M7 42L8 56')
    thumb = 'M-10 6Q-22 12 -23 26Q-22 34 -15 33Q-12 28 -10 20'
    return (f'<path d="{thumb}" fill="url(#skin)" stroke="#AD775F" stroke-width="0.9" stroke-linecap="round" stroke-linejoin="round"/>'
            f'<path d="{palm}" fill="url(#skin)" stroke="#AD775F" stroke-width="0.9" stroke-linejoin="round"/>'
            f'<path d="{fingers}" fill="url(#skin)" stroke="#AD775F" stroke-width="0.9" stroke-linecap="round" stroke-linejoin="round"/>')


def band(centre, ux, uy, half_width=11.8, half_length=5.0):
    """The rolled cuff: a short flat band across the arm."""
    nx, ny = -uy, ux
    corners = [(centre[0] - ux * half_length + nx * half_width, centre[1] - uy * half_length + ny * half_width),
               (centre[0] + ux * half_length + nx * (half_width - 2), centre[1] + uy * half_length + ny * (half_width - 2)),
               (centre[0] + ux * half_length - nx * (half_width - 2), centre[1] + uy * half_length - ny * (half_width - 2)),
               (centre[0] - ux * half_length - nx * half_width, centre[1] - uy * half_length - ny * half_width)]
    return "M" + "L".join(f"{x:.1f} {y:.1f}" for x, y in corners) + "Z"


def arm_parts(shoulder, elbow, wrist, prop, grip):
    ux, uy = unit(elbow, wrist)
    sleeve = tube(shoulder, 15.5, elbow, 12.5, bulge=1.2)
    forearm = tube(elbow, 10, wrist, 6.2, bulge=1.4)
    angle = math.degrees(math.atan2(uy, ux)) - 90
    if not grip:
        angle *= 0.4  # a hand at rest drops towards the floor
    shine = f'M{elbow[0] + ux * 14 - uy * 5:.1f} {elbow[1] + uy * 14 + ux * 5:.1f}L{wrist[0] - uy * 3:.1f} {wrist[1] + ux * 3:.1f}'
    return (f'<path d="{tube(shoulder, 16, shoulder, 16)}" {SHIRT}/>'
            f'<path d="{sleeve}" fill="url(#shirt)" stroke="#A29381" stroke-width="1" stroke-linejoin="round"/>'
            f'<path d="{band(elbow, ux, uy)}" fill="#D2C0A9" stroke="#B8A58C" stroke-width="1" stroke-linejoin="round"/>'
            f'<path d="{forearm}" fill="url(#skin)" stroke="#B57C60" stroke-width="1" stroke-linejoin="round"/>'
            f'<path d="{shine}" fill="none" stroke="#F2C4A4" stroke-width="1.2" stroke-linecap="round" opacity=".8"/>'
            f'{prop}'
            f'<g transform="translate({wrist[0]:.1f} {wrist[1]:.1f}) rotate({angle:.1f})">{hand(grip)}</g>')


# ── scenes ──────────────────────────────────────────────────────────────────────

def split_person(svg):
    start = svg.index('<g id="person">')
    inner_start = svg.index(">", svg.index('<g transform="translate', start)) + 1
    depth, i = 1, inner_start
    for m in re.finditer(r"<g\b|</g>", svg[inner_start:]):
        depth += 1 if m.group(0) == "<g" else -1
        if depth == 0:
            body_end = inner_start + m.start()
            break
    body = svg[inner_start:body_end]
    rest = svg[body_end + 4:]
    return start, body, svg[start:inner_start], rest


def old_pose(svg):
    start, body, _, rest = split_person(svg)
    lean = tuple(float(v) for v in re.search(
        r'<g id="person">\s*<g transform="translate\(([\d.\-]+) ([\d.\-]+)\) rotate\(([\d.\-]+) ', svg).groups())
    elbow = tuple(float(v) for v in re.search(r'<circle cx="([\d.]+)" cy="([\d.]+)" r="15"', rest).groups())
    wx, wy, rot = re.search(r'<g transform="translate\(([\d.]+) ([\d.]+)\) rotate\((-?[\d.]+)\)">\s*<path d="M-7 -9', rest).groups()
    prop = re.search(r'(<g opacity="1\.000"[^>]*>.*?</g>(?:</g>)?)\s*<g transform="translate\([\d.]+ [\d.]+\) rotate', rest, re.S)
    return lean, elbow, (float(wx), float(wy)), prop.group(1) if prop else ""


# Where the design's hand hovers a little above its target, in scene units (the hand has to touch the sensor).
# She steps closer by STEP (the lean moves with her) and the hand covers the lit round (the touch spot) on the front of the slot.
NUDGE = {"05-ready_fill.svg": (-46.0, -44.0), "03-place.svg": (-40.0, 0.0), "08-remove.svg": (-70.0, 0.0)}
STEP = {"05-ready_fill.svg": -30.0, "03-place.svg": -40.0, "08-remove.svg": -50.0}
# Scenes where the tumbler is in her hand: it moves with the hand to the slot.
CARRIES = ("03-place.svg", "08-remove.svg")


def redraw(svg, nudge=(0.0, 0.0), step=0.0, carries=False):
    start, body, opener, rest = split_person(svg)
    lean, elbow0, wrist, prop = old_pose(svg)
    wrist = (wrist[0] + nudge[0], wrist[1] + nudge[1])
    if carries and prop:
        prop = f'<g transform="translate({nudge[0]:.1f} {nudge[1]:.1f})">{prop}</g>'
    lean = (lean[0] + step, lean[1], lean[2])
    children = re.findall(r"<(?:path|circle|ellipse|rect)\b[^>]*/>", body)
    # children: 15 face, 16 cheek shade, 17 blush, 18 brow, 19-23 eye, 24-28 nose and mouth, 29- hair, ear, earring
    face = face_skin() + "".join(children[16:24]) + face_features() + "".join(children[29:])
    shoulder = lean_point(SHOULDER, lean)
    resting = abs(wrist[0] - 480) < 4 and abs(wrist[1] - 407) < 3   # hand at the side, holding nothing
    if resting:
        wrist = (506.0, 470.0)
    elbow = two_bone(shoulder, wrist, elbow0)
    grip = bool(prop) and not resting
    tx, ty, angle = lean
    figure = (f'<g id="person"><g transform="translate({tx:.2f} {ty:.2f}) rotate({angle:.2f} {LEAN_ORIGIN[0]:.0f} {LEAN_ORIGIN[1]:.0f})">'
              + bag() + legs() + neck() + blouse() + head(face) + '</g>'
              + arm_parts(shoulder, elbow, wrist, prop, grip) + '</g>')
    return svg[:start] + figure + svg_after_person(svg, start)


def svg_after_person(svg, start):
    depth, pos = 0, start
    for m in re.finditer(r"<g\b|</g>", svg[start:]):
        depth += 1 if m.group(0) == "<g" else -1
        if depth == 0:
            return svg[start + m.end():]
    raise ValueError("person group is not closed")


def main(out):
    out = pathlib.Path(out)
    for theme in ("dark", "light"):
        (out / theme).mkdir(parents=True, exist_ok=True)
        for source in sorted((ART / "source" / theme).glob("*.svg")):
            (out / theme / source.name).write_text(redraw(source.read_text(), NUDGE.get(source.name, (0.0, 0.0)), STEP.get(source.name, 0.0), source.name in CARRIES))


if __name__ == "__main__":
    main(sys.argv[1])
