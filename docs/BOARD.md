# Vigor 2850 — board observations (2026-12-20)

A running log: sections are dated and later ones supersede earlier ones.
The chips under the grey thermal pads are not visually identified; the boot
logs below confirm a Danube SoC and an AR8316 switch.  Current status: [NEXTSTEPS.md](NEXTSTEPS.md).

## Identified parts

| Ref | Part | Meaning |
|---|---|---|
| U5 | **MXIC MX29LV640EBTI-70G** (TSOP-48) | **64 Mbit = 8 MB** parallel CFI NOR, *bottom-boot* sectors.  Sits on a dual TSOP-48/TSOP-56 footprint (exposed pads, pin-55 marking), so the board also takes a 56-pin 128 Mbit part (e.g. MX29GL128) — that explains DrayOS code addressing up to 16 MB.  This unit has 8 MB.  A second flash on the underside is still not ruled out (underside not fully inspected yet). |
| U33 | EtronTech EM6AB160TSD-5G (TSOP-66) | 512 Mbit x16 DDR → **64 MB RAM** (confirms) |
| U15 | **Xilinx XC9572XL** (TQ100 CPLD) | Glue logic on the local bus.  Not in the firmware notes.  Likely candidate for the Metanoia HPI / address decode and/or extra LED/GPIO outputs. |
| (big pad, centre) | under thermal pad | presumably Danube SoC; 36.000 MHz crystal beside it |
| U29 | under thermal pad, QFP ~128 | AR8316 switch or Metanoia — 25.000 MHz crystal (Y1) next to it |
| T3 | Magcom ATP324S | DSL line transformer |
| — | Lankom LG-7203L | Ethernet magnetics |
| daughterboard | "V2850-V0B", 406-2850000-0B1, label 900-2850001-02G | 35.328 MHz crystal (a DSL clock), 2 surge GDTs, an unpopulated QFN footprint; sits by the line jack.  Function TBD. |
| CON1/CON2 | unpopulated long 2-row SMT footprints | expansion/module slots (no Wi-Fi radio or antennas fitted — likely a non-"n" unit) |

## Headers

* **J1** — 4-pin, populated, top edge by the power section.  Almost certainly
  the **UART**.  Identify pins with a meter before connecting: GND (continuity
  to ground), VCC (steady 3.3 V), TX (flickers during boot), RX.
* **"DrayICE" (J3)** — 2x5 footprint beside the SoC = DrayTek's name for
  **EJTAG**.  **Unpopulated** (bare through-holes): solder a 2x5 0.1" header.
  Pin 1 marked by the arrow.  Pinout to confirm (GND pins by continuity).
* U43/U44 ("2952", SOIC-8, underside) and U3 are power parts, not of interest.

## What this changes (2026-12-20)

*(All three since resolved below: 8 MB DTS and layout; EBU/GPIO values read
from DrayBoot and the DrayOS disassembly, no EJTAG needed; CPLD decode traced
in "CPLD + Metanoia host interface".)*

1. **Flash is 8 MB (confirmed by U-Boot).**  OPENWRT.md called 8 MB "the problem size".  The
   current sysupgrade is 6.8 MB; the DTS (16 MB, partitions to 0xfe0000) and
   `IMAGE_SIZE := 15616k` are wrong for 8 MB.  An 8 MB layout leaves very little
   overlay — trim packages (ADSL fw, rt2800 if no Wi-Fi) and shrink the
   partition map.  RAM (initramfs) boot is unaffected.
2. **EJTAG solves the "set at runtime" problem.**  Boot stock DrayOS, halt the
   CPU over EJTAG (OpenOCD, MIPS 24Kc), then read the live EBU ADDSEL/BUSCON
   (0xbe105320.., 0xbe105360..) and GPIO registers DrayOS configured.  Also gives
   a flash read-out and an unbrick path.
3. **The CPLD may sit between the Danube and the Metanoia.**  If so, the HPI
   register map/timing may differ from Planet's direct single-register port.
   Trace the Metanoia's data/CS lines: to the SoC directly, or to U15.

## First serial boot (2026-12-20, J1 = UART, 115200 8N1) — `research/logs/console.log`

* **Bootloader:** `U-Boot 1.1.5-DrayBoot-v-1.0.4 (Oct 17 2011)`, preceded by the
  Danube mask ROM (`ROM VER: 1.0.3`, `CFG 01`).  **`Hit any key to stop
  autoboot: 3`** — interruptible, 3 s.  `Type "run flash_nfs"` → stock-ish env.
* **Boot path:** `## Booting image at 83000000 ... Bad Linux Magic Number /
  Try DrayOS`.  U-Boot first tries the image as a **Linux uImage** and only
  falls back to DrayOS — so a proper uImage in the firmware slot should boot
  with no DrayTek wrapping.  ("Enter TFTP Server F/W Upgrade Mode" is also
  printed — the recovery mode.)
* **Flash: 8 MB** (U-Boot says so).  **RAM 64 MB** at 0xa0000000.  CPU 333 MHz
  (hpt 166.67 MHz), Danube chip version 5 (`MPS_CHIPID=50110083`).
* **Switch:** `athrs16_reg_init` → AR8316 confirmed.  MAC 00:1d:aa:a7:b8:48.
* **PCI bus empty** (no WLAN card); **ISDN detect failed** (no ISDN module).
* **ADSL:** Danube MEI 3.05 + PPE ATM firmware 1.1.0.2.1.13 load.
* **Metanoia HPI: `falcon_port = b0f00000`** → physical **0x10f00000**, i.e.
  **EBU CS0 at offset 0xF00000** — the flash chip-select, 15 MB in, above the
  8 MB flash.  So the XC9572XL CPLD decodes the high address lines to select
  the Metanoia on CS0.  This is why the firmware "reached 0xb0f00000" and why
  we wrongly inferred 16 MB flash.
  DTS: `metanoia@f00000 { reg = <0 0xf00000 0x1000>; }`, and shrink the flash
  node to `reg = <0 0 0x800000>`.
* **VDSL bring-up sequence printed by DrayOS** (useful for metanoia-ctl):
  HW reset → DSP firmware 196521 B (offset 65536) → binary driver 10528 B
  (offset 55008) → MIBs `profile 1.1.21.1 = 33f`, `carrier 1.1.2 = 0`,
  `vendor_ID 0.7.3.2`, `version 0.7.4.2`, `serial 0.7.5.2` → disconnect/connect
  Port0 → `Set MIB 2.1.9 = ed398e`.
* DrayOS serial menu: 1 IP, 2 password, 3 reboot, **4 Enable TFTP Server**,
  5 default mgmt port.  Firmware 3.8.8.2_2471201.

## DrayBoot shell (second boot)

* Any key at the countdown → **TFTP *server* recovery mode** (192.168.1.1,
  load 0x83000000).  **Ctrl-C** aborts it → `DrayBoot #` prompt.
* Commands: `tftpboot`, `bootm`, `go`, `md`, `cp`, `erase`, `protect`,
  `upgrade`, `setenv`/`saveenv`, `flinfo`, `ping`.  No `bdinfo`.
* **RAM boot path:** `setenv serverip <pc>; tftpboot 0x83000000 <initramfs>;
  bootm 0x83000000` (don't `saveenv`).  Default `serverip=192.168.1.91`.
* `flinfo`: MXIC 29LV640BB, 8 MB, 135 sectors (64 KB ×127, 8 KB ×8 at the top).
* Flash map from env (`f_*` vars):
  | Range | Name |
  |---|---|
  | 0x000000–0x00FFFF | uboot (DDR tuning cfg at 0xFFB8, 24 B) |
  | 0x010000–0x04FFFF | DrayBoot config (magic 0x12345678, IP, model 0x2850) — preserve |
  | 0x050000– … | DrayOS image, DrayTek header (`rDkmfaaryTedecz`); DrayBoot copies body to 0x83000000, tries Linux magic first |
  | 0x7EFC00 (0x400) | fwdiag |
  | 0x7F0000 (0x1000) | ubootconfig (env, MAC) |
  | 0x7F1000 (0xF000) | sysconfig (DrayOS config) |
* **Caution:** `md` across reserved EBU registers (0xbe105304…) hangs the bus
  — read only named registers (ADDSEL0/1 0xbe105320/24, BUSCON0/1 0xbe105360/64).

## Registers as left by DrayBoot (read one at a time, 2026-12-20)

| Reg | Addr | Value |
|---|---|---|
| EBU ADDSEL0 | 0xbe105320 | 0x10000031 |
| EBU ADDSEL1 | 0xbe105324 | 0x13000001 |
| EBU BUSCON0 | 0xbe105360 | 0x8001d195 |
| EBU BUSCON1 | 0xbe105364 | 0x8002d7ff |
| GPIO P0 OUT/IN/DIR | 0xbe100b10/14/18 | 0x2e00 / 0xbe08 / 0xf7f6 |
| GPIO P0 ALT0/ALT1/OD | 0xbe100b1c/20/24 | 0x9851 / 0x0001 / 0xf7f6 |
| GPIO P1 OUT/IN/DIR | 0xbe100b40/44/48 | 0x0000 / 0x04a1 / 0xfbde |
| GPIO P1 ALT0/ALT1/OD | 0xbe100b4c/50/54 | 0x0b87 / 0x0480 / 0xfbde |

These are the bootloader's settings, not DrayOS's: DrayOS may reprogram the EBU
and GPIOs before touching the Metanoia (it uses CS0+0xf00000; CS1 is set up
here at 0x13000000 by U-Boot).  Compare with OpenWrt's view after RAM boot.

## Network / TFTP (works)

Router LAN port on the bench LAN with a TFTP server (example addresses: router
192.168.1.20, TFTP server 192.168.1.10, files in `/srv/tftp/vigor2850/`).  At DrayBoot:
```
setenv ipaddr 192.168.1.20; setenv serverip 192.168.1.10; setenv netmask 255.255.255.0
tftpboot 0x83000000 vigor2850/<file>      # loads only; no autostart set
bootm 0x83000000                          # boot a uImage from RAM
```
Not saved (`saveenv` never run) — the settings vanish on reset.

## First OpenWrt RAM boot (2026-12-20) — `research/logs/boot-owrt-01.log`

* TFTP + `bootm 0x83000000` works: uImage verified, LZMA unpacked, kernel
  6.6.163 starts, `machine is DrayTek Vigor 2850`, 64 MB, 333 MHz, console on
  ttyLTQ0 @115200.
* **SoC ID not recognised:** MPS CHIPID 0x50110083 → part **0x110** (OpenWrt
  knows Danube only as 0x129/0x12B).  prom.c fell into `unreachable()` and
  printed "xRX200".  Fix: `patches-6.6/950-lantiq-danube-partid-0x110.patch`.
* **Panic in `ltq_pci_probe`** (data bus error) — PCI now disabled in the DTS
  (no PCI device on this unit).

## Second RAM boot (2026-12-20) — `research/logs/boot-owrt-02.log`

* With the 0x110 patch: **`SoC: Danube rev 1.5`**, no panic, init runs, shell.
* NOR: `ltq_nor` finds MXIC id 0x22cb, 8 MB; the 5 DTS partitions are created.
* USB: dwc2 controller up, root hub found.
* **AR8316 found** (`switch0: Atheros AR8316 rev. 1`), but `ar8316: unsupported
  mii mode: 2` → eth0 can't attach.  The driver only knows RGMII/GMII CPU-port
  values.  Fix: `patches-6.6/951-ar8316-mii-keep-postrip.patch` keeps the
  bootloader's POSTRIP (U-Boot's switch setup demonstrably works for TFTP)
  and logs its value.
* Placeholder reset GPIO (28) read as pressed → failsafe mode.  keys node removed.
* MAC random (`etop: invalid MAC`).  TODO: read `ethaddr` from the U-Boot env
  (ubootconfig @0x7f0000, text `ethaddr=00:1d:aa:a7:b8:48`) via board.d
  `mtd_get_mac_ascii`.
* busybox had no `devmem`; next build adds it + CONFIG_KERNEL_DEVMEM.

## Third RAM boot (2026-12-20) — `research/logs/boot-owrt-03.log` — **Ethernet working**

* Normal (non-failsafe) boot; `ar8316: ... keeping POSTRIP 0x01061b71`.
* Switch: AR8316 rev 1 (reg 0 = 0x1001).  The test cable is on **switch port 2**
  (100M FD).  Port 0 = CPU.
* Two things were needed (found by poking registers with devmem over MDIO):
  1. **ETOP_CFG (0x1e191808) = 0x14a** (bit 1 set).  OpenWrt's plain `mii`
     writes 0x148 → TX stalls after 4 frames, RX 0.  0x14a is exactly what the
     driver writes for `phy-mode = "rmii"`.
  2. **AR8316 CPU port status (0x100) = 0x7d (100M)** — the driver forces
     0x7e (1000M) on gigabit switches; at 1000M nothing passes.
  With both: ping to 192.168.1.10 ~1 ms, 0 % loss.  Made permanent via DTS
  `phy-mode = "rmii"` + the revised 951 ar8316 patch.
* MDIO from the shell (busybox devmem): ETOP MDIO_ACC 0x1e191804, request
  bit31, read bit30, phy<<21, reg<<16; AR8316 32-bit reg = page via phy 0x18
  reg 0, then phy 0x10|r2 regs r1/r1+1 (see ar8216.c split_addr).
* **Flash erase layout:** mtd0 reports 8 KB erase blocks — the small sectors
  are at the *bottom* (29LV640**BB** = bottom boot), not the top.
* **Real MAC is at flash 0xfff8** (binary, end of the uboot block, after IP
  0xc0a80101 / mask 0xffffff00).  The U-Boot env's `ethaddr=00:1A:DD:00:66:00`
  is a generic default; DrayBoot `setenv`s the real one at boot.  DTS now
  reads it with an nvmem cell (`macaddr_uboot_fff8`).

## Full flash backup (2026-12-20)

`research/backup/flash-20261220/` (read-only): `full.bin` (8 MiB) + `mtd0..4.bin`, dumped
twice from OpenWrt over SSH to another host and compared identical.  SHA256SUMS
alongside; full.bin = 8a8d3a4a…6909.  Spot-checked against U-Boot `md` reads
(0x10000 DrayBoot cfg, 0x50000 DrayOS header, env CRC 0x578825f4).

## Fourth RAM boot (2026-12-20) — `research/logs/boot-owrt-04.log` — clean
Ethernet up with no manual steps: MAC 00:1d:aa:a7:b8:48 (nvmem @0xfff8),
ETOP_CFG 0x14a, CPU port 100M FD, switch port 2 link, ping OK.
Bootloader boot/upgrade logic: `drayboot/DRAYBOOT.md`.

## Front-panel port map (2026-12-20, by moving a cable; `swconfig` link)

| Label | AR8316 port |
|---|---|
| LAN1 | 1 |
| LAN2 | 2 |
| LAN3 | 3 |
| 4/WAN (DrayOS: switchable LAN4 / Ethernet WAN) | 4 |
| CPU (Danube ETOP, MII 100M) | 0 |
| *none on the front panel* | **5** — candidate for the Metanoia VDSL data-plane MII (`dsl0`); check for link once the VDSL chip is up |

## Buttons (2026-12-20, GPIO input watch)
* **Reset** (front, recessed): **GPIO 3** (P0.3), active low.
* **WPS** (board-mounted, not reachable through the case on this model):
  **GPIO 21** (P1.5), active low.
Both plain GPIO (ALTSEL bits clear).  Baseline inputs: P0_IN 0xBE08, P1_IN 0x0421.

## LEDs (2026-12-20, STP bit sweep; front panel is 3x3)

```
ACT   WCF   DoS
USB   ADSL  VPN
WAN2  VDSL  QoS
```
Danube STP (`&gpios`, gpiochip "stp-xway", 24 bits, base 544 at runtime):
| Bit | LED | Polarity |
|---|---|---|
| 9 | ADSL | active **high** (re-tested 2026-12-21; bit 10 was wrong) |
| 10 | (none) | |
| 16 | WCF | low |
| 17 | (none) | |
| 18 | USB | low |
| 19 | DoS | low |
| 20 | QoS | low |
| 21 | VPN | low |
| 22 | WAN2 | low |
| 23 | ACT | low |
Bits 0–8, 11–15: nothing visible (bit 10 also nothing, 2026-12-21 retest).
The 2026-12-20 sweep mis-assigned ADSL to bit 10, so bit 9 was left undeclared
and ADSL lit whenever DrayBoot/DrayOS had left it set.  At reset the STP outputs 0, so all the
active-low LEDs light (that's the "all on" seen at power-up).  **VDSL** is not on
the STP — CPLD or Metanoia-driven; TODO(hw).  LAN port LEDs are on the RJ45s
(switch-driven).  ACT is used as the OpenWrt status LED.
Verified 2026-12-21 by an LED chase in panel order (ACT WCF DoS USB ADSL VPN WAN2 QoS,
ADSL on bit 9): each lit alone, in order.

## Feature image RAM boot (2026-12-20) — `research/logs/boot-owrt-05.log`
Image `research/image/20261220e/`: sysupgrade **6.03 MB** (kernel uImage 3.18 MB +
rootfs 2.85 MB) in the 7.56 MB slot → ~1.8 MB overlay.  Packages: pppoe-server
(rp-pppoe 4.0), pppd pppoe.so / pppol2tp.so / radius.so, xl2tpd, kmod-l2tp,
kmod-pppol2tp, WireGuard; no Wi-Fi, no ADSL.
* `reboot` from OpenWrt works (warm reset back into DrayBoot).
* Switch defaults from board.d: VLAN 1 = ports 1 2 3 4 0t, br-lan on eth0.1.
* LEDs green:{act,adsl,dos,qos,usb,vpn,wan2,wcf} registered; buttons reset
  (gpio 515 = 512+3) and wps (533 = 512+21) claimed by gpio-button-hotplug.
* RAM: 54 MB usable; 13.5 MB available while the rootfs sits in RAM (initramfs).
* Minor: `leds green:usb: Failed to get trigger sources` (usbport trigger
  wants a DT trigger-source; tidy up later).

## CPLD + Metanoia host interface (from DrayOS 3.8.8.2, 2026-12-20)

DrayOS decompressed from the flash dump: `research/drayos/drayos-3882.bin` (not published) (LZ4
container at flash 0x5667C, a DrayTek LZ4 decompressor (`draylz4.py`, not in this repository)).  **Runs at
0x8000E57C** (19,495 lui/addiu string refs line up at that base).  Helper:
`tools/drayos/osdis.py xref|dis`.

The XC9572XL decodes CS0 above the 8 MB flash:
* **0x10800000 (KSEG1 0xB0800000): write-only 16-bit latch.**  DrayOS keeps a
  shadow at 0x81C0A614; set/clear helpers 0x802CA0F4 / 0x802CA158, each wrapped
  by 0x802C9FA0/0x802C9FF4 which clear/restore BUSCON0 bit 31 (write disable).
  IO_Port_Init (0x802C9DFC) sets shadow 0x04 then sets 0x08 and 0x10 → **0x1C**
  running.  **Bit 0x10 = Metanoia reset, active low** ("VDSL HW Reset"
  0x802CAB44: set, clear, ~110 ms, set).  Bit 0x40 is pulsed by 0x802CABAC
  (another device reset).  Reads of this address float (not readable).
* **0x10F00000 (0xB0F00000): Metanoia HPI.**  write_hpi_8 (0x8033421C) =
  `sh (v | v<<8)`; read_hpi_8 (0x8033425C) = `lhu & 0xff`.  No delays inside;
  **no ready/IRQ GPIOs** (rdy/irq are RAM flags; the 0x40700004 / 0x40000010 /
  0x7C000008 code is dead Ralink reference-board code).
* **BUSCON0 = 0x8001D7FF** in IO_Port_Init (U-Boot: 0x8001D195; OpenWrt's NOR
  driver leaves 0x0001D195, WRDIS clear).  With 0x0001D7FF the HPI reads a
  steady 0x00FF; with U-Boot timing it floats.
* IO_Port_Init also drives GPIO 0, 26 (variant-dependent), 27, 29 as outputs
  high — purpose unknown (resets/enables).  It writes STP data reg bit 11
  (0xBE100BB8) in helpers next to the VDSL code — possibly the VDSL LED; the
  STP sweep didn't clearly show it (re-test bits 10/11).
* Probe at boot: writes `00 6c 31 00 00 00 45 71`, reads 8 bytes back
  (`00 6c 31 14 12 f0 1f c6` on a booted DrayOS).

Driver updated accordingly (`metanoia,hpi-16bit`, latch reg + reset mask,
`lantiq,ebu-buscon`); `/etc/config/vdsl` gains `enabled '0'` so nothing touches
the chip at boot until we run it by hand.

## First contact with the Metanoia (2026-12-20) — DSP firmware runs under our driver

* DrayOS firmware download, from disassembly: download_firmware(chip,stage,
  len,buf) @0x8032E8DC — stage 1 = "Reseting Chip" → VDSL HW Reset (latch
  0x10 pulse) → 500 ms; stage 2 = 0x803349D8: raw `write_hpi_8` per byte with
  a 1000-iteration busy loop (~6 us) between bytes, "." every 100 bytes, **no
  reads**; stage 3 = 100 ms + bookkeeping (set_mapper_ports).  The binary
  driver (0x8032EAA8) is **not** streamed raw: stage 2 only buffers it
  (0x81D02F7C); stage 3 sends it via the frame protocol (TODO: port).
* DrayOS's package is the same format as Planet's (magic a55aa500, 3-byte
  offset table @0x24, bindrv start @0x2CA / **length** @0x2CD); it sits at
  DrayOS image offset 0x9D7EB4, **CPE only** (CO slot empty).  Extracted:
  `research/drayos/firmware_package_drayos_cpe.b` (262,057 B).
* Result with `metanoia-ctl cpe firmware_package_drayos_cpe.b` (196,521 B in
  2.3 s) then `metanoia-ctl raw 8 500 00 6c 31 00 00 00 45 71`:
  - before download: `71 71 71 71 71 71 71 71` (bus echo, no chip)
  - **after: `00 6c 31 14 12 f0 1f c6`** — identical to DrayOS's boot log.
  The chip runs the DSP firmware and answers over the HPI.
* AR8316 port 5 still link-down (bindrv + MIB/connect not done yet).

## Frame + MIB protocol working (2026-12-20)

* **DSP frame** (Planet new_dsp_get/set, dsp_frame_exchange): 8 bytes out,
  8 bytes in, no length prefix: `[port<<6 | set 0x20 | mode<<3 | seq]
  [addr hi][addr lo][d0 d1 d2][~fcs lo][~fcs hi]`, fcs = CRC-16/X.25 over the
  first 6 bytes; reply same layout (verified: DrayOS probe = get 0x6C31 →
  0x1412F0, fcs 1f c6).  Rules learned the hard way: exactly 8 out / 8 in (an
  unpaired read desyncs the mailbox until a firmware reload); ~2 ms between
  exchanges (back-to-back frames hang the DSP after ~7; reload clears it).
* **"Binary driver" = host-side MIB address map**, never sent to the chip
  (DrayOS only buffers it).  LE words: [0] "META" 0x4D455441, [3] expected MIB
  version 0x010510, [4] version addr 0x6C00 (chip returns 0x010510 ✓),
  [6] add_start table addr 0x6C09, [7] 31 entries, [8] 0x40, [9] 0x28,
  [0x20..] OID table, offsets after it.  trans_mib_addr ported literally.
* `metanoia-ctl get|set OID [HEX]`, `connect`, `disconnect`, `cmd CODE`
  ($MT_PACKAGE = package for the binary driver).  Host commands: set 2.1.7 =
  code, then 2.1.8 = 1, firmware clears 2.1.8 when consumed.  Codes "3"
  connect, "4" disconnect, "0" reset/init/shutdown, 0x1a clear error buffer.
* Read back: 1.1.21.1 (profile) 0x33F, 1.1.2 (carrier) 0, 0.7.3.2 vendor,
  0.7.4.2 version, 0.7.5.2 serial.  Ran DrayOS's sequence (set profile 33f,
  carrier 0, vendor 2E2D44726179285000, version 313431344333, serial
  30303a31443a41413a41373a42383a343800, disconnect, connect): all accepted.
* Next: line-state OIDs (get_op_status etc.), a far-end device to train
  against, Planet CO image, and whether AR8316 port 5 carries the payload.
* **Planet CO image runs** (`metanoia-ctl co firmware_package.b`, 183,255 B):
  MIB header OK against Planet's binary driver; 0.7.4.2 = 010201 121109144714
  (vs DrayTek CPE 1412F0 032012151657), 1.1.21.1 = 0x33F.  CO mode on the
  2850's analogue front end still untested (needs a CPE on the line).

## VDSL2 TRAINED AND PASSING DATA (2026-12-20)

Far end: VDSL Ethernet extender set to **OT** (CO), short phone cable to the
2850's line port; extender's Ethernet on the same LAN as the 2850's LAN2.
* `metanoia-ctl cpe` (DrayTek image) + DrayOS MIB sequence + `connect`:
  2.1.5 went 0x000129 → 0x000229 → 0x000329 (~30 s); 0.2.2/0.2.3 went from
  0x7FFFFE to 0x00000A at ~35 s.  Extender LNK and 2850 VDSL LED flash then go
  steady = showtime.  (Interpretation of 2.1.5 bits / 0.2.x still to confirm.)
* **Data path = AR8316 port 5** (DrayOS "VDSL port flow control" writes
  reg 0x600 = 0x7D on / 0x4D off).  Needed, from DrayOS's VDSL switch setup
  (0x802C18C8): **POSTRIP (reg 0x8) = 0x01065B75** (U-Boot 0x01061B71; bits 2
  and 14 route MAC5 to the external MII instead of PHY4), **port 5 status
  0x600 = 0x7D** (forced 100M FD, flow control).  DrayOS also writes 0x608
  (port 5 VLAN) = x|0x10000.
* With those: switch learns the far LAN's MACs on port 5; eth0.10 (VLAN 10 =
  port 5 + CPU tagged, isolated to avoid a loop) receives traffic; `ping -I
  eth0.10 192.168.1.1` 4/4 replies (3 ms after warm-up).
* Loop warning: far side shares the LAN with LAN2, so port 5 must not be in
  VLAN 1 for bench tests.

## CO MODE TRAINS (2026-12-20) — `research/logs/train-co-01.log`

Extender flipped to **RT**; Vigor: `metanoia-ctl co firmware_package.b`
(Planet CO image), disconnect, connect, default MIBs (profile 0x33F).
* 2.1.5: 0x000228 → **0x000328 at ~20 s** (CPE mode showed 0x..29; low byte
  differs by mode).  Extender LNK and 2850 VDSL LED steady.
* 0.2.2/0.2.3 stay 0x7FFFFE in CO mode (CPE-side stats, presumably).
* Port 5 / eth0.10 receives the far LAN continuously (rx 913 → 1855 over 2.5 min).
* `ping -I eth0.10 192.168.1.1` (eth0.10 given its own MAC 02:1d:aa:a7:b8:4a):
  1/5 then **12/20 (40 % loss), 10–750 ms**.  CPE mode had 4/4 at ~3 ms (small
  sample).  Unknown whether this is line quality (CPE-designed AFE driving as
  CO), missing CO configuration (Planet's co.scr not available), or test
  artefacts.  Needs: status/SNR/error OIDs, a fair A/B with equal ping counts.
* Gotcha: eth0.10 inherits the router MAC; pinging from it teaches the
  upstream switch to reach the router via the extender — when the VDSL link
  drops, the router becomes unreachable on LAN2 until it sends on br-lan
  again.  Give eth0.10 its own MAC for tests.

## CO mode, isolated far end (2026-12-20) — clean

Shared-LAN tests were invalid: eth0.10 and br-lan on the same subnet confused
the upstream switch's MAC table and the gateway's ARP (e.g. .230 learned at
the eth0.10 MAC), producing loss and a 50–850 ms sawtooth.  Isolated set-up:
laptop on the extender (RT) at 192.168.77.2/24, Vigor eth0.10 = 192.168.77.1/24,
nothing else on the subnet.
* Vigor → laptop: **10/10, ~10 ms** steady (first 33 ms incl. ARP).
* Line (CO, Planet image): actual rate 0x018AA9 = **101,033 kbit/s both
  directions** (0.3.2.1/.3), attainable 188,719 / 120,137 (0.1.20/21), SNR
  margin **13.4 / 13.6 dB** (0.2.4.2/.3, 0.1 dB units), attenuation 0 (0.2.2),
  ATP 13.9 / 14.2 dBm (0.1.24/25), profile 7 (0.1.26), interleave delay 4 ms
  (0.3.4), INP 10 (0.3.5), depth 212 (0.3.10), FEC N 255 / R 16 (0.3.7/0.3.8),
  power state 0.1.14 = 4.
* AR8316 port 5 MIB: no FCS/align/runt errors.  (MIB block 0x20000 + port*0x100.)
* For bench tests with both ends on the same LAN: use sysctl arp_ignore=1 /
  arp_announce=2 and a separate MAC on eth0.10 — or better, isolate the far end.
* Laptop (Windows) → Vigor 192.168.77.1 across VDSL, CO mode: **9–10 ms, no
  loss**.  (First attempt got "Destination port unreachable" from fw4's
  default reject — eth0.10 is in no firewall zone; runtime nft accept added.)
  **Bidirectional traffic over VDSL2 with the 2850 as CO: confirmed.**

## Permanent bring-up works hands-off (2026-12-20) — `research/logs/boot-owrt-07.log`
Image `research/image/20261220g/`: switch patch sets POSTRIP 0x01065B75 + port 5 0x7D at
boot; uci-defaults create VLAN 10 / `vdsl` (eth0.10, 192.168.77.1/24, DHCP,
zone); `/etc/init.d/vdsl` (mode co) loads firmware, sets MIBs, connects;
vdsl-monitor logs idle → training → showtime.  From power-on with no manual
step: CO showtime ~22 s after connect, 101,033/101,033 kbit/s, margin
13.6–13.8 dB; laptop ping 10/10 ~10 ms.  Extender reboot → automatic retrain.

## CO firmware A/B (same bench, extender RT, short cable)
| | Planet v1.1b121005 (bundled) | Planet v2.0b131014 |
|---|---|---|
| sync | 101,033 / 101,033 | 101,030 / 101,030 |
| attainable | 188,892 / 120,410 | 171,167 / 104,250 |
| margin (dB) | 13.7 / 13.8 | 8.6 / 8.5 |
| ATP (dBm) | 13.9 / 14.2 | 12.3 / 12.8 |
| delay (ms) | 4 | 5 |
| DSP ver (0.7.4.2) | 010201 121109144714 | 1413C1 062012113034 |
v2's CO DSP is an *older* build (2012-06-20 vs 2012-11-09) despite the later
product release; keep v1.1 as default.  Both pass traffic.

## CPE mode via config + throughput (2026-12-20)
* `uci set vdsl.global.mode=cpe; /etc/init.d/vdsl restart` (no reboot), Planet
  v1.1 package's CPE image, extender OT: showtime ~40 s, **60,270 / 101,048
  kbit/s** (up/down; plan set by the OT), attainable 140,391 / 60,263, margin
  19.2–19.4 dB.  CPE margins are in 0.2.4.{6,7,8,11}; CO's in 0.2.4.{2,3}
  (each end reports the bands it receives) — monitor now reports min–max of
  valid bands.  `metanoia-ctl get` accepts several OIDs per call.
* iperf3 3.22 (router, from RAM: needs libatomic1 + libiperf3) ↔ Windows
  iperf3 3.22.2 (ar51an/iperf3-win-builds) on the laptop behind the extender:
  - laptop → Vigor (VDSL up): **53.4 Mbit/s** ≈ 89 % of 60.3 M sync (line-bound)
  - Vigor → laptop (VDSL down): **54.8 Mbit/s**, 22 retr, vs 101 M sync —
    router-terminated TCP, CPU-bound (333 MHz Danube).  Forwarded traffic will
    differ; switch-level bridging (port 5 + LAN port in one VLAN) bypasses the
    CPU and should approach line rate / the 100 M MII.

## Features via vdsl-setup (2026-12-20; superseded by the 2026-12-21 config split — see BUILD.md "Configuration on the box")
`/etc/config/vdsl` (role routed|bridge|pppoe, nat, pppoe auth local|radius,
mgmt vlan/telnet) → `/usr/sbin/vdsl-setup` → network/firewall/dhcp/pppoe
(idempotent; reloads only what changed).  VDSL zone: input REJECT + DHCP/DNS/
ICMP allowed.  Tested from the laptop behind the extender (Vigor = CO):
* **routed + DHCP + NAT**: lease 192.168.77.144; 8.8.8.8 13 ms; DNS via
  192.168.77.1; TCP 22 from VDSL side refused, 53 open.  (Bench: LAN gateway
  the LAN gateway + DNS added to this unit's config.)
* **PPPoE server (rp-pppoe 4.0, kernel mode) + local CHAP**: Windows rasdial
  test/test → 10.66.0.50, gateway 10.66.0.1, internet via NAT.
* **PPPoE + RADIUS** (tools/minirad.py on a test host): Access-Request with CHAP,
  NAS-IP 192.168.1.20 → Accept; accounting Start/Stop with octets; wrong
  password → Reject (Windows 691).  Gotcha: pppd's bundled radiusclient has
  no bindaddr; it resolves the hostname for NAS-IP → vdsl-setup keeps a tagged
  `/etc/hosts` line (`<src to radius server> <hostname> # vdsl-setup nas`).
* Pending at the time: hardware bridge test, management VLAN + telnet.  Both
  done since on a test rig (bridge throughput, management VLAN).
