"""The armed stance and run as the game would pose them, for motion_test's "stance": python tests\\stance_oracle.py
build\\motion   (Square Enix's data: written into build only, never committed)

One file a body, stance_<body>.bin: u32 bones, u32 cases; a case: u32 the motion file's id, u32 moving (0 stands, 1 runs,
2 walks), f32 the phase (frames), then the pose out of a fight and the pose wanted, 12 floats a bone (rows x y z, place).
"""
import os
import struct
import sys

import numpy as np

here = os.path.dirname(os.path.abspath(__file__))
tools = os.path.join(here, '..', '..', 'research', 'ffxi-re', 'tools')
sys.path[:0] = [tools, os.path.join(tools, 'upscale')]
import chars  # noqa: E402
import modelfile  # noqa: E402

# (the base file, the one-weapon sets, the two-weapon sets: src/motion/stance.cpp has the last two)
BODIES = dict(hume_m=(7072, 9672, 40815), hume_f=(10248, 12848, 42095), elvaan_m=(13424, 16024, 43375), elvaan_f=(16600, 19200, 44655),
              taru=(19776, 22376, 45935), mithra=(23176, 25776, 47215), galka=(26352, 28952, 48495))


def even(motion):
    """Its turns the short way from frame to frame: some of the game's change sign between two, and its straight mix of
    those flips the bone over for a moment (stance.cpp doesn't)."""
    for turns, _, _ in motion.tracks.values():
        for f in range(1, turns.shape[1]):
            if turns[:, f] @ turns[:, f - 1] < 0:
                turns[:, f] = -turns[:, f]
    return motion


def motions(file):
    return {n: even(chars.Motion(n, d)) for n, k, d, _ in chars.read_chunks(modelfile.dat_rel(file)) if k == 0x2B and n[:3] in ('idl', 'btl', 'run', 'wlk')}


def flat(skeleton, parts, frame):
    m = chars.pose(skeleton, parts, frame)
    # (pass 2 of 0347D0, which chars.pose leaves out: each bone's axes by its scale and its parents'. A bow is shrunk to
    # nothing in the unarmed motions)
    size = np.ones((skeleton.count, 3))
    for i in range(skeleton.count):
        for part in parts:
            s = part.sample(i, frame)
            if s is not None:
                size[i] = s[2]
        if i:
            size[i] = size[i] * size[skeleton.parent[i]]
    return np.concatenate([m[:, r, :3] * size[:, r:r + 1] for r in range(3)] + [m[:, 3, :3]], axis=1).astype('<f4').tobytes()


for name, (base, one, two) in BODIES.items():
    chunks = chars.read_chunks(modelfile.dat_rel(base))
    sk = chars.Skeleton(next(d for n, k, d, _ in chunks if k == 0x29))
    own = {**motions(base), **motions(base + 1), **motions(base + 3)}
    out, cases = b'', 0
    for file in (one + 1, one + 5, two):
        armed = motions(file)
        for moving, family, wanted in ((0, 'idl', ('btl0', 'btl1')), (1, 'run', ('run1',)), (2, 'wlk', ('wlk1',))):
            layers = [own[family + '0'], own[family + '1'], own[family + '2']]
            for phase in (0.0, 3.25, 8.5):
                out += struct.pack('<IIf', file, moving, phase) + flat(sk, layers, phase)
                out += flat(sk, layers + [armed[w] for w in wanted] + [own[family + '2']], phase)
                cases += 1
    with open(os.path.join(sys.argv[1], 'stance_%s.bin' % name), 'wb') as f:
        f.write(struct.pack('<II', sk.count, cases) + out)
    b0 = [w for w in ('btl0', 'btl1', 'run1') if 0 in motions(one + 1)[w].tracks]
    print(name, sk.count, 'bones', cases, 'cases; bone 0 moved by', b0, 'layers share', len(set(own['idl0'].tracks) & set(own['idl1'].tracks)))
