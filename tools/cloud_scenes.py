"""Skies to compare HiFi XI's clouds with the game's (docs/clouds-as-the-game.md), from the game's files:

    python tools/cloud_scenes.py scenes            writes build/sky_scenes.txt: a sky each, as its weather's records light it
    build/grass_test.exe clouds                    draws each without the game's sheets followed and with them (WARP)
    python tools/cloud_scenes.py pictures <folder> the game's own sheets through the same camera beside both, and the
                                                   figures (the sky 25 degrees up and higher: mean colour, deviation)
"""
import os
import sys
from multiprocessing import Pool

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bake_clouds as bc   # noqa: E402
import zone_weather as zw  # noqa: E402

SCENES = [(245, 'clod', 12.0), (245, 'clod', 18.22), (245, 'clod', 22.0), (245, 'suny', 15.0), (245, 'fine', 10.0), (245, 'mist', 12.0),
          (100, 'clod', 9.0), (100, 'suny', 12.0), (100, 'suny', 21.0), (2, 'thdr', 14.0), (117, 'wind', 14.0), (112, 'snow', 12.0)]


def minutes(n):
    return int(n[:2]) * 60 + int(n[2:])


def record(zone, weather, hour):
    for (env, name), frames in zw.weathers(zone).items():
        if name == weather:
            break
    else:
        return None
    keys = sorted(frames, key=minutes)
    m = hour * 60
    i = max([k for k in range(len(keys)) if minutes(keys[k]) <= m], default=len(keys) - 1)
    a, b = zw.decode(frames[keys[i]]), zw.decode(frames[keys[(i + 1) % len(keys)]])
    span = (minutes(keys[(i + 1) % len(keys)]) - minutes(keys[i])) % 1440 or 1440
    f = ((m - minutes(keys[i])) % 1440) / span
    mix = lambda k: (np.array(a[k], float) * (1 - f) + np.array(b[k], float) * f)
    return mix('zone_diffuse'), float(mix('zone_intensity')), mix('fog'), mix('gradient'), np.array(a['heights'])


def scenes():
    n = 0
    with open('build/sky_scenes.txt', 'w') as out:
        for zone, weather, hour in SCENES:
            r = record(zone, weather, hour)
            if r is None:
                print('zone %d has no %s' % (zone, weather))
                continue
            sun, power, fog, grad, heights = r
            v = [*sun, power, *fog, *grad.reshape(-1), *heights]
            out.write('%d %s %.2f %s\n' % (zone, weather, hour, ' '.join('%.4f' % x for x in v)))
            n += 1
    print(n, 'scenes')


def dome(grad, heights, el):
    h = np.degrees(el) / 90.0
    return np.stack([np.interp(h, heights, grad[:, k]) for k in range(3)], -1) / 255.0


FRAME = None


def share(frame):
    global FRAME
    FRAME = frame
    bc.RAYS, bc.ELEV = frame[4], frame[5]


def one(line):
    W, H, el, high, _, _, folder = FRAME
    p = line.split()
    zone, weather, hour = int(p[0]), p[1], float(p[2])
    tag = '%d_%s_%05.2f' % (zone, weather, hour)
    f = np.array([float(a) for a in p[3:]])
    sky = dome(f[7:31].reshape(8, 3), f[31:39], np.maximum(el, 0))
    rgb, hid = bc.composite(bc.sheets(bc.zc.zone_dat_path(zone)).get(weather, []), hour)
    small = (len(range(1, H, 3)), len(range(1, W, 3)))
    up = lambda a: np.asarray(Image.fromarray(a.reshape(small).astype(np.float32)).resize((W, H), Image.BILINEAR))
    game = np.stack([up(rgb[:, k]) for k in range(3)], -1) + (1 - up(hid))[..., None] * sky
    trio = [(np.clip(game, 0, 1) * 255).astype(np.uint8)]
    for k in ('before', 'after'):
        trio.append(np.array(Image.open('build/scene_%s_%s.ppm' % (tag, k)).convert('RGB')))
    trio[0][el <= 0] = trio[1][el <= 0]
    im = Image.fromarray(np.concatenate(trio, 1))
    d = ImageDraw.Draw(im)
    for i, name in enumerate(('the game', 'HiFi XI before', 'HiFi XI after')):
        d.text((8 + i * W, 6), '%s: zone %d %s %d:%02d' % (name, zone, weather, int(hour), round(hour % 1 * 60)), fill=(255, 255, 255), stroke_width=2, stroke_fill=(0, 0, 0))
    im.save(os.path.join(folder, tag + '.png'))
    luma = np.array([.3, .59, .11])
    return '%-16s' % tag + '  '.join('%-6s %3.0f %3.0f %3.0f dev %4.1f' % (n, *a[high].mean(0), (a[high] @ luma).std())
                                     for n, a in zip(('game', 'before', 'after'), trio)), im


def pictures(folder):
    os.makedirs(folder, exist_ok=True)
    cam = [float(x) for x in open('build/sky_scenes_cam.txt').read().split()]
    W, H, px, py, pz = int(cam[0]), int(cam[1]), cam[2], cam[3], cam[4]
    view = np.array(cam[5:21]).reshape(4, 4)
    x, y = np.meshgrid((np.arange(W) + 0.5) / W * 2 - 1, 1 - (np.arange(H) + 0.5) / H * 2)
    v = np.stack([x / px, y / py, np.full_like(x, pz)], -1)
    w = v @ view[:3, :3].T
    w /= np.linalg.norm(w, axis=-1, keepdims=True)
    el = np.arcsin(np.clip(-w[..., 1], -1, 1))
    part = w[1::3, 1::3]   # (the sheets along a ray in nine: soft pictures, and quick)
    bc.RAYS, bc.ELEV = part.reshape(-1, 3), np.degrees(el[1::3, 1::3]).reshape(-1)
    high = (el > np.radians(25)) & (np.abs(x - 0.18) > 0.12)   # (not the test's pole)
    global FRAME
    FRAME = (W, H, el, high, bc.RAYS, bc.ELEV, folder)
    lines = open('build/sky_scenes.txt').read().splitlines()
    with Pool(8, initializer=share, initargs=(FRAME,)) as pool:
        rows = []
        for text, im in pool.imap(one, lines):
            print(text)
            rows.append(im)
    sheet = Image.new('RGB', (rows[0].width, sum(r.height for r in rows)))
    at = 0
    for r in rows:
        sheet.paste(r, (0, at))
        at += r.height
    sheet.save(os.path.join(folder, 'all.png'))


if __name__ == '__main__':
    scenes() if sys.argv[1] == 'scenes' else pictures(sys.argv[2])
