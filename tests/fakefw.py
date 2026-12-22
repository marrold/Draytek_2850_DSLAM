#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Make a stand-in for a Planet VC-230N firmware zip, for tests.

The real zip holds proprietary firmware, so tests use one with the same
structure and random contents:

  zip -> BIN (uImage: 64-byte header, LZMA kernel) -> kernel with an LZMA
  initramfs (newc cpio) at OFFSET bytes -> mtd/bin/firmware_package.b

usage: fakefw.py DIR [--offset N] [--bin NAME] [--seed N]

Writes DIR/firmware_package.b and DIR/fw.zip, and prints
"FW_SHA256 ZIP_SHA256 BIN OFFSET" on one line.
"""
import argparse, hashlib, lzma, os, random, struct, zipfile


def cpio_newc(entries):
    """entries: (name, mode, data); returns a newc archive with a trailer"""
    out = bytearray()
    for ino, (name, mode, data) in enumerate(entries + [('TRAILER!!!', 0, b'')], 1):
        nb = name.encode() + b'\0'
        fields = [ino, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(nb), 0]
        out += b'070701' + b''.join(b'%08X' % f for f in fields) + nb
        out += b'\0' * (-len(out) % 4)
        out += data
        out += b'\0' * (-len(out) % 4)
    return bytes(out)


def uimage(payload, name=b'Linux Kernel Image'):
    # magic, hcrc, time, size, load, ep, dcrc, os, arch, type, comp (3 = lzma)
    hdr = struct.pack('>IIIIIIIBBBB32s', 0x27051956, 0, 0, len(payload),
                      0x80002000, 0x80002000, 0, 5, 5, 2, 3, name)
    return hdr + payload


def make(d, offset=4096, binname='FW_TEST_v1.0.bin', seed=1):
    rnd = random.Random(seed)
    fw = bytes(rnd.getrandbits(8) for _ in range(20000))
    initramfs = cpio_newc([('mtd', 0o40755, b''), ('mtd/bin', 0o40755, b''),
                           ('mtd/bin/firmware_package.b', 0o100644, fw)])
    # filler without 0x5d, so no false LZMA header comes before the initramfs
    kernel = b'K' * offset + lzma.compress(initramfs, format=lzma.FORMAT_ALONE)
    binimg = uimage(lzma.compress(kernel, format=lzma.FORMAT_ALONE))
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, 'firmware_package.b'), 'wb') as f:
        f.write(fw)
    zpath = os.path.join(d, 'fw.zip')
    with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('readme.txt', 'test firmware\n')
        z.writestr(binname, binimg)
    with open(zpath, 'rb') as f:
        zsum = hashlib.sha256(f.read()).hexdigest()
    return hashlib.sha256(fw).hexdigest(), zsum, binname, offset


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dir')
    ap.add_argument('--offset', type=int, default=4096)
    ap.add_argument('--bin', default='FW_TEST_v1.0.bin')
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    print(*make(a.dir, a.offset, a.bin, a.seed))


if __name__ == '__main__':
    main()
