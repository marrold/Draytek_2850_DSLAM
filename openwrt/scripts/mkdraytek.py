#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Build a DrayTek ".all" firmware file that installs OpenWrt on a Vigor 2850.

The file is accepted by the stock firmware's web/FTP upgrade and by DrayBoot's
TFTP recovery.  Layout (all words big-endian):

  bin part, L bytes (written to flash 0x50000):
    0x00000  word0 = L
             word1 = product << 24 | (L - 0xc)
             0x08  16-byte signature copied from stock images
             0xe8  'OWRT' + short word0 + short word1   (first-boot stash)
    0x00100  lzma-loader (DrayBoot copies 32 KB from here to 0x80008000)
    0x0fffc  fix-up word: the 64 KB block on its own is a valid part (L=0x10000)
    0x10000  OpenWrt kernel uImage + rootfs  (-> flash 0x60000 = "firmware")
    L - 4    fix-up word
  web part at offset L (written at the next 64 KB boundary in flash, inside
  OpenWrt's rootfs_data, which is formatted on first boot):
    word0 = W, word1 = W - 0xe, note text, fix-up word

Checksum rule (DrayBoot 0xa040d880, DrayOS 0x805d3a5c, both called with
len/4 - 1): ~sum(words[0 .. len/4 - 2]) == words[len/4 - 1], i.e. the 32-bit
big-endian word sum of the whole part (fix-up included) is 0xffffffff.

After the first boot a preinit hook copies the stashed short header over
words 0/1, so the checksum covers only the 64 KB loader block and normal
sysupgrades of the "firmware" partition keep the device bootable.

usage: mkdraytek.py --loader loader.bin --image kernel+rootfs.bin -o out.all
"""
import argparse, struct, sys

BLOCK = 0x10000
DRAYOS_BIN_MAX = 0x700000       # DrayOS upload limit for the bin part
DRAYBOOT_BIN_MAX = 0x790000     # DrayBoot limit
STOCK_SIG = bytes.fromhex('7244 6b6d 6661 6172 7954 6564 6563 7a00'.replace(' ', ''))
SUM = 0xffffffff


def words(b):
    return struct.unpack('>%dI' % (len(b) // 4), b)


def fixup(b):
    """value of the word appended to b so that the word sum is SUM"""
    return (SUM - sum(words(b))) & 0xffffffff


def part(data, word1):
    """DrayTek part: header words + data + fix-up word; returns bytes"""
    b = bytearray(data)
    b += b'\0' * (-len(b) % 4)
    n = len(b) + 4
    b[0:8] = struct.pack('>II', n, word1(n))
    b += struct.pack('>I', fixup(b))
    assert sum(words(b)) & 0xffffffff == SUM
    return bytes(b)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--loader', required=True)
    ap.add_argument('--image', required=True, help='kernel uImage + rootfs (no metadata)')
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('--product', type=lambda x: int(x, 0), default=0x10)
    a = ap.parse_args()

    loader = open(a.loader, 'rb').read()
    image = open(a.image, 'rb').read()
    if len(loader) > 0x8000:
        sys.exit('mkdraytek: loader is %d bytes, DrayBoot copies only 32 KB' % len(loader))
    if image[:4] != b'\x27\x05\x19\x56':
        sys.exit('mkdraytek: image does not start with a uImage header')
    w1 = lambda n: (a.product << 24) | (n - 0xc)

    # 64 KB loader block in its final ("short") form
    blk = bytearray(BLOCK)
    short_len = BLOCK
    blk[0:8] = struct.pack('>II', short_len, w1(short_len))
    blk[8:8 + len(STOCK_SIG)] = STOCK_SIG
    blk[0xe8:0xf4] = b'OWRT' + struct.pack('>II', short_len, w1(short_len))
    blk[0x100:0x100 + len(loader)] = loader
    blk[BLOCK - 4:] = struct.pack('>I', fixup(blk[:BLOCK - 4]))
    assert sum(words(blk)) & 0xffffffff == SUM

    binpart = part(bytes(blk) + image, w1)
    L = len(binpart)
    if L > DRAYOS_BIN_MAX:
        sys.exit('mkdraytek: bin part %#x exceeds the DrayOS limit %#x' % (L, DRAYOS_BIN_MAX))
    assert L <= DRAYBOOT_BIN_MAX
    note = b'\0' * 8 + b'OpenWrt installer: no DrayOS web pages in this image.\n'
    webpart = part(note, lambda n: n - 0xe)

    with open(a.output, 'wb') as f:
        f.write(binpart + webpart)
    print('mkdraytek: %s: bin %#x + web %#x bytes, loader %d bytes'
          % (a.output, len(binpart), len(webpart), len(loader)))


if __name__ == '__main__':
    main()
