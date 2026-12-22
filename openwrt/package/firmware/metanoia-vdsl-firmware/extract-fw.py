#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Extract the Metanoia DSP firmware package from a vendor firmware image.

Supported input: Planet VC-230N firmware zip (or the .bin inside it):
  uImage (LZMA) -> kernel -> LZMA initramfs (newc cpio) -> */firmware_package.b

usage: extract-fw.py INPUT(.zip|.bin) OUTPUT [--name firmware_package.b] [--sha256 HEX]

Only the Python standard library is used (runs on any OpenWrt build host).
"""
import argparse, hashlib, lzma, struct, sys, zipfile

UIMAGE_MAGIC = 0x27051956


def die(msg):
    sys.exit('extract-fw: ' + msg)


def load(path):
    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as z:
            bins = [n for n in z.namelist() if n.lower().endswith('.bin')]
            if len(bins) != 1:
                die('expected one .bin in %s, found %r' % (path, bins))
            return z.read(bins[0])
    with open(path, 'rb') as f:
        return f.read()


def unlzma(buf):
    d = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE)
    try:
        return d.decompress(buf)
    except lzma.LZMAError:
        return None


def uimage_payload(img):
    magic, _, _, size = struct.unpack('>IIII', img[:16])
    if magic != UIMAGE_MAGIC:
        die('not a uImage')
    comp = img[31]
    data = img[64:64 + size]
    if comp == 0:
        return data
    if comp == 3:
        out = unlzma(data)
        if out is None:
            die('uImage LZMA payload did not decompress')
        return out
    die('unsupported uImage compression %d' % comp)


HEX = set(b'0123456789abcdefABCDEF')


def is_cpio(buf):
    return buf[:6] in (b'070701', b'070702') and set(buf[6:110]) <= HEX


def find_cpio(kernel):
    pos = kernel.find(b'070701')             # uncompressed initramfs
    while pos >= 0:
        if is_cpio(kernel[pos:pos + 110]):
            yield kernel[pos:]
        pos = kernel.find(b'070701', pos + 1)
    pos = 0
    while True:
        # LZMA "alone" header: lc/lp/pb props 0x5d, then a 32-bit dict size
        pos = kernel.find(b'\x5d\x00\x00', pos)
        if pos < 0:
            return
        out = unlzma(kernel[pos:])
        if out and is_cpio(out[:110]):
            yield out
        pos += 1


def cpio_files(buf):
    off = 0
    while off + 110 <= len(buf):
        hdr = buf[off:off + 110]
        if not is_cpio(hdr):
            return
        f = [int(hdr[6 + 8 * i:14 + 8 * i], 16) for i in range(13)]
        fsize, nsize = f[6], f[11]
        name = buf[off + 110:off + 110 + nsize - 1].decode('latin-1')
        doff = (off + 110 + nsize + 3) & ~3
        if name == 'TRAILER!!!':
            return
        yield name, buf[doff:doff + fsize]
        off = (doff + fsize + 3) & ~3


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('input')
    ap.add_argument('output')
    ap.add_argument('--name', default='firmware_package.b')
    ap.add_argument('--sha256')
    a = ap.parse_args()

    kernel = uimage_payload(load(a.input))
    for cpio in find_cpio(kernel):
        for name, data in cpio_files(cpio):
            if name.split('/')[-1] == a.name:
                h = hashlib.sha256(data).hexdigest()
                if a.sha256 and h != a.sha256.lower():
                    die('%s: sha256 %s, expected %s' % (name, h, a.sha256))
                with open(a.output, 'wb') as f:
                    f.write(data)
                print('extract-fw: %s (%d bytes, sha256 %s)' % (name, len(data), h))
                return
    die('%s not found in %s' % (a.name, a.input))


if __name__ == '__main__':
    main()
