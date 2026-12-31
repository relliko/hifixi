"""The shine look book (docs/character-shine-plan.md, task 1): every armour piece and weapon the game marks shiny, as
contact sheets, to find what's marked but isn't metal.

  python tools/shine_lookbook.py <out folder> [slot ...]     (slots: head body hands legs feet main; default all)

For Elvaan male and Mithra, looks 0-255 (main hand 0-511). A model is in it when a triangle of it has a material whose
dword 10 isn't 0. A cell: the piece as textured, then the same in grey with the shiny texels magenta, as strong as the
mask (alpha / 128); armour from the front and from the back, a weapon from its flat side. Looks of a slot and race with
the same shapes and textures share a cell. Prints the counts (the survey's: head 135, body 169, hands 45, legs 39, feet
35, main 383, both races) and writes index.tsv: sheet, cell, race, slot, looks, strengths, textures, the skin-coloured
share of the shiny texels. Needs ../research/ffxi-re/tools (chars.py, chartex.py) and the game's files; reads only.
"""
import collections
import hashlib
import os
import sys
from concurrent.futures import ProcessPoolExecutor

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.abspath(os.path.join(HERE, '..', '..', 'research', 'ffxi-re', 'tools'))
sys.path[:0] = [TOOLS, os.path.join(TOOLS, 'upscale')]
import chars  # noqa: E402
import chartex  # noqa: E402
import modelfile  # noqa: E402

RACES = {'elvaan-m': 13424, 'mithra': 23176}
SLOTS = {'head': (40, 256), 'body': (296, 256), 'hands': (552, 256), 'legs': (808, 256), 'feet': (1064, 256), 'main': (1320, 512)}
SURVEY = {'head': 135, 'body': 169, 'hands': 45, 'legs': 39, 'feet': 35, 'main': 383}
S = 150            # a picture's side
COLS, ROWS = 4, 7  # cells a sheet
_pose = {}


def rel(fid):
    r = modelfile.dat_rel(fid)
    return r.replace(os.sep, '/') if r else None


def pose_of(race):
    if race not in _pose:
        b = RACES[race]
        skel = next(chars.Skeleton(d) for n, k, d, f in chars.read_chunks(rel(b)) if k == 0x29)
        motions = [chars.Motion(n, d) for fid in (b, b + 1, b + 3) for n, k, d, f in chars.read_chunks(rel(fid)) if k == 0x2B and n[:3] == 'idl']
        _pose[race] = chars.pose(skel, motions, 0.0)
    return _pose[race]


def draw(parts, textures, right, down, near):
    """parts: (positions, triangles, uvs, texture names, shiny flags). Two S x S pictures along `near`: textured, mask."""
    P = np.concatenate([p for p, *_ in parts])
    sx, sy = P @ right, P @ down
    mid = ((sx.min() + sx.max()) / 2, (sy.min() + sy.max()) / 2)
    scale = S * 0.94 / max(np.ptp(sx), np.ptp(sy), 1e-6)
    tex_img, mask_img = np.full((S, S, 3), 48.0), np.full((S, S, 3), 48.0)
    zb = np.full((S, S), np.inf)
    for pos, tris, uvs, texs, shiny in parts:
        X, Y, Z = (pos @ right - mid[0]) * scale + S / 2, (pos @ down - mid[1]) * scale + S / 2, -(pos @ near)
        for t, uv, tn, sh in zip(tris, uvs, texs, shiny):
            if max(t) >= len(pos):
                continue
            t = list(t)
            xs, ys, zs = X[t], Y[t], Z[t]
            x0, x1 = int(max(xs.min(), 0)), int(min(xs.max() + 1, S - 1))
            y0, y1 = int(max(ys.min(), 0)), int(min(ys.max() + 1, S - 1))
            den = (ys[1] - ys[2]) * (xs[0] - xs[2]) + (xs[2] - xs[1]) * (ys[0] - ys[2])
            if x0 > x1 or y0 > y1 or abs(den) < 1e-9:
                continue
            gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
            a = ((ys[1] - ys[2]) * (gx - xs[2]) + (xs[2] - xs[1]) * (gy - ys[2])) / den
            b = ((ys[2] - ys[0]) * (gx - xs[2]) + (xs[0] - xs[2]) * (gy - ys[2])) / den
            c = 1 - a - b
            z = a * zs[0] + b * zs[1] + c * zs[2]
            win = (a >= -1e-6) & (b >= -1e-6) & (c >= -1e-6) & (z < zb[y0:y1 + 1, x0:x1 + 1])
            if not win.any():
                continue
            im = textures.get(tn)
            if im is None:
                texel = np.broadcast_to(np.array([90, 90, 90, 128.0]), gx.shape + (4,))
            else:
                h, w = im.shape[:2]
                u = np.clip((a * uv[0][0] + b * uv[1][0] + c * uv[2][0]) * w, 0, w - 1).astype(int)
                v = np.clip((a * uv[0][1] + b * uv[1][1] + c * uv[2][1]) * h, 0, h - 1).astype(int)
                texel = im[v, u].astype(float)
            if not sh:
                win &= texel[..., 3] > 0x22  # (a shine's alpha is its mask, never a hole)
            zb[y0:y1 + 1, x0:x1 + 1][win] = z[win]
            col = np.minimum(texel[..., :3] * 1.7, 255)
            tex_img[y0:y1 + 1, x0:x1 + 1][win] = col[win]
            grey = np.repeat((col @ [0.3, 0.59, 0.11])[..., None] * 0.6 + 20, 3, axis=2)
            if sh:
                m = np.minimum(texel[..., 3:4] / 128, 1)
                grey = grey * (1 - m) + (grey * [0.6, 0.1, 0.6] + [150, 0, 150]) * m
            mask_img[y0:y1 + 1, x0:x1 + 1][win] = grey[win]
    return np.concatenate([tex_img, mask_img], axis=1)


def one(job):
    race, slot, look = job
    r = rel(RACES[race] + SLOTS[slot][0] + look)
    if r is None:
        return None
    try:
        chunks = chars.read_chunks(r)
    except OSError:
        return None
    raw = {}
    for n, k, d, f in chunks:
        if k == 0x20 and len(d) > 57:
            raw.setdefault(d[1:17].decode('latin1'), d)
    parts, names, strengths, key = [], set(), set(), hashlib.md5()
    pal = pose_of(race)
    for n, k, d, f in chunks:
        if k != 0x2A:
            continue
        try:
            m = chars.Mesh(n, d)
        except Exception:
            continue
        shiny = [bool(x and x['env']) for x in m.mats]
        for x, tn, sh in zip(m.mats, m.tex, shiny):
            if sh:
                names.add(tn)
                strengths.add(round(x['shine']))
        key.update(repr((m.tris, m.tex, shiny)).encode())
        for pos, tris, uvs, texs in chars.skin(m, pal):
            if len(pos):
                parts.append((pos, tris, uvs, texs, shiny))
    if not names or not parts:
        return None
    textures = {}
    for tn in {t for p in parts for t in p[3] if t}:
        if tn in raw:
            key.update(raw[tn])
            t = chartex.Tex(raw[tn])
            im = t.rgba()
            if im is not None:
                textures[tn] = im
    y = np.array([0, 1.0, 0])
    if slot == 'main':
        P = np.concatenate([p[0] for p in parts])
        _, _, V = np.linalg.svd(P - P.mean(0), full_matrices=False)
        pic = draw(parts, textures, V[0], V[1], V[2])
    else:  # (the model's front is its +x)
        z, x = np.array([0, 0, 1.0]), np.array([1.0, 0, 0])
        pic = np.concatenate([draw(parts, textures, z, y, x), draw(parts, textures, -z, y, -x)], axis=1)
    # the shiny texels' colour: how much of them is skin-coloured (only to say where to look first)
    skin = total = 0
    for pos, tris, uvs, texs, shiny in parts:
        for uv, tn, sh in zip(uvs, texs, shiny):
            if sh and tn in textures:
                im = textures[tn]
                h, w = im.shape[:2]
                p = np.mean(uv, axis=0)
                q = im[int(np.clip(p[1] * h, 0, h - 1)), int(np.clip(p[0] * w, 0, w - 1))].astype(float)
                total += 1
                skin += q[0] > 60 and 1.15 < q[0] / max(q[1], 1) < 2.2 and 1.05 < q[1] / max(q[2], 1) < 2.2
    return race, slot, look, key.hexdigest(), np.clip(pic, 0, 255).astype(np.uint8), sorted(strengths), sorted(names), skin / max(total, 1)


def main():
    out = sys.argv[1]
    slots = sys.argv[2:] or list(SLOTS)
    os.makedirs(out, exist_ok=True)
    jobs = [(r, s, i) for s in slots for r in RACES for i in range(SLOTS[s][1])]
    with ProcessPoolExecutor(8) as pool:
        found = [x for x in pool.map(one, jobs, chunksize=8) if x]
    count = collections.Counter(x[1] for x in found)
    wrong = [s for s in slots if count[s] != SURVEY[s]]
    print(' '.join(f'{s} {count[s]}' for s in slots), '- as the survey' if not wrong else '- NOT the survey\'s: ' + ' '.join(wrong))
    rows = []
    for s in slots:
        for r in RACES:
            cells = collections.OrderedDict()
            for x in found:
                if x[0] == r and x[1] == s:
                    cells.setdefault(x[3], []).append(x)
            cells = list(cells.values())
            for at in range(0, len(cells), COLS * ROWS):
                page = cells[at:at + COLS * ROWS]
                name = f'{s}-{r}-{at // (COLS * ROWS) + 1}'
                w = page[0][0][4].shape[1] + 8
                img = Image.new('RGB', (w * COLS, (S + 30) * ((len(page) + COLS - 1) // COLS)), (20, 20, 24))
                pen = ImageDraw.Draw(img)
                for k, same in enumerate(page):
                    x = same[0]
                    px, py = k % COLS * w, k // COLS * (S + 30)
                    looks = ','.join(str(q[2]) for q in same)
                    img.paste(Image.fromarray(x[4]), (px, py + 26))
                    pen.text((px + 2, py), f'{looks[:44]}  shine {"/".join(map(str, x[5]))}'[:w // 6], fill='white')
                    pen.text((px + 2, py + 12), ' '.join(t[8:].strip() for t in x[6])[:w // 6], fill=(170, 170, 170))
                    rows.append((name, k + 1, r, s, looks, '/'.join(map(str, x[5])), '|'.join(x[6]), f'{x[7]:.2f}'))
                img.save(os.path.join(out, name + '.png'))
    with open(os.path.join(out, 'index.tsv'), 'w', encoding='utf-8') as f:
        f.write('sheet\tcell\trace\tslot\tlooks\tstrengths\ttextures\tskin\n')
        for row in rows:
            f.write('\t'.join(map(str, row)) + '\n')
    print(f'{len(rows)} cells on {len({r[0] for r in rows})} sheets in {out}')
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main())
