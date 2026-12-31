"""
The texture tool as it sits in HiFi XI's folder (bootloader/hifixi-texpack), with everything it needs to make a pack and
nothing to download: laid out here from its parts, each third-party file checked against the hash it was tested with.

    python -I tools/lay_texpack.py <out folder> --parts <folder> [--exe build/hifixi-texpack.exe]

--parts: a folder with texconv.exe, models-hdcube/ and upscaler/ (realesrgan-ncnn-vulkan.exe, vcomp140.dll) as the tool's own
zip and get-upscaler lay them out. Only the HDCube model goes in: x4plus isn't used by the menu. Licences: LICENCES.txt.
"""
import argparse
import hashlib
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# (from Real-ESRGAN's release v0.2.5.0, DirectXTex may2026 and HDCube: docs/texture-pack/upscaler.md)
PARTS = {
    'texconv.exe': ('texconv.exe', 'dcfdec10244e02cf5037fba089c55fb7e1326b1c8181742d77d15fa5cb5eef06'),
    'upscaler/realesrgan-ncnn-vulkan.exe': ('upscaler/realesrgan-ncnn-vulkan.exe', '07e49f7cbb4ede01ae4dd4c399d3a7e5846e3d2085c3128eff881e55cb7b1a0c'),
    'upscaler/vcomp140.dll': ('upscaler/vcomp140.dll', '8f72ef2e483465444b2059fc6744d6cb22cd8d8a27f6fa56befd2a42dcd0f78b'),
    'models-hdcube/PROVENANCE.txt': ('upscaler/models/PROVENANCE-hdcube.txt', None),
    'models-hdcube/realesrgan-hdcube-x4.param': ('upscaler/models/realesrgan-hdcube-x4.param', '44b9db926798e1db80604bc66d92facfb4f7397a8eae7e6c93f4f71e30df793d'),
    'models-hdcube/realesrgan-hdcube-x4.bin': ('upscaler/models/realesrgan-hdcube-x4.bin', 'bceee5fdefe51110416c96bffe5d9e09b6b5751c635bcbe512252894afbbcd7b'),
}


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--parts', required=True)
    ap.add_argument('--exe', default=os.path.join(ROOT, 'build', 'hifixi-texpack.exe'))
    a = ap.parse_args()
    if os.path.exists(a.out):
        sys.exit('%s is there already: give a new folder' % a.out)
    files = [(a.exe, 'hifixi-texpack.exe', None), (os.path.join(ROOT, 'data', 'texpack-licences.txt'), 'LICENCES.txt', None)]
    files += [(os.path.join(a.parts, src), dst, want) for src, (dst, want) in PARTS.items()]
    for src, dst, want in files:
        if not os.path.isfile(src):
            sys.exit('missing: ' + src)
        if want and sha256(src) != want:
            sys.exit('not the file that was tested: ' + src)
    total = 0
    for src, dst, _ in files:
        to = os.path.join(a.out, dst)
        os.makedirs(os.path.dirname(to), exist_ok=True)
        shutil.copyfile(src, to)
        total += os.path.getsize(to)
        print('%s  %s' % (sha256(to), dst))
    print('%d files, %.1f MB in %s' % (len(files), total / 1e6, a.out))


if __name__ == '__main__':
    main()
