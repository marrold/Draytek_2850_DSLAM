# DrayBoot (U-Boot 1.1.5-DrayBoot-v-1.0.4) — boot and upgrade paths

Source: `drayboot-uboot-a0400000.bin`, LZMA-decompressed from the uImage at
flash 0x3DF0 (load = entry = 0xA0400000; PIC, `_gp` 0xA041EF50).
Disassembled with `tools/dbdis.py`.  Addresses below are link addresses.
"Confirmed" = read from the disassembly; "inferred" = not traced fully.

## Normal boot

`bootcmd=run flash_flash` → `bootm $(kernel_addr)`.

* **`kernel_addr` is unset** in this unit's env, so `bootm` gets no argument and
  uses `load_addr` = **0x83000000** (RAM).  Hence the console's
  `## Booting image at 83000000`.  (confirmed, do_bootm @0xA0407D38: argc<2 →
  `*0xA041DB30`.)
* do_bootm copies the 0x40-byte header from the image address and checks
  `0x27051956`.  Standard uImage handling follows (header CRC — "Bad Header
  Checksum" — data CRC, LZMA decompress; our RAM boots prove LZMA works).
  (confirmed @0xA0407E14)
* **No magic → "Bad Linux Magic Number" / "Try DrayOS~" → 0xA040DBB4**
  (confirmed):
  1. `len = *(u32*)0xB0050000`; if `len > 0x790000` → "Bin size too big~".
  2. checksum routine 0xA040D880 over `len/4 - 1` words at 0xB0050000 →
     "checksum fail~" if bad.  The routine sums n words and compares the
     complement with word n: i.e. the word sum of the whole len bytes (last
     word = fix-up) must be 0xFFFFFFFF (confirmed; the stock image also sums to
     0xFFFFFFFE over len+4 only because the next flash word is erased).
  3. cache flush, "Go~~", **memcpy(0x80008000, 0xB0050100, 0x8000)** — only
     32 KB, i.e. DrayOS starts with a small loader stub that pulls the rest of
     itself from flash — then jump to 0x80008000 (via 0xA040D8D4).

## TFTP-server upgrade mode (any key at the countdown)

Upload handler @0xA040DC80 (confirmed):
* `s1 = word0` of the received file (length); `> 0x790000` → "Bin size over max~".
* **Product check:** header **byte 4** (high byte of word1; 0x10 in stock) — if
  not 0xFF, its low nibble must equal the low nibble of flash byte
  **0xB000FFE8** (0x00 on this unit) else "Product Number unmatch...".
  0xFF skips the check.
* checksum routine 0xA040D880 over the words → abort if bad.
* **writes the file to flash at 0xB0050000** (0xA040DA74(buf, 0xB0050000, len)).
* if env `kernel_addr` exists and ≠ 0xB0050000: `setenv kernel_addr b0050000;
  saveenv`.
* A related routine (0xA040D914) prints "FW mode= / ONUM= / PNUM=" from bytes
  0x3E / 0x3C / 0x3D of a received *uImage-style* header and applies the same
  0xFFE8 product-nibble check to PNUM — not traced further.

It never writes below 0x50000 in this path (confirmed for the .all handler;
the other upload variants are inferred to be similar).

## Recipe: booting OpenWrt from flash

**Route A (simplest, chosen):** a plain OpenWrt uImage (+ rootfs, i.e. the
normal lantiq sysupgrade layout) at **0x50000**, and once at the DrayBoot
prompt: `setenv kernel_addr 0xb0050000; saveenv`.  `bootm 0xb0050000` then sees
the uImage magic and boots it natively.
* Reversible: a stock `.all` written by TFTP recovery lands at 0x50000; with
  kernel_addr=0xb0050000 bootm finds no uImage magic → "Try DrayOS" as today.
* Caveat: `saveenv` rewrites the env at 0x7F0000, whose 64 KB erase sector also
  holds DrayOS's sysconfig (0x7F1000).  Whether U-Boot preserves the rest of
  the sector is not traced; assume DrayOS config may be lost (it is in the
  flash backup).
* First install can't go through TFTP recovery (that path stores DrayTek
  format, not a bare uImage): write it from RAM-booted OpenWrt (`mtd write`) or
  from DrayBoot (`tftpboot` + `erase`/`cp.b` to 0xB0050000…).

**Route B (no env change):** a DrayTek-format image at 0x50000 — length word,
word1 with product byte 0x10 (or 0xFF), 0xFFFFFFFF sum over L bytes — whose first 32 KB at
+0x100 is a MIPS loader (runs at 0x80008000) that decompresses the kernel from
flash.  Needs a custom loader (OpenWrt's lzma-loader with kernel-in-flash
support is the model).  Only worth it if touching the env is undesirable.
