"""The game's own cloud sheets, measured: for each zone and weather how much of the sky they hide, how uneven they are
and what grey they are through the day (docs/clouds-as-the-game.md).

    python tools/bake_clouds.py <out.txt>            every zone's line (data/worldfx-clouds.txt), and a summary
    python tools/bake_clouds.py --picture <zone> <weather> <hour> <out.png>     the sheets over a dark and a light sky

A cloud sheet is an effect generator in the zone DAT's <env>/weat/<weather>/ whose element rides the camera (flags bits 2
and 22), blends by its alpha (letter D) and names a textured mesh all round the sky. Each is drawn here as the game draws
it (notes-effects-draw: 0x1F D3M and its MMB fallback) along rays over the sky, the sheets over each other in their sort
order (create op 30, the larger first). The effect reader is the research folder's (research/ffxi-re/tools).

Where a zone has several environments with the weather, the first one's (the default's).

A line: the zone, the weather's folder, the share of the sky hidden on average 25 degrees up and higher (0..1), how
uneven that is (its standard deviation), the same share 3 to 15 degrees up, how mottled
their grey is at noon (its luminance's standard deviation over its mean), then the sheets' colour at 0:00, 1:00 .. 23:00
(r g b, 0..255: what is seen of them, by how much of each shows).
"""
import os
import struct
import sys
from multiprocessing import Pool

import numpy as np

RE = r'C:\code\LSB\research\ffxi-re\tools'
sys.path.insert(0, RE)
sys.path.insert(0, r'C:\code\LSB\reshade-worldfx\tools')
import effects_gen as eg      # noqa: E402
import effects_geo as geo     # noqa: E402
import effects_play as ep     # noqa: E402
import effects_upd as eu      # noqa: E402
import zone_collision as zc   # noqa: E402
import bake_shadow_geo as bsg  # noqa: E402

AZ, EL = 96, 30
SKIP = ('com', 'sta', 'thun', 'lih', 'lig', 'suns', 'sun1', 'sun2', 'rain', 'moon')   # (comets, stars, lightning, sun: not clouds)


def rays():
    az = (np.arange(AZ) + 0.5) / AZ * 2 * np.pi
    el = np.radians((np.arange(EL) + 0.5) * 3.0)
    a, e = np.meshgrid(az, el)
    return np.stack([np.cos(e) * np.sin(a), -np.sin(e), np.cos(e) * np.cos(a)], -1).reshape(-1, 3), np.degrees(e).reshape(-1)


RAYS, ELEV = rays()


def cast(tri, uv, col):
    """The nearest hit of each ray from the middle: (hit, uv, colour)."""
    a, b, c = tri[:, 0], tri[:, 1], tri[:, 2]
    n = len(RAYS)
    best, out_uv, out_col = np.full(n, np.inf), np.zeros((n, 2)), np.zeros((n, 4))
    e1, e2 = b - a, c - a
    for k in range(len(tri)):
        p = np.cross(RAYS, e2[k])
        det = p @ e1[k]
        ok = np.abs(det) > 1e-9
        inv = np.where(ok, 1.0 / np.where(ok, det, 1.0), 0.0)
        u = (p @ -a[k]) * inv
        q = np.cross(-a[k], e1[k])
        v = (RAYS @ q) * inv
        t = (e2[k] @ q) * inv
        hit = ok & (u >= -1e-6) & (v >= -1e-6) & (u + v <= 1 + 1e-6) & (t > 0) & (t < best)
        if hit.any():
            w = 1 - u[hit] - v[hit]
            best[hit] = t[hit]
            out_uv[hit] = w[:, None] * uv[k, 0] + u[hit, None] * uv[k, 1] + v[hit, None] * uv[k, 2]
            out_col[hit] = w[:, None] * col[k, 0] + u[hit, None] * col[k, 1] + v[hit, None] * col[k, 2]
    return np.isfinite(best), out_uv, out_col


def sample(img, uv):
    h, w = img.shape[:2]
    x, y = uv[:, 0] * w - 0.5, uv[:, 1] * h - 0.5
    i, j = np.floor(x).astype(int), np.floor(y).astype(int)
    f, g = (x - i)[:, None], (y - j)[:, None]
    at = lambda m, n: img[n % h, m % w]
    return (at(i, j) * (1 - f) + at(i + 1, j) * f) * (1 - g) + (at(i, j + 1) * (1 - f) + at(i + 1, j + 1) * f) * g


def sheets(path):
    """{weather: [(sort, rgb and alpha functions of the day)]} of a zone DAT."""
    d = open(path, 'rb').read()
    chunks = geo.walk(d)
    texs = geo.texture_index(d, [c for c in chunks])
    out = {}
    cache, first = {}, {}
    for off, name, kind, size, folder, span in chunks:
        if kind != 5 or '/weat/' not in '/' + folder:
            continue
        weather = folder.split('weat/')[1].split('/')[0]
        env = folder.split('weat/')[0]
        if first.setdefault(weather, env) != env:
            continue
        g = eg.parse(d[off:off + size])
        el = g['element']
        if not el or el['kind'] != 0x0B or (el['flags'] & 0x400004) != 0x400004 or el['model_name'].startswith(SKIP):
            continue
        create = {c[1]: c for c in g['lists']['create']}
        lists = eu.lists_of(d[off:off + size])
        words = read_create(d, off)
        letter = words.get(0x1E, [0])[0] & 0xFF
        if letter not in (0x44, 0):   # (additive glows aren't cover)
            continue
        model = None
        for c in chunks:
            if c[1] == el['model_name'] and c[2] in (0x1F, 0x2E) and c[4] == folder:
                model = c
                break
        if model is None:
            continue
        key = model[0]
        scale = np.array(struct.unpack('<3f', struct.pack('<3I', *words.get(0x0F, [0x3F800000] * 3)[:3])))
        rot = struct.unpack('<3f', struct.pack('<3I', *words.get(0x09, [0, 0, 0])[:3]))
        parts = []
        body = d[model[0] + 16:model[0] + model[3]]
        if model[2] == 0x2E:
            b = bsg.decrypt_mmb(bytearray(body))
            for tex, bl, pos, uv, tri, col in ep.MmbModel._models(b, 48 if b[4] == 2 else 36):
                if len(tri):
                    parts.append((tex.decode('latin1'), pos[tri], uv[tri], col[tri].astype(np.float64), True))
        else:
            m = geo.parse_d3m(body)
            pos, uv = m['pos'].reshape(-1, 3, 3).astype(np.float64), m['uv'].reshape(-1, 3, 2).astype(np.float64)
            col = np.minimum(ep.raw_colour(m['col']).astype(np.float64) * 2, 1).reshape(-1, 3, 4)
            for tex, start, count in m['runs']:
                if tex is not None and count:
                    parts.append((tex, pos[start:start + count], uv[start:start + count], col[start:start + count], False))
        layer = [np.zeros((len(RAYS), 3)), np.zeros(len(RAYS))]
        for tex, pos, uv, col, mmb in parts:
            how, data = geo.find_texture(tex, span, texs)
            if data is None:
                continue
            if tex not in cache:
                cache[tex] = np.asarray(geo.decode_texture(data)[1]).astype(np.float64) / 255.0
            p = pos * scale
            c, s = np.cos(rot[1]), np.sin(rot[1])
            p = np.stack([p[..., 0] * c + p[..., 2] * s, p[..., 1], -p[..., 0] * s + p[..., 2] * c], -1)
            hit, at_uv, at_col = cast(p, uv, col)
            t = sample(cache[tex], at_uv)
            # colour and alpha before TFACTOR: MMB TEX x TF x DIFFUSE x 4, alpha x 8; D3M x 4, alpha x 8
            rgb, a = t[:, :3] * at_col[:, :3] * 4, t[:, 3] * at_col[:, 3] * 8
            new = hit & (layer[1] <= 0)
            layer[0][new], layer[1][new] = rgb[new], a[new]
        colour = struct.pack('<I', words.get(0x16, [0x80808080])[0])
        curves = {}
        frame = {c[1] for c in g['lists']['frame'] if c[1]}
        for op, bind in ((0x3C, 0x60), (0x3D, 0x61), (0x3E, 0x62), (0x3F, None)):
            if op not in frame:
                continue
            curves[op] = curve_of(d, off, op, chunks, folder)
        out.setdefault(weather, []).append((sort_of(words), layer, colour, curves, el['model_name']))
    return out


def read_create(d, off):
    """op -> its words, of a generator's create list (the last of each)."""
    p = off + struct.unpack_from('<I', d, off + 0x84)[0]
    out = {}
    while True:
        w = struct.unpack_from('<I', d, p)[0]
        if w & 0xFF == 0:
            return out
        n = (w >> 8) & 0x1F
        if n == 0:
            return out
        out[w & 0xFF] = list(struct.unpack_from('<%dI' % (n - 1), d, p + 4))
        out.setdefault('reg', {})[(w >> 13) & 0x3F] = (w & 0xFF, out[w & 0xFF])
        p += 4 * n


def sort_of(words):
    return struct.unpack('<f', struct.pack('<I', words[0x30][0]))[0] if 0x30 in words else 0.0


def curve_of(d, off, op, chunks, folder):
    """The keyframe curve a frame op uses: the create command of the same register names it."""
    p = off + struct.unpack_from('<I', d, off + 0x88)[0]
    reg = None
    while True:
        w = struct.unpack_from('<I', d, p)[0]
        if w & 0xFF == 0 or (w >> 8) & 0x1F == 0:
            break
        if w & 0xFF == op:
            reg = (w >> 13) & 0x3F
        p += 4 * ((w >> 8) & 0x1F)
    bound = read_create(d, off).get('reg', {}).get(reg)
    if bound is None or len(bound[1]) < 2:
        return None
    name = struct.pack('<I', bound[1][1]).decode('latin1')
    f = folder
    while True:
        for c in chunks:
            if c[2] == 0x19 and c[1] == name and c[4] == f:
                kf = eu.parse_keyframe(d[c[0] + 16:c[0] + c[3]])
                return kf, bound[1][2] if len(bound[1]) > 2 else 0
        if '/' not in f:
            return None
        f = f.rsplit('/', 1)[0]


def value(curve, x, missing):
    if curve is None:
        return missing
    return eu.eval_keyframe(curve[0], x, ease=bool(curve[1] & 0xF))


def composite(layers, hour):
    """(rgb premultiplied, hidden) along every ray."""
    x = hour / 24.0
    rgb, through = np.zeros((len(RAYS), 3)), np.ones(len(RAYS))
    for sort, (c, a), colour, curves, _ in sorted(layers, key=lambda l: -l[0]):
        tf = np.array([(eu.to_byte(value(curves[op], x, colour[i] / 255.0)) if op in curves else colour[i]) / 255.0
                       for i, op in enumerate((0x3C, 0x3D, 0x3E))])
        fade = min(max(value(curves[0x3F], x, 1.0), 0.0), 1.0) if 0x3F in curves else 1.0
        al = np.clip(a * colour[3] / 255.0 * fade, 0, 1)
        rgb = rgb * (1 - al)[:, None] + np.clip(c * tf, 0, 1) * al[:, None]
        through = through * (1 - al)
    return rgb, 1 - through


def measure(zone):
    try:
        path = zc.zone_dat_path(zone)
        found = sheets(path)
    except (OSError, TypeError, ValueError, KeyError, struct.error, IndexError) as e:
        return zone, {}, repr(e)
    out = {}
    w = np.cos(np.radians(ELEV))
    for weather, layers in found.items():
        high, low = ELEV >= 25, (ELEV >= 3) & (ELEV <= 15)
        greys = []
        for h in range(24):
            rgb, hid = composite(layers, h)
            ww = w * high
            greys.append((rgb * ww[:, None]).sum(0) / max((hid * ww).sum(), 1e-6) * 255 if hid[high].max() > 0 else np.zeros(3))
            if h == 12:
                mean = (hid * ww).sum() / ww.sum()
                spread = np.sqrt((((hid - mean) ** 2) * ww).sum() / ww.sum())
                own = (rgb @ np.array([0.3, 0.59, 0.11])) / np.maximum(hid, 1e-6)
                wh = hid * ww
                avg = (own * wh).sum() / max(wh.sum(), 1e-6)
                mottle = np.sqrt((((own - avg) ** 2) * wh).sum() / max(wh.sum(), 1e-6)) / max(avg, 1e-6)
                down = (hid * w * low).sum() / (w * low).sum()
        out[weather] = (mean, spread, down, mottle, np.array(greys))
    return zone, out, ''


def picture(zone, weather, hour, out):
    from PIL import Image
    rgb, hid = composite(sheets(zc.zone_dat_path(int(zone)))[weather], float(hour))
    rows = []
    for sky in ((0.32, 0.30, 0.38), (0.55, 0.65, 0.85)):
        im = rgb + (1 - hid)[:, None] * np.array(sky)
        rows.append(im.reshape(EL, AZ, 3)[::-1])
    Image.fromarray((np.clip(np.concatenate(rows), 0, 1) * 255).astype(np.uint8)).resize((AZ * 10, EL * 20)).save(out)


def main():
    if sys.argv[1] == '--picture':
        picture(*sys.argv[2:6])
        return
    with Pool(8) as pool:
        rows = sorted(pool.imap_unordered(measure, range(1, 300), chunksize=2), key=lambda r: r[0])
    by = {}
    errors = {}
    with open(sys.argv[1], 'w', newline='\n') as f:
        f.write("# The game's cloud sheets by zone and weather (tools/bake_clouds.py): zone weather hidden uneven low mottle, then r g b at 0:00 .. 23:00\n")
        for zone, out, why in rows:
            if why:
                errors[why[:90]] = errors.get(why[:90], 0) + 1
            for weather, (mean, spread, low, mottle, greys) in sorted(out.items()):
                by.setdefault(weather, []).append((zone, mean, spread, low, greys, mottle))
                f.write('%d %s %.3f %.3f %.3f %.3f %s\n' % (zone, weather, mean, spread, low, mottle, ' '.join('%d %d %d' % tuple(np.round(c)) for c in greys)))
    print('errors', errors)
    print('%-5s %5s  hidden (10/50/90%%)   uneven  low   mottle  grey 0h 6h 12h 18h 20h (median luma)' % ('name', 'zones'))
    for weather, r in sorted(by.items()):
        h = np.percentile([x[1] for x in r], [10, 50, 90])
        l = np.median([x[4] @ np.array([0.3, 0.59, 0.11]) for x in r], 0)
        print('%-5s %5d  %.2f %.2f %.2f        %.2f    %.2f  %.2f   %s' % (weather, len(r), *h, np.median([x[2] for x in r]), np.median([x[3] for x in r]), np.median([x[5] for x in r]),
                                                       ' '.join('%3d' % l[i] for i in (0, 6, 12, 18, 20))))


if __name__ == '__main__':
    main()
