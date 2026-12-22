# DrayTek Vigor 2850 / Metanoia VDSL — findings

Goal: run our own system (OpenWrt) on the Vigor 2850, with our own Linux
driver for its Metanoia VDSL chip, including **CO mode** (so the box can be the
exchange end of a VDSL2 link).  **Achieved on hardware (2026-12-20/21)**: see
[BOARD.md](BOARD.md) and [NEXTSTEPS.md](NEXTSTEPS.md).

The sections up to "Suggested order" are the 2026-12-15 firmware-only analysis
(no board yet), corrected inline where the hardware proved them wrong.  The
dated sections after it were done on the board.

The reverse-engineering workspace (DrayOS, Planet's reference firmware, the
decompiled drivers) is not part of this repository.
See also [VOICE.md](VOICE.md) (voice hardware, parked).

## Why the 2850

Its VDSL chip is a **Metanoia MT2301 (DMT) + MT3301 (AFE)**.  The same chip
pair is used in Planet's VC-230N / VC-231 Ethernet-over-VDSL2 extenders, which
ship a **CO/CPE switch** — so the silicon can be the CO end.  That is the whole
reason for looking at the 2850 rather than the Lantiq-based DrayTeks.

Other DrayTeks checked, for the record:

| Model | SoC | VDSL chip | CO? |
|---|---|---|---|
| **Vigor 2850** | Infineon Danube (MIPS 24Kc BE) | **Metanoia MT2301/MT3301** | silicon yes, see below |
| Vigor 2760 | Lantiq VRX200 (VR9) | Lantiq VRX200 (on-SoC) | CPE only |
| Vigor 130 | Lantiq VR9 (VRX2xx) | Lantiq (on-SoC) | CPE only |

The Lantiq ones are CPE-only and already close to OpenWrt (`lantiq/xrx200`),
but can't be the CO end.

## Can the Metanoia be CO?

Yes at the silicon level; the DSP firmware decides it.  Planet's
`firmware_package.b` holds **two separately-built DSP images**: id 1 = CO,
id 2 = CPE (from Metanoia's own `/mtd/vdsl_control.sh`: `util dpf 1 1` vs
`1 2`).  The 2850 carries a single image (CPE).  So CO needs the right DSP
image loaded, not just a config bit.  The images are per-build scrambled
(0 % word overlap even between Planet's own CO and CPE), so they can't be
diffed to find a "CO bit"; the route to CO is to load Planet's CO image (or a
Metanoia CO build) via our own driver.

## The Metanoia interface (from Planet's GPL `vdsl.ko`, decompiled)

Planet ships the driver as **GPL** (`vdsl.ko`, `board.ko`: `license=GPL`,
`author=Ian`).  DrayOS has the *same* driver compiled in.  The chip interface
is simple:

* **Host port ("falcon_port" / HPI):** one 8-bit register.  `write_hpi_8` is
  `*falcon_port = b`, `read_hpi_8` is `return *falcon_port`.  On Planet's
  RT3052 board it is `0xbb000000` (phys `0x1b000000`, an EBU chip select).
  On the 2850 it is set at runtime (a 4 KB `SZ_4K` window).
  *(Hardware: 0xb0f00000 = CS0 + 0xF00000, decoded by the CPLD; 16-bit
  accesses, see BOARD.md.)*
* **Ready / IRQ / reset:** GPIO bits (Planet: RDY on a `0x40100028` field,
  resp-rdy and IRQ on `0x4070xxxx`/`0x4000xxxx`/`0x7c000xxx`).  Reset funcs are
  stubs on Planet's board.  *(Hardware: the 2850 has no RDY/IRQ GPIOs; reset
  is bit 0x10 of a CPLD latch at 0xb0800000.)*
* **Framing:** 2-byte big-endian length, then payload byte-by-byte with tuned
  delays (`w_delay`, `r_delay`, …).  Payload is HDLC-ish: `0x7e` flag, `0x7d`
  escape, CRC-16/CCITT (poly 0x8408, init 0xFFFF).  *(In practice the DSP
  exchange is fixed 8-byte frames with no length prefix, CRC-16/X.25; firmware
  download is raw bytes.  See BOARD.md "Frame + MIB protocol".)*
* **Boot:** stream DSP image (dpf start=1 / data=2 / end=3), then the
  "binary driver" blob, then push MIB/profile parameters, then `connect_port`.
* **MIB set:** 10-byte frames `0x12 0x12 <oid-nibbles> … <24-bit value>`.
* **ioctls** (char dev, major from `vdsl_major`): `0x7600` download_firmware,
  `0x7601` load_firmware_bindrv, `0x7602` init_chip, `0x7603` init_modem,
  `0x7605` connect_port, `0x760a` get_system_info, `0x7610` MIB string ops, …

Porting effort: a few hundred lines.  A small kernel module for the EBU window
+ GPIOs, plus a userspace tool like Planet's `dslcli`.  Realistic, given we
have working GPL source for the hard part.

## Hardware (for the OpenWrt port)

| Part | Chip | OpenWrt |
|---|---|---|
| SoC | Infineon/Lantiq **Danube** (MIPS 24Kc, BE) | `lantiq/xway` target |
| RAM | ~64 MB (stack at 0x83f8xxxx) | — |
| Flash | CFI NOR at `0xb0000000`.  *Inferred 16 MB here; actually **8 MB** (MXIC 29LV640BB) — 0xb0f00000 is the Metanoia behind the CPLD, not flash* | NOR driver |
| Switch | Atheros **AR8316** | `ar8316` in OpenWrt |
| Wi-Fi (n models) | Ralink **RT28xx** on PCI (not fitted on this unit) | `rt2800pci` |
| ADSL | Danube on-SoC DSL (MEI / DSL CPE API) | Lantiq ADSL driver |
| USB | DWC OTG | yes |
| VDSL | **Metanoia MT2301/MT3301** (external, EBU) | **none — this is the work** |
| Voice (V models) | Danube VMMC + DuSLIC FXS + DAA FXO | see VOICE.md (parked) |

## Boot & firmware image format (`.all` / `.rst`)

* **No cryptographic signature.**  Integrity is a plain 32-bit checksum:
  the file's big-endian 32-bit words sum to a fixed constant (`.all` →
  0xfffffffe, `.rst` → 0xfffffffd, i.e. −2 / −3 unsigned).  The trailing word
  is a correction value.  To forge: build file, zero last word, sum rest, set
  last word so the total hits the constant.  Confirmed across all six files
  (2850/2760/130, .all and .rst).
  * **PROVEN (2026-12-15):** the rule predicts the real 2850 `.all` trailing
    word exactly (`4516a665`); editing a byte in the body and recomputing the
    last word restores the sum to `0xfffffffe`.  We can build a `.all` that
    passes this check.  What remains is the non-checksum gating below.
* **Header (0x100 bytes):** `[BE32 body-length][0x10<<24 | length][tag
  "rDkmfaaryTedecz" (scrambled DrayTek)][model ascii][version ascii]`.
* **Body:** plain MIPS stub (loads at 0x80000000) + our LZ4 container
  (`a55aa55a`, BE32 total, then 64 KB LZ4 blocks each prefixed by LE32 size).
  Decompressor: a DrayTek LZ4 decompressor (`draylz4.py`, not in this repository) (works on 3.8.x; the 2023
  Vigor 130 3.8.5.1 uses a different, not-yet-cracked container).
* **Then:** a PFS web-page filesystem (`PFS/1.0`).
* **Bootloader:** U-Boot-derived; DrayOS reads/writes its env (CRC32-checked),
  guards the bootloader flash area.  Upgrade/recovery path exists.

### Web-upload acceptance — resolved, see FLASHING.md

DrayOS gates the web upgrade on more than the checksum.  Strings show
`f/w upgrade is prohibited. [Loader=%x, check_num=%x]` and `Please check the
firmware version`, so there is likely a **model/loader match** and maybe a size
check.  A Ghidra pass over `doSysFwUp` / the "prohibited" path is running to
pin down exactly what a hand-built `.all` must satisfy.  Open question:
whether model/loader must match a known value (copyable from a stock image)
and whether the bootloader does any further check at boot (needs a real box).
*(Resolved 2026-12-21: product nibble + word-sum checks, filename must match
`V2850\w*.all`; a forged `.all` installs from the stock web UI and from
DrayBoot TFTP recovery.  Format and checks in [FLASHING.md](FLASHING.md).)*

## Open questions / needs a real box (all answered on the board, 2026-12-20/21)

1. Metanoia `falcon_port` physical address + its EBU chip-select setup, and the
   RDY/IRQ/reset GPIO lines on the 2850 (bootloader likely sets the CS; DrayOS
   only sets up the flash CS).
2. Exact web-upgrade acceptance checks (Ghidra, in progress).
3. Serial console: can the bootloader be interrupted, what does it accept over
   TFTP; dump the NOR flash for partition layout.

## Suggested order (as planned 2026-12-15; done)

1. Get a 2850: serial header, bootloader behaviour, NOR dump, read the Metanoia
   CS/GPIO wiring.
2. OpenWrt bring-up on `lantiq/xway` (DT, flash layout, RAM/TFTP boot or a
   forged `.all`).  Ethernet/switch, Wi-Fi, USB, ADSL from existing drivers.
3. Metanoia driver (port Planet's GPL `vdsl.ko` + `dslcli`), then CO mode via
   Planet's CO DSP image.

## CO firmware interop: v1.1 vs v2.0 (2026-12-21, on hardware)

Far end a **DrayTek Vigor 130** (BT firmware 3.8.5.1_BT; Lantiq VR9, VDSL
f/w 05-07-06-0D-01-07 with vectoring; profiles up to 17a).

* **Planet v1.1b121005 CO image** (what `metanoia-vdsl-firmware` packages):
  handshake OK, then training aborted after 10–20 s, over and over.  The
  Vigor 130 shows TRAINING with empty ATU-C info.  It made no difference to
  apply the package's 17a band-plan profiles at runtime: AnnexB_B8-11
  998ADE17-M2x-A, AnnexA D-32/EU-32 17a (via `metanoia-ctl set`, see below).
  The Planet extender in RT mode trains fine with v1.1.
* **Planet v2.0b131014 CO image**, default profile, nothing else changed:
  showtime in about 20 s, **95.7 / 161.7 Mbit/s** (us/ds), stable, LAC
  end to end OK.  The Vigor 130 picks 17a from the default (up to 30a) offer.
* So **the packaged firmware should move to v2.0** (Planet VC-230Nv2,
  `FW_VC-230Nv2_v2.0b131014.zip`, sha256 f35f0550…, see
  research/firmware-private/README.md).  Its MIB version is 010510 (v1.1: 010502), and
  metanoia-ctl handles both (the binary driver comes from the same package).
  *(Done 2026-12-21: v2 is the packaged default, v1 an optional package;
  `vdsl.global.firmware=v1|v2`, see BUILD.md.  The test override in
  /etc/metanoia was removed.)*

Band-plan profiles inside a package: header 0x0c = count, 0x0f = directory
offset (3-byte BE); each entry is 0x48 bytes (offset of the OID list, name
length, name); the list is (len, OID, len, hex value) pairs up to OID
`0.0.0.0`.  dslcli's `set_package_profile_by_name` applies them with
set_port_mib.  The differences between the 30a and 17a profiles: 0.9.35.1
(profile bit, 0x80 = 30a, 0x40 = 17a), 0.10.10.1 (band plan), 1.1.1.1 (annex),
and the PSD masks 0.9.4.1 / 0.10.7.1 / 0.10.8.1.  The user-profile fields map
to 0.9.16–21 (target/max/min SNR margin ds/us), 0.12.2/3/6/7 (min/max rate),
0.12.10–15 (delay/INP); the DSP defaults already equal Planet's "default"
profile.

## Rate limits (2026-12-21, on hardware)

MIBs 0.12.2.1 / 0.12.3.1 = min rate down / up, 0.12.6.1 / 0.12.7.1 = max rate
down / up, in kbit/s (24-bit hex; DSP defaults 128 and 200000).  G.997.1 order,
confirmed: max 80000 / 20000 → showtime 80004 down / 19975 up with the Vigor 130.
Exposed as `vdsl.global.{max,min}_rate_{down,up}` (init.d/vdsl; changing one
retrains).  At 80/20 the LAC ping RTT went from 9.5 to 18.5 ms (interleaving at
the lower rate, presumably; 0.12.10–13 max delay 8 ms / INP 4 unchanged).

## VDSL2 profile selection and carrier (2026-12-21)

From DrayOS 3.8.8.2's `wan vdsl profile` / `wan vdsl carrier` CLI handlers
(0x8053d614 / 0x8053dbe8, disassembled with tools/drayos/osdis.py) and tested
on hardware in CO mode against the Vigor 130:

* **0.9.35.1 = G.997.1 allowed-profiles bitmap**, bit 0..7 = 8a 8b 8c 8d 12a 12b
  17a 30a.  This is what the CO offers; the line trains the highest profile
  allowed by both ends.  Tested: 0x20 → 12b (35.2/51.5 Mbit/s, 0.1.26 = 5);
  0x40 → 17a (35.9/95.3, 0.1.26 = 6); 0x60 → 17a; 0x80 (DSP default) and 0xFF →
  30a (96.7/161.7, 0.1.26 = 7).  The DSP default 0x80 offers 30a only, so a
  17a-only modem may not train: init.d/vdsl now writes 0xFF by default.
* **0.1.26 = trained profile** (index in the same order, 8a = 0 … 30a = 7).
* **1.1.21.1 = Metanoia/DrayOS profile mask**: 8a..12b = bits 0-5, 17a = bit 8,
  30a = bit 9 (0x33F = all; DrayOS names mean "up to": 17a = 0x13F).  Tested in
  CO mode: 0x3F still trained 30a at 161.7 Mbit/s, i.e. no effect on the CO.
  Presumably what a CPE accepts (DrayOS runs as a CPE).
* **1.1.2 = G.994.1 carrier set**: 0 auto, 1 A43, 2 B43, 7 V43 (DrayOS enum).
* UCI: `list profiles` (default all) → both 0.9.35.1 and 1.1.21.1; `option
  carrier auto|a43|b43|v43`; old hex `profile` still overrides 1.1.21.1.
* Related, from Planet's package profiles (not exposed yet): 1.1.1.1 annex
  (1 = A/C, 2 = B), 0.10.10.1 band plan (2 = Annex A/C; B: 3-4 = 997, 5-6 =
  998, 7 = 998ADE), 0.10.9.1 US0 (0x001 EU-32, 0x100 EU-64), PSD masks 0.9.4.1 /
  0.10.7.1 / 0.10.8.1.  Planet applies these as a named set per band plan.

## Band plans, margins, status files (2026-12-21, on hardware)

* **Named band plans** (`vdsl.global.bandplan`, `metanoia-ctl bandplans` /
  `bandplan NAME [-n]`): the 35 sets in the v2 package each write the same 26
  MIBs (annex 1.1.1.1, band plan 0.10.10.1, US0 0.10.9.1, PSD masks, 2.1.1xx
  DSP tuning, 3.1.39.1, max rates 0.12.6/7 = 0x018AC8 = 101064 kbit/s, carrier
  1.1.2.1 = 0).  init.d applies the set first, then our own profiles / carrier /
  rate limits; offered profiles are capped at the set's own (0.9.35.1).
  - `AnnexA_R_POTS_D-32_EU-32_17a`: trains with the Vigor 130, 17a, 37.7/93.7.
  - `AnnexB_B8-11_998ADE17-M2x-A` (Openreach-style 998ADE17) as packaged: the
    Vigor 130 never starts the handshake (carrier auto or A43).  Cause: the set
    writes **1.1.1.1 = 2**.  1.1.1.1 behaves like the ADSL-style annex = what
    shares the pair (1 = POTS, 2 = ISDN); all 22 "AnnexB_*" sets write 2,
    Annex A/C sets write 1.  "Annex B" in G.993.2 is only the 997/998 band-plan
    family, which the UK runs over POTS.  With 1.1.1.1 = 1 on top of B8-11:
    trains, 17a, band plan 0x7 (998ADE), 35.9/95.3 Mbit/s; carrier auto is fine.
    UCI `vdsl.global.line` = pots (default when a band plan is set) | isdn | plan.
* **Per-band SNR margin (0.2.4.N)**: capping only upstream to 20 Mbit/s raised
  bands 2, 3, 4 and 10 (to ~31-32 dB) and left 6, 7, 8, 11 alone, so upstream =
  1-5 + 10, downstream = 6-9 + 11.  0 = band unused (seen on 9; the old status
  line's "margin 0-..." came from it).  vdsl-monitor now writes
  `margin <up>/<down> (0.1 dB)`, lowest band each way.
* With upstream capped to 20 Mbit/s, downstream rose to 189 Mbit/s (30a), above
  the 100 Mbit/s MII anyway.
* **lacd status**: /var/run/lacd.status (lns, tunnel state/since/ids, sessions,
  one line per session), rewritten every 5 s and on state changes.
* **PPPoE users**: `config user` sections in /etc/config/vdsl → tagged lines in
  /etc/ppp/chap-secrets; tested end to end in role pppoe (CHAP, 10.66.0.3).

## Bridge throughput (2026-12-21, on hardware)

Vigor: `role bridge`, `bridge_vid 30`, `bridge_ports 3` (VDSL port 5 + LAN3 in VLAN 30,
hardware bridge, CPU not in the path).  Line: Vigor 130 far end, 97.2/161.7 Mbit/s.
MikroTik RB2011 `/tool traffic-generator` (needs `/system device-mode update traffic-gen=yes`
plus a power-cycle to confirm): port A → Vigor 130 → VDSL → Vigor LAN3 → port B
("up") and back ("down").  20 s runs; loss over the whole run.
Baseline: port A–port B direct cable at 100 Mbit/s.

| Frames | Direction | Rate | Through the Vigors | Baseline (direct) |
|---|---|---|---|---|
| 1514 | down, port B at 1 Gbit/s | 20 / 50 / 90 Mbit/s | 0.2 / 1.35 / 1.9% loss | – |
| 1514 | down, port B at 100 Mbit/s | 50 / 90 / 98 | 0.02 / 0.03 / 0.05% | 0 / 0.001 / 0.05% |
| 512 | down, port B at 100 Mbit/s | 50 / 90 | 0.02 / 0.04% | 0 / 0.035% |
| 64 | down | 20 k / 50 k / 140 k pps | 0.5% / caps at ~38 k pps | 0 / 0 / ~116 k pps received |
| 1514 | up (port A always 1 Gbit/s) | 5 / 20 / 50 / 90 / 95 | 0 / 0.02 / 0.25 / 1.3 / 1.5%; max 93.5 Mbit/s | 0 / – / 0 / 0.001 / – |
| 512 | up | 50 / 90 | 1.4 / 2.7% | 0 / 0.012% |
| 64 | up | 20 k / 50 k / 140 k pps | 0.4% / caps at ~41 k pps | 0 / 0 / ~116 k pps received |

Findings:
* **Downstream ceiling is the 100 Mbit/s MII to the Metanoia (port 5 forced 100M),
  not the line's 161.7 Mbit/s.**  Paced at 100 Mbit/s, the Vigor matches the baseline.
* **Gigabit → 100 Mbit/s step-down drops bursts:** with the source at 1 Gbit/s on
  LAN3, the AR8316's small buffers overflow in front of port 5 (1–2% loss from
  50 Mbit/s up).  Real networks feeding the CO side at gigabit will see this.
  Options: LAN port at 100 Mbit/s, or 802.3x flow control on the LAN port (untested).
* **Upstream** loss rises with rate even at 20–90 Mbit/s; the gigabit → VDSL step
  happens in the Vigor 130 there (it won't link at a forced 100M).  Max
  93.5 Mbit/s on a 97.2 Mbit/s line.
* **Small packets cap at ~40 k pps both ways** (~20 Mbit/s at 64 B) in the DSL path
  (the traffic generator receives ~116 k pps on the direct cable), so in the Metanoia PTM path
  or the Vigor 130.  Which one needs a different CPE.
* Two retrains during the test (17:46, 18:23) both followed cable handling at the
  rig by 18–23 s (LAN3 plugged in 17:46:15; cables restored 18:23:06, line idle at
  18:23:24, before vdsl-setup ran at 18:23:29), not the role change.  Checked:
  `/etc/init.d/network restart` (re-inits the switch, as a role change does) at
  18:44 with nobody touching the rig: line stayed in showtime throughout.
* Caution: `metanoia-ctl` with no arguments loaded the CPE image (dropped a CO line).
  Fixed in image 20261221e: it now prints usage and does nothing.

## AR8316: egress tagging is per port, not per VLAN (2026-12-22, on hardware)

OpenWrt's `ar8216.c` keeps one `vlan_tagged` bit per port: a port that is
tagged in *any* switch VLAN sends **every** frame tagged (`AR8216_OUT_ADD_VLAN`),
otherwise every frame untagged (`OUT_STRIP_VLAN`).  So a port can't be untagged
in one VLAN and tagged in another; `swconfig` then shows it as `4t` even in the
VLAN it was configured untagged in.

Tested: LAN4 = untagged VLAN 1 + tagged VLAN 99.  VLAN 99 works; untagged
traffic on LAN4 doesn't (ARP for the Vigor's VLAN 1 address fails: frames go
in untagged on PVID 1, replies come back tagged VID 1).

Consequences: give a port either only untagged (one VLAN) or only tagged
memberships.  The same holds for the VDSL port 5.  The defaults (LAN1-4 + 5
untagged in VLAN 1, or 5 untagged in VLAN 10) and Quick setup are fine; a
management/uplink VLAN must go tagged on a port that carries nothing untagged
(or untagged on a port of its own).

## First boot: LAN rejected by the firewall (2026-12-22, on hardware)

After a fresh install (DrayOS web upgrade) the unit had its DHCP address but
refused all LAN traffic ("connection refused", no ping); it could still reach
the LAN itself.  The fw4 input chain only had the `ppp*` (vdsl zone) rule,
and `/var/run/fw4.state` was missing, so `fw4 reload` ("does not appear to be
loaded") and the iface hotplug reload both did nothing.  Cause: with a DHCP
`lan`, the firewall's boot-time start (S19, before netifd) can't resolve the
lan zone's device, so LAN input depends on the reload at lan ifup; on this
first boot that reload never ran (state already gone, cause not pinned down —
the same image's first boot via TFTP recovery was fine).  Later boots were
fine (instrumented with a hotplug logger).  Fix: 95-vigor2850-defaults adds
`device 'br-lan'` to the lan zone, so the rule is rendered from the first
start (verified: present at 55 s uptime, before any reload).  Workaround on
an affected unit: `/etc/init.d/firewall restart` (console).

## LuCI firmware download timed out (2026-12-22, on hardware)

Network → VDSL → Download VDSL firmware ran `vdsl-firmware-install` through rpcd's `file exec`, which kills the command after ~30 s. Download and extract take ~60 s, so the browser showed "XHR request timed out" and the installer was killed while extracting (no firmware, and its 4.4 MB download left in /tmp). The command line was never affected.

Fix: `vdsl-firmware-install --background …` starts the job in its own session with no inherited stdio and returns at once. The job writes `/tmp/vdsl-firmware.log` and `/tmp/vdsl-firmware.status` (`running PID`, `ok` or `failed MESSAGE`), which the LuCI page polls. Runs also remove temp dirs left by killed runs. Tested through `ubus call file exec`, as LuCI calls it: the call returns in 0.05 s, and the firmware is installed and the line in showtime ~63 s later.
