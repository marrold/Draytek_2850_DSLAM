# Vigor 2850 — installing OpenWrt to flash (and getting back)

Basis: DrayBoot disassembly (`drayboot/DRAYBOOT.md`), DrayOS upgrade-handler
disassembly (below), flash backup (`research/backup/flash-20261220/`), RAM-boot testing
(`BOARD.md`).

## Layout (v2, compat_version 2.0 — from 2026-12-21)

| Flash | Contents | OpenWrt mtd |
|---|---|---|
| 0x000000–0x00FFFF | DrayBoot (stage 1 + U-Boot uImage @0x3DF0, MAC @0xFFF8) | uboot (ro) |
| 0x010000–0x04FFFF | DrayBoot config block | drayboot-cfg (ro) |
| 0x050000–0x05FFFF | **DrayTek header + lzma-loader** (64 KB) | loader |
| 0x060000–0x7DFFFF | **firmware**: uImage + squashfs + jffs2 overlay (mtdsplit by name) | firmware |
| 0x7E0000–0x7EFFFF | fwdiag | fwdiag (ro) |
| 0x7F0000–0x7FFFFF | U-Boot env (4 KB) + DrayOS sysconfig, one 64 KB sector | ubootconfig (ro) |

The kernel takes its command line from the DTB (`CONFIG_MIPS_CMDLINE_FROM_DTB`),
so DrayBoot's bootargs (console=ttyS1, mtdparts=, root=) are ignored.

(v1, 2026-12-20: plain uImage at 0x50000, `firmware` = 0x50000–0x7DFFFF, booted
via `kernel_addr=0xb0050000`.  v1 → v2 needs the `.all` once; sysupgrade
refuses because of the compat version.)

## Boot mechanism

`bootcmd=run flash_flash` → `bootm $(kernel_addr)`.  Stock: `kernel_addr`
unset → bootm looks at RAM 0x83000000 → no uImage → **"Try DrayOS"**: header
at 0xB0050000 (length ≤ 0x790000, word sum 0xFFFFFFFF over the length bytes),
then copy 32 KB from 0xB0050100 to 0x80008000 and jump.  With
`kernel_addr=0xb0050000` (this unit) bootm sees the DrayTek header, not a
uImage, and takes the same path.

v2 puts a DrayTek header in front of OpenWrt, so both env states work:
the 32 KB at +0x100 is OpenWrt's lantiq **lzma-loader** (okli mode:
`FLASH_OFFS=0x60000`, `KERNEL_MAGIC=0x27051956`, fixed argc/argv), which
relocates itself to 0x82000000, finds the uImage at 0xB0060000, decompresses
it to 0x80002000 and starts it.  Nothing in DrayBoot or its env is changed.

## The DrayTek `.all` format (from stock 3.8.8.2 + DrayOS disassembly)

* **bin part**: word0 = L, word1 = product<<24 | (L − 0xc) (product 0x10:
  low nibble must equal flash byte 0xFFE8, or 0xFF = any), 0x08: 16-byte
  signature, code at 0x100; L bytes in total, the last word being the fix-up:
  32-bit BE word sum of all L bytes = 0xFFFFFFFF.  (Both checksum routines,
  DrayBoot 0xA040D880 and DrayOS 0x805D3A5C, are called with n = L/4 − 1 and
  test ~sum(w[0..n−1]) == w[n].  The 0xFFFFFFFE "over L+4 bytes" rule in
  earlier notes only held because flash after the stock bin part is erased;
  the first v2 .all used it and DrayBoot rejected it silently after "BIN:".)
  DrayOS limit L ≤ 0x700000; DrayBoot ≤ 0x790000.  Written to 0x50000.
* **web part** (DrayOS only; DrayBoot ignores it): same header/sum rule,
  word1 = W − 0xe, ≤ 0x400000, written at the next 64 KB boundary after the
  bin part (stock: "PFS/1.0" page store at 0x5A0000).
* DrayOS web upload (`/WebFwUpgrade.cgi`, handler ~0x803F5300) and FTP
  (`Router.bin`, ~0x80268400) share the platform check 0x8026B8AC (product
  nibble, plus a loader-version gate skipped when product bit 0x40 is set)
  and the checksum routine 0x805D3A5C.

`openwrt-…-draytek.all` (built by `scripts/mkdraytek.py`): bin part = 64 KB
loader block (header, loader, stashed "short" header at 0xE8 = 'OWRT' + the
words for L = 0x10000, block fix-up word at 0xFFFC) + the sysupgrade payload
(uImage + squashfs + jffs2 marker) + the bin fix-up word; web part (at offset
L) = a 68-byte note, which lands in rootfs_data and is erased on first boot.  The checksum
of the installed header covers the whole image, so a preinit hook
(`/lib/preinit/79_draytek_loader_header`, before mount_root) copies the stashed
short header over words 0/1 on first boot: from then on only the 64 KB loader
block is checked, and normal sysupgrades of `firmware` keep it bootable.

## Before you install: what's unit-specific, and how to back it up

The install only rewrites the DrayOS code region (0x050000–0x7DFFFF: the
DrayTek loader slot + firmware).  Everything specific to *your* unit is
outside it and is never written (OpenWrt maps those partitions read-only):

| Flash | Contents | Unit-specific | Written by the install |
|---|---|---|---|
| 0x000000–0x00FFFF `uboot` | DrayBoot; **the MAC address at 0xFFF8**, DrayBoot's default IP / netmask | yes (MAC) | no |
| 0x010000–0x04FFFF `drayboot-cfg` | DrayOS's configuration (admin login, WAN, filters, …) | yes (your settings) | no |
| 0x050000–0x7DFFFF `loader` + `firmware` | DrayOS code + web pages | **no** (checked, below) | **yes** |
| 0x7E0000–0x7EFFFF `fwdiag` | empty on the unit examined | no | no |
| 0x7F0000–0x7FFFFF `ubootconfig` | U-Boot environment (its `ethaddr` is a placeholder; the real MAC is the one at 0xFFF8) + DrayOS system config | partly | no |

No serial number or licence key was found stored as data (a text search;
"License Key" / "myvigor" are strings inside the DrayOS code).  DrayTek's paid
features (e.g. web content filtering) are licensed on DrayTek's MyVigor
service against the serial number on the label.

**Backing up, without a serial console:**
1. **Before installing**, in DrayOS: note the **serial number** from the
   label, and (optional) System Maintenance → **Configuration Backup** for
   your DrayOS settings.
2. Install OpenWrt (below).
3. **After installing**, in LuCI: System → Backup / Flash Firmware → **Save
   mtdblock contents**, and download `uboot`, `drayboot-cfg`, `fwdiag` and
   `ubootconfig` (64 + 256 + 64 + 64 KB).  They are byte-for-byte what was
   there before, since the install never writes them.  From a shell the same
   is `cat /dev/mtd0 > uboot.bin` etc. (`/proc/mtd` lists them).
4. The DrayOS code itself comes back from DrayTek's firmware download
   ("Going back to stock").  It is not unit-specific: on the unit examined
   the whole region was byte-for-byte DrayTek's official
   **`v2850_a9_3882.all`** (3.8.8.2, the download with modem code 2471201;
   DrayTek UK's legacy Vigor 2850 page also has `_a_` = 211801 and `_a4_` =
   232201): code part at 0x50000 and web part at 0x5A0000 both identical.
   The rest of the region is erased, plus the tail of an older, longer web
   part (0x720000–0x755000, GIF/JS) and 1.6 KB of zeros at 0x7D0804: nothing
   per-unit.  Note which modem-code variant your unit runs (DrayOS's
   System Status page) if you want exactly the same DrayOS back.

A full dump of the whole flash, *before* anything is written, needs the
serial console: RAM-boot an OpenWrt initramfs from the `DrayBoot #` prompt
(TFTP, `bootm`; nothing from flash is mounted), then `cat /dev/mtdN` over
SSH, twice, and compare.  That is how `research/backup/flash-20261220/` was
made.

## Install

* **From stock DrayOS** (**tested 2026-12-21**, DrayOS 3.8.8.2): System
  Maintenance → Firmware Upgrade → upload the `.all` **renamed to match
  `V2850\w*.all`** (e.g. `V2850_openwrt.all`; the page's JavaScript rejects
  other names) → "Congratulation! Firmware file has been uploaded successfully" → restart.  On reboot: Try DrayOS
  → loader → preinit header fix-up → OpenWrt (defaults: DHCP client on the
  bridged LAN).
  **Wait for "Congratulation! Firmware file has been uploaded successfully"**: the "Firmware Upgrade is in
  progress… must NOT be interrupted" page stays up for about 8 minutes (DrayOS
  writes ~5 s per 64 KB block and logs `Flash Wt done` on the console after
  *each* block, not once at the end).  Restarting before the last block leaves
  a bad checksum: DrayBoot prints `Try DrayOS~ / checksum fail~` and waits in
  TFTP recovery at 192.168.1.1 (seen 2026-12-22) — reinstall from there with
  the TFTP method below; nothing else is damaged.
* **From DrayBoot TFTP recovery** (any key at the countdown, router at
  192.168.1.1): `tftp -m binary 192.168.1.1 -c put …-draytek.all`.
  **Tested 2026-12-21** (v1 → v2 on this unit): `BIN: len=650008` → erase/write
  → loader banner → `- draytek: shrinking loader header checksum …` → boot;
  the following reboot passes DrayBoot's check with the short header.
  Retested 2026-12-22 (stock 3.8.8.2 → published image after an interrupted
  web upgrade): upload 7 s, `BIN: len=610008, block=98` + the web part, then
  OpenWrt boots by itself, ~1 min in all.  DrayBoot also enters this mode by
  itself whenever the checksum fails.
* **From OpenWrt v1 (this unit)**, without touching the running rootfs:
  RAM-boot the v2 **initramfs** (TFTP, `bootm 0x83000000`; nothing from flash
  is mounted), copy the `.all` to /tmp, then
  ```
  L=$(( 0x$(hexdump -n4 -e '4/1 "%02x"' /tmp/x.all) ))
  dd if=/tmp/x.all bs=64k count=1 2>/dev/null | mtd write - loader
  dd if=/tmp/x.all bs=64k skip=1 2>/dev/null | head -c $((L - 65536)) | mtd write - firmware
  reboot
  ```
  or use DrayBoot TFTP recovery (above), which also tests that path.
* **From OpenWrt v2**: normal `sysupgrade` with the `squashfs-sysupgrade.bin`.

**Published images** (built with `PUBLIC=1`) don't contain the Metanoia DSP
firmware.  After the first boot, with internet access on the LAN, use **Network
→ VDSL → Download VDSL firmware** or run `vdsl-firmware-install --restart`
(BUILD.md, "Two kinds of image").  Until then the VDSL line stays down.

Expected first boot: `Try DrayOS~ / Go~~`, then the loader's banner
("OpenWrt kernel loader for MIPS based SoC … Looking for OpenWrt image… found
at 0xb0060000"), then "- draytek: shrinking loader header checksum …" in
preinit, then the normal OpenWrt boot.

First boot also logs `mount_root: failed to sync jffs2 overlay` when it moves from the temporary tmpfs overlay to jffs2. It's harmless (2026-12-22): the settings written on first boot were on jffs2 and survived a reboot, and later boots mount jffs2 directly.

## Old procedure (v1, 2026-12-20)

1. DrayBoot prompt (any key, then Ctrl-C): `setenv kernel_addr 0xb0050000`,
   `saveenv`, `reset` → expect `## Booting image at b0050000 ... Bad Linux
   Magic Number / Try DrayOS~ / Go~~` and DrayOS boots.  (saveenv rewrites the
   64 KB sector at 0x7F0000, which also holds DrayOS's config: it may be lost;
   it's in the backup, mtd4.)
2. RAM-boot the OpenWrt initramfs (TFTP, `bootm 0x83000000`).
3. In OpenWrt: copy the matching `squashfs-sysupgrade.bin` to /tmp,
   `sysupgrade -n -v /tmp/…sysupgrade.bin` (writes mtd `firmware` only).
4. Reboot → DrayBoot → `## Booting image at b0050000` → OpenWrt from flash;
   first boot formats the jffs2 overlay.

## Recovery

The TFTP server's directory has `drayos-3882-full.all` (stock DrayOS 3.8.8.2 bin part + its
web pages, rebuilt from the flash backup; `research/backup/restore/`), the older
`drayos-3882-stock.all` (bin part only: DrayOS boots but its web pages at
0x5A0000 stay overwritten by OpenWrt, and DrayBoot reads garbage as the web
length after writing it) and `firmware-0x50000-0x7e0000.bin` (raw region from the
backup).  DrayBoot itself (0x0–0x50000) is never written, so the prompt is
always reachable:

* **Byte-exact restore of the firmware region** at `DrayBoot #`:
  ```
  setenv ipaddr 192.168.1.20; setenv serverip 192.168.1.10
  tftpboot 0x80800000 vigor2850/firmware-0x50000-0x7e0000.bin
  protect off 0xb0050000 0xb07dffff
  erase 0xb0050000 0xb07dffff
  cp.b 0x80800000 0xb0050000 0x790000
  ```
* **DrayBoot TFTP recovery** (any key, leave it in "TFTP Server F/W Upgrade
  Mode" at 192.168.1.1): `tftp -m binary 192.168.1.1 -c put drayos-3882-full.all`
  from a host on 192.168.1.x.  The handler checks length/product nibble/sum and
  writes it to 0xB0050000.
* **Back to stock boot**: `setenv kernel_addr` (unset) + `saveenv`, or leave it
  — DrayOS boots either way.
* Last resort: full `research/backup/flash-20261220/full.bin` via a flash programmer
  (DrayICE/EJTAG header J3 is unpopulated).

## Done on this unit (2026-12-20) — `research/logs/flash-owrt-01.log`
1. `setenv kernel_addr 0xb0050000; saveenv` — DrayBoot did a *partial* erase
   of 0xB07F0000–0xB07F0FFF only (DrayOS sysconfig in the same sector kept).
   Reset → `Booting image at b0050000 / Bad Linux Magic / Try DrayOS / Go~~`,
   DrayOS boots: the variable is harmless to stock.
2. RAM-boot `research/image/20261220h` initramfs; `sysupgrade -T` OK.
3. `sysupgrade -n -v` (from the serial console): ~2 min write of mtd2.
4. Reboot → `Booting image at b0050000`, `Verifying Checksum ... OK`, kernel;
   mtdsplit: kernel 0x50000, rootfs 0x357186, **rootfs_data 0x610000–0x7E0000
   (1.8 MB jffs2)**.  First boot: tmpfs overlay while jffs2 formats, then
   `switching to jffs2 overlay` (a `failed to sync jffs2 overlay` message on
   first boot; uci-defaults results nevertheless present).
5. Reboot test: back in ~33 s, settings persisted (LAN addresses, SSH key,
   vdsl network), VDSL service starts in CO mode.
DrayOS no longer present in flash; restore per "Recovery" above.
