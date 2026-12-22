#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Tests for openwrt/scripts/mkdraytek.py, the DrayTek ".all" packer.

Checks the rules DrayOS and DrayBoot apply before writing an upload
(docs/FLASHING.md, "The DrayTek .all format"), and the short header that the
first-boot hook copies into place.  A mistake here is what stops a router
booting, so each rule has its own test.

usage: python3 tests/test_mkdraytek.py
"""
import os, struct, subprocess, sys, tempfile, unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MKDRAYTEK = os.path.join(ROOT, 'openwrt', 'scripts', 'mkdraytek.py')
SUM = 0xffffffff
BLOCK = 0x10000


def words(b):
    return struct.unpack('>%dI' % (len(b) // 4), b)


def wsum(b):
    return sum(words(b)) & 0xffffffff


class MkDraytek(unittest.TestCase):

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def path(self, name):
        return os.path.join(self.tmp.name, name)

    def blob(self, n):
        return os.urandom(n)

    def run_mk(self, loader, image, *extra):
        with open(self.path('loader.bin'), 'wb') as f:
            f.write(loader)
        with open(self.path('image.bin'), 'wb') as f:
            f.write(image)
        return subprocess.run([sys.executable, MKDRAYTEK, '--loader', self.path('loader.bin'),
                               '--image', self.path('image.bin'), '-o', self.path('out.all')]
                              + list(extra), capture_output=True, text=True)

    def build(self, loader_len=20000, image_len=300001, *extra):
        loader = self.blob(loader_len)
        image = b'\x27\x05\x19\x56' + self.blob(image_len - 4)
        r = self.run_mk(loader, image, *extra)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(self.path('out.all'), 'rb') as f:
            out = f.read()
        return loader, image, out

    def test_bin_part_header_and_checksum(self):
        _, _, out = self.build()
        L, w1 = struct.unpack('>II', out[:8])
        self.assertEqual(L % 4, 0)
        self.assertEqual(w1 >> 24, 0x10, 'product byte')
        self.assertEqual(w1 & 0xffffff, L - 0xc)
        self.assertEqual(wsum(out[:L]), SUM, 'bin part word sum')
        self.assertLessEqual(L, 0x700000, 'DrayOS upload limit')

    def test_stock_signature(self):
        _, _, out = self.build()
        self.assertEqual(out[8:24], bytes.fromhex('72446b6d6661617279546564 65637a00'.replace(' ', '')))

    def test_loader_and_image_positions(self):
        loader, image, out = self.build()
        self.assertEqual(out[0x100:0x100 + len(loader)], loader)
        self.assertEqual(out[BLOCK:BLOCK + len(image)], image)

    def test_odd_image_length_is_padded(self):
        for n in (300001, 300002, 300003, 300004):
            _, _, out = self.build(image_len=n)
            L = struct.unpack('>I', out[:4])[0]
            self.assertEqual(wsum(out[:L]), SUM, 'image length %d' % n)

    def test_web_part(self):
        _, _, out = self.build()
        L = struct.unpack('>I', out[:4])[0]
        web = out[L:]
        W, w1 = struct.unpack('>II', web[:8])
        self.assertEqual(len(web), W)
        self.assertEqual(w1, W - 0xe)
        self.assertEqual(wsum(web), SUM, 'web part word sum')

    def test_short_header_stash(self):
        """After the first-boot hook, the 64 KB loader block passes on its own"""
        _, _, out = self.build()
        blk = bytearray(out[:BLOCK])
        self.assertEqual(blk[0xe8:0xec], b'OWRT')
        stash = blk[0xec:0xf4]
        self.assertEqual(struct.unpack('>II', stash), (BLOCK, 0x10 << 24 | (BLOCK - 0xc)))
        blk[0:8] = stash
        self.assertEqual(wsum(blk), SUM, 'loader block with the short header')

    def test_product_option(self):
        _, _, out = self.build(20000, 300000, '--product', '0xff')
        L, w1 = struct.unpack('>II', out[:8])
        self.assertEqual(w1 >> 24, 0xff)
        self.assertEqual(wsum(out[:L]), SUM)
        self.assertEqual(struct.unpack('>I', out[0xf0:0xf4])[0] >> 24, 0xff)

    def test_largest_loader(self):
        loader, _, out = self.build(loader_len=0x8000)
        self.assertEqual(out[0x100:0x8100], loader)

    def test_refuses_big_loader(self):
        r = self.run_mk(self.blob(0x8001), b'\x27\x05\x19\x56' + self.blob(1000))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('32 KB', r.stderr)

    def test_refuses_non_uimage(self):
        r = self.run_mk(self.blob(1000), b'\0\0\0\0' + self.blob(1000))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('uImage', r.stderr)

    def test_refuses_too_big_for_drayos(self):
        image = b'\x27\x05\x19\x56' + bytes(0x700000 - BLOCK)
        r = self.run_mk(self.blob(1000), image)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('DrayOS limit', r.stderr)


if __name__ == '__main__':
    unittest.main(verbosity=2)
