"""Fabrique 3ds/cia/banner.cgfx, la bannière de l'app 3DS sur le menu HOME, à partir de tools/logo.png.

Usage : python tools/make_banner.py   (il faut Pillow, les polices Segoe UI de Windows, et bannertool)

C'est un objet en volume : une plaque aux coins ronds, avec le logo et le nom en relief devant et
derrière. Le menu HOME le fait tourner lui-même, il n'y a pas d'animation à écrire. La structure du
fichier vient de bannertool (image plate) ; seuls changent la forme, l'image, et le réglage qui
gardait l'image toujours face à l'écran. Format : https://www.3dbrew.org/wiki/CGFX
"""
import math
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parent.parent
WIDTH, HEIGHT = 256, 128  # dessin d'une face ; l'image du modèle en contient quatre (512 x 256)
K = 4                     # dessin agrandi, puis réduit : bords lisses

# Unités du modèle : l'écran du haut en montre 40 x 24, centrées sur (0, 1).
FACE_W, FACE_H, CENTER_Y = 26.0, 13.0, -0.6
PLATE_W, PLATE_H, RADIUS = 25.0, 11.6, 2.0
HALF, BEVEL = 1.1, 0.4    # demi-épaisseur de la plaque, arrondi du bord
# Relief : couches empilées, trop serrées pour se voir. (gauche, droite, hauteur, couches) ; le nom
# en a moins, sinon ses petites lettres se dédoublent de biais.
RELIEFS = ((-12.3, 0.4, 0.8, 8), (0.4, 12.3, 0.3, 4))


# ----------------------------------------------------------------- Image
def font(name, size):
    return ImageFont.truetype(f"C:/Windows/Fonts/{name}.ttf", round(size * K))


def white_part(logo):
    """Le dessin blanc du logo, détaché de son dégradé."""
    mask = Image.new("L", logo.size)
    src, dst = logo.load(), mask.load()
    for y in range(logo.height):
        back = src[2, y][0]
        for x in range(logo.width):
            dst[x, y] = max(0, (src[x, y][0] - back) * 255 // (255 - back))
    return mask.crop(mask.point(lambda v: 255 if v > 40 else 0).getbbox())


def ink_mask(logo):
    """Ce qui est en relief : le dessin du logo et le nom."""
    w, h = WIDTH * K, HEIGHT * K
    drawing = white_part(logo)
    drawing = drawing.resize((drawing.width * 92 * K // drawing.height, 92 * K), Image.LANCZOS)
    ink = Image.new("L", (w, h), 0)
    ink.paste(drawing, (14 * K, (h - drawing.height) // 2))
    text = ImageDraw.Draw(ink)
    left = 14 * K + drawing.width + 9 * K
    text.text((left, h // 2 - 7 * K), "MistyFile", font=font("seguisb", 25.25), fill=255, anchor="lm")
    text.text((left + K, h // 2 + 17 * K), "Saves 3DS · DS", font=font("segoeui", 13.5), fill=255, anchor="lm")
    return ink.resize((WIDTH, HEIGHT), Image.LANCZOS)


def vertical(size, stops):
    """Dégradé de haut en bas : [(position de 0 à 1, couleur)]."""
    image = Image.new("RGB", size)
    draw = ImageDraw.Draw(image)
    for y in range(size[1]):
        at = y / (size[1] - 1)
        (p0, c0), (p1, c1) = next((a, b) for a, b in zip(stops, stops[1:]) if at <= b[0])
        mix = (at - p0) / (p1 - p0)
        draw.line([(0, y), (size[0], y)], fill=tuple(round(a + (b - a) * mix) for a, b in zip(c0, c1)))
    return image


def dither(image):
    """La console garde 16 niveaux par couleur : sans ce mélange, les dégradés font des bandes."""
    px = image.load()
    width, height = image.size
    error = [[[0.0] * 3 for _ in range(width + 2)] for _ in range(height + 1)]
    for y in range(height):
        step = 1 if y % 2 == 0 else -1
        for x in range(width)[::step]:
            *color, alpha = px[x, y]
            out = []
            for k, value in enumerate(color):
                value += error[y][x + 1][k]
                level = max(0, min(15, round(value / 17))) * 17
                rest = value - level
                error[y][x + 1 + step][k] += rest * 7 / 16
                error[y + 1][x + 1 - step][k] += rest * 3 / 16
                error[y + 1][x + 1][k] += rest * 5 / 16
                error[y + 1][x + 1 + step][k] += rest / 16
                out.append(level)
            px[x, y] = (*out, round(alpha / 17) * 17)
    return image


def atlas():
    """En haut : plaque, relief vu de face. En bas : flanc du relief, bord de la plaque."""
    logo = Image.open(ROOT / "tools/logo.png").convert("RGB")
    size = (WIDTH, HEIGHT)
    ink = ink_mask(logo)

    plate = logo.crop((2, 0, 3, logo.height)).resize(size, Image.BILINEAR)
    shadow = Image.new("L", size, 0)
    shadow.paste(ink, (0, 2))
    shadow = shadow.filter(ImageFilter.GaussianBlur(2.2)).point(lambda v: v * 45 // 100)
    plate = Image.composite(Image.new("RGB", size, (10, 22, 48)), plate, shadow)

    front = Image.new("RGB", size, "white").convert("RGBA")
    flank = vertical(size, [(0, (150, 178, 224)), (1, (74, 102, 156))]).convert("RGBA")
    front.putalpha(ink)
    flank.putalpha(ink.point(lambda v: 255 if v > 170 else 0))  # couches empilées : un bord doux deviendrait plein
    edge = vertical(size, [(0, (150, 188, 246)), (0.25, (84, 130, 208)), (1, (14, 28, 62))])

    sheet = Image.new("RGBA", (WIDTH * 2, HEIGHT * 2))
    sheet.paste(dither(plate.convert("RGBA")), (0, 0))
    sheet.paste(dither(front), (WIDTH, 0))
    sheet.paste(dither(flank), (0, HEIGHT))
    sheet.paste(dither(edge.convert("RGBA")), (WIDTH, HEIGHT))
    return sheet


def texels(image):
    """RGBA 4 bits par couleur, rangé par carrés de 8 x 8 comme le veut la puce graphique."""
    px = image.load()
    order = [(sum((i >> (2 * b) & 1) << b for b in range(3)), sum((i >> (2 * b + 1) & 1) << b for b in range(3)))
             for i in range(64)]
    out = bytearray()
    for ty in range(0, image.height, 8):
        for tx in range(0, image.width, 8):
            for x, y in order:
                r, g, b, a = (v >> 4 for v in px[tx + x, ty + y])
                out += struct.pack("<H", r << 12 | g << 8 | b << 4 | a)
    return bytes(out)


# ----------------------------------------------------------------- Forme
PLATE, FRONT, FLANK, EDGE = (0, 0), (1, 0), (0, 1), (1, 1)  # quarts de l'image


def uv(part, x, y):
    """Point de l'image pour un point d'une face (x vers la droite, y vers le haut)."""
    u = (part[0] + 0.5 + x / FACE_W) / 2
    v = (part[1] + 0.5 - y / FACE_H) / 2
    return u, 1 - v


def outline(inset):
    """Contour de la plaque, dans le sens inverse des aiguilles d'une montre."""
    points = []
    for corner in range(4):
        cx = (PLATE_W / 2 - RADIUS) * (1 if corner in (0, 3) else -1)
        cy = (PLATE_H / 2 - RADIUS) * (1 if corner < 2 else -1)
        for i in range(9):
            angle = math.pi / 2 * (corner + i / 8)
            points.append((cx + (RADIUS - inset) * math.cos(angle), cy + (RADIUS - inset) * math.sin(angle)))
    return points


def shape():
    """Sommets (x, y, z, u, v) et triangles. Tout est dessiné du fond vers l'extérieur : l'ordre suffit."""
    vertices, faces = [], []

    def add(x, y, z, at):
        vertices.append((x, y + CENTER_Y, z, *at))
        return len(vertices) - 1

    # Bord : anneaux d'une face à l'autre, arrondis. Sa teinte dépend de la hauteur.
    rings = []
    profile = [(math.sin(a) * BEVEL, math.cos(a) * BEVEL) for a in (math.pi / 2, math.pi / 4, 0)]
    for z, inset in [(HALF - BEVEL + d, BEVEL - i) for i, d in ((b, s) for s, b in profile)] + [
            (-(HALF - BEVEL + d), BEVEL - i) for i, d in ((b, s) for s, b in reversed(profile))]:
        rings.append([add(x, y, z, uv(EDGE, 0, y * FACE_H / PLATE_H * 0.97)) for x, y in outline(inset)])
    count = len(rings[0])
    for near, far in zip(rings, rings[1:]):
        for i in range(count):
            j = (i + 1) % count
            faces += [(near[i], far[i], near[j]), (near[j], far[i], far[j])]

    for side in (1, -1):  # devant, puis derrière : le dessin se lit dans le bon sens des deux côtés
        center = add(0, 0, HALF * side, uv(PLATE, 0, 0))
        ring = [add(x, y, HALF * side, uv(PLATE, x * side, y)) for x, y in outline(BEVEL)]
        for i in range(count):
            j = (i + 1) % count
            faces.append((center, ring[i], ring[j]) if side > 0 else (center, ring[j], ring[i]))
    for side in (1, -1):
        for left, right, relief, layers in RELIEFS:
            for layer in range(1, layers + 1):
                part = FRONT if layer == layers else FLANK
                z = (HALF + relief * layer / layers) * side
                h = PLATE_H / 2  # le dessin s'arrête avant : rien des quarts voisins de l'image
                a, b, c, d = (add(x * side, y, z, uv(part, x, y))
                              for x, y in ((left, -h), (right, -h), (right, h), (left, h)))
                faces += [(a, b, c), (a, c, d)]
    return vertices, faces


# ----------------------------------------------------------------- Fichier
def unpack(data):
    """Décompresse un bloc LZ11."""
    size = int.from_bytes(data[1:4], "little")
    out, at = bytearray(), 4
    while len(out) < size:
        flags, at = data[at], at + 1
        for bit in range(7, -1, -1):
            if len(out) >= size:
                break
            if not flags >> bit & 1:
                out.append(data[at])
                at += 1
                continue
            kind = data[at] >> 4
            extra = {0: 1, 1: 2}.get(kind, 0)
            code = int.from_bytes(data[at:at + 2 + extra], "big")
            at += 2 + extra
            length = (code >> 12 & 0xFF) + 0x11 if kind == 0 else \
                (code >> 12 & 0xFFFF) + 0x111 if kind == 1 else (code >> 12) + 1
            for _ in range(length):
                out.append(out[-(code & 0xFFF) - 1])
    return out


def flat_model():
    """Le modèle plat de bannertool, qui sert de base."""
    tool = ROOT / "3ds/tools/bannertool.exe"
    with tempfile.TemporaryDirectory() as folder:
        image, out = Path(folder) / "i.png", Path(folder) / "b.bnr"
        Image.new("RGBA", (WIDTH, HEIGHT)).save(image)
        subprocess.run([str(tool if tool.exists() else shutil.which("bannertool")), "makebanner", "-i", str(image),
                        "-a", str(ROOT / "3ds/cia/silence.wav"), "-o", str(out)], check=True, capture_output=True)
        data = out.read_bytes()
    return unpack(data[struct.unpack_from("<I", data, 8)[0]:])


def build(vertices, faces, image):
    data = flat_model()

    def get(at):
        return struct.unpack_from("<I", data, at)[0]

    def put(at, *values):
        struct.pack_into(f"<{len(values)}I", data, at, *values)

    def follow(at):
        return at + struct.unpack_from("<i", data, at)[0]

    def expect(at, *values):  # le modèle de base a changé : mieux vaut s'arrêter que faire un fichier faux
        assert struct.unpack_from(f"<{len(values)}I", data, at) == values, hex(at)

    imag = data.index(b"IMAG")
    texture = data.index(b"TXOB", data.index(b"TXOB") + 4) - 4
    shapes = data.index(struct.pack("<I", 0x10000001) + b"SOBJ")
    skeleton = data.index(struct.pack("<I", 0x02000000) + b"SOBJ")
    indices = data.index(struct.pack("<II", 0x1401, 0x100), shapes)
    stream = data.index(struct.pack("<II", 0x40000002, 0x15), shapes)
    expect(indices + 8, 6)
    expect(stream + 0x14, 80)
    expect(stream + 0x24, 20, 2)
    expect(texture, 0x20000011)
    expect(texture + 0x18, HEIGHT, WIDTH, 0x6752, 0x8033, 1, 0, 0, 4)
    assert len(vertices) < 0x10000

    # Squelette : un seul os. « Toujours face à l'écran » (5) devient « aucun » (0).
    bone = follow(skeleton + 0x20)
    expect(bone + 0xD4, 5)
    put(bone + 0xD4, 0)

    # Encombrement, pour que la console sache quand l'objet est visible.
    box = follow(shapes + 0x1C)
    low = [min(v[k] for v in vertices) for k in range(3)]
    high = [max(v[k] for v in vertices) for k in range(3)]
    struct.pack_into("<3f", data, box + 4, *((a + b) / 2 for a, b in zip(low, high)))
    struct.pack_into("<3f", data, box + 0x34, *(b - a for a, b in zip(low, high)))

    # Données : triangles, sommets, image.
    body = bytearray(8)
    triangles = b"".join(struct.pack("<3H", *f) for f in faces)
    put(indices, 0x1403)  # numéros de sommets sur 16 bits
    put(indices + 8, len(triangles), imag + len(body) - (indices + 12))
    body += triangles + bytes(-len(triangles) % 16)
    points = b"".join(struct.pack("<5f", *v) for v in vertices)
    put(stream + 0x14, len(points), imag + len(body) - (stream + 0x18))
    body += points
    body += bytes(-(imag + len(body)) % 0x80)
    pixels = texels(image)
    inner = follow(texture + 0x38)
    put(texture + 0x18, image.height, image.width)
    put(inner, image.height, image.width, len(pixels), imag + len(body) - (inner + 12))
    body += pixels

    body[0:8] = struct.pack("<4sI", b"IMAG", len(body))
    data[imag:] = body
    put(12, len(data))
    assert len(data) <= 0x80000, "limite du menu HOME"
    return bytes(data)


def main():
    vertices, faces = shape()
    data = build(vertices, faces, atlas())
    (ROOT / "3ds/cia/banner.cgfx").write_bytes(data)
    print(f"banner.cgfx : {len(vertices)} sommets, {len(faces)} triangles, {len(data) // 1024} Ko")


if __name__ == "__main__":
    main()
