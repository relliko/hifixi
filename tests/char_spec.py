"""char_spec: a character for tests/zone_view.cpp's ZONE_VIEW_CHAR. Writes its posed palette (as tests/chars_pose.py:
u32 bone count, then 16 float32 per bone) and prints the DATs to read as one, ';' between, relative to the game
folder (the first holds the skeleton), on one line starting "dats ".

    python tests/char_spec.py <out.bin> <spec>

spec, one of:
  - a DAT, or several with ';' between: "ROM2/0/52.DAT" (the Mithra NPC: a whole model in one file, its idl0), or a
    race's base file then its gear files, as charinject_test's CHARS_DATS
  - a player: "race:face:head:body:hands:legs:feet[:main[:sub]]", race 1-8 or hume-m, hume-f, elvaan-m, elvaan-f,
    taru-m, taru-f, mithra, galka; the rest the equipment's look numbers (the model ids the server sends: Phoenix's
    item_equipment.sql MId; 0 = nothing worn, the bare part), each below 256 (the slot tables' first range:
    research/ffxi-re/FFXiMain_Rendering_UI_Input_Manual.md 6.2.2 and F.6; main and sub below 512); a weapon 0 is left out
A player (or any list whose first file is a race's base file) stands in the race's idle as the game layers it (manual
6.3.2): idl0 from the base file B, idl1 from B + 1, idl2 from B + 3, the later over the earlier. Anything else in its
first file's idl0.
"""
import os
import struct
import sys

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'research', 'ffxi-re', 'tools')
sys.path.insert(0, os.path.abspath(TOOLS))
sys.path.insert(0, os.path.join(os.path.abspath(TOOLS), 'upscale'))
import chars  # noqa: E402
import modelfile  # noqa: E402

# (race: its base file id; face B + 8, head B + 40, body B + 296, hands B + 552, legs B + 808, feet B + 1064, main hand
# B + 1320, ranged B + 2344: the same for races 1-8; the off hand's first file apart)
BASES = {1: 7072, 2: 10248, 3: 13424, 4: 16600, 5: 19776, 6: 19776, 7: 23176, 8: 26352}
OFF_HAND = {1: 41199, 2: 42479, 3: 43759, 4: 45039, 5: 46319, 6: 46319, 7: 47599, 8: 48879}
NAMES = {'hume-m': 1, 'hume-f': 2, 'elvaan-m': 3, 'elvaan-f': 4, 'taru-m': 5, 'taru-f': 6, 'mithra': 7, 'galka': 8}


def rel_of(fid):
    rel = modelfile.dat_rel(fid)
    if rel is None:
        raise SystemExit('file id %d has no DAT' % fid)
    return rel.replace(os.sep, '/')


def main():
    out, spec = sys.argv[1], sys.argv[2]
    base_id = None
    if ':' in spec and '.dat' not in spec.lower():
        parts = spec.split(':')
        race = NAMES.get(parts[0].lower()) or int(parts[0])
        ids = [int(p) for p in parts[1:]] + [0] * 8
        base_id = BASES[race]
        dats = [rel_of(base_id), rel_of(base_id + 8 + ids[0])]
        for slot in range(5):
            if not 0 <= ids[1 + slot] < 256:
                raise SystemExit('look %d: only the first range (below 256) is known here' % ids[1 + slot])
            dats.append(rel_of(base_id + 40 + 256 * slot + ids[1 + slot]))
        if ids[6]:
            dats.append(rel_of(base_id + 1320 + ids[6]))
        if ids[7]:
            dats.append(rel_of(OFF_HAND[race] + ids[7]))
    else:
        dats = [d.replace('\\', '/') for d in spec.split(';') if d]
    ch = chars.read_chunks(dats[0])
    skel = next(chars.Skeleton(d) for n, k, d, f in ch if k == 0x29)
    if base_id is None:
        # (a list whose first file is a race's base file: the same idle)
        for b in set(BASES.values()):
            if rel_of(b).lower() == dats[0].lower():
                base_id = b
    if base_id is not None:
        motions = []
        for fid in (base_id, base_id + 1, base_id + 3):
            motions += [chars.Motion(n, d) for n, k, d, f in chars.read_chunks(rel_of(fid)) if k == 0x2B and n[:3] == 'idl']
    else:
        motions = [chars.Motion(n, d) for n, k, d, f in ch if k == 0x2B and n == 'idl0']
    pal = chars.pose(skel, motions, 0.0)
    with open(out, 'wb') as f:
        f.write(struct.pack('<I', skel.count))
        for m in pal:
            f.write(struct.pack('<16f', *m.reshape(-1)))
    print('pose %d bones, motions %s' % (skel.count, ' '.join(m.name for m in motions)))
    print('dats ' + ';'.join(d.replace('/', '\\') for d in dats))


if __name__ == '__main__':
    main()
