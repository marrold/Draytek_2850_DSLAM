# OpenWrt on the Vigor 2850 — scoping

> **Historical (2026-12-15, before the board arrived).**  Kept for the
> template comparison.  Corrected on hardware since — see [BOARD.md](BOARD.md):
> flash is **8 MB** (MXIC 29LV640BB), not 16 MB; the Metanoia HPI sits at CS0 +
> 0xF00000 behind a CPLD, with a CPLD reset latch and no RDY/IRQ GPIOs; the
> data plane is AR8316 port 5; this unit has no PCI Wi-Fi or voice hardware;
> the ARV7510PW22 PCI node panics here (PCI disabled).  Current flash layout:
> [FLASHING.md](FLASHING.md); status: [NEXTSTEPS.md](NEXTSTEPS.md).

Status 2026-12-15.  From firmware analysis only; no board yet.  Conclusion:
**an existing OpenWrt Danube board is a near-exact device-tree template.**  The
only part with no existing support is the Metanoia VDSL chip (see FINDINGS.md).

## Template: Arcadyan ARV7510PW22

OpenWrt target `lantiq`, subtarget `xway`, SoC `lantiq,danube`.
DTS kept locally in `research/openwrt-ref/` (`danube_arcadyan_arv7510pw22.dts`,
`danube.dtsi`), fetched from openwrt/openwrt `target/linux/lantiq/dts/`.

It matches the 2850 part-for-part on everything except the VDSL modem:

| 2850 part | ARV7510PW22 DTS | Match |
|---|---|---|
| Danube SoC, MIPS 24Kc BE | `compatible "...,xway","...,danube"`, `danube.dtsi` | exact |
| ~64 MB RAM | `memory@0 reg = <0 0x4000000>` (64 MB) | exact |
| Intel CFI NOR **16 MB** at 0xb0000000 (inferred: DrayOS reaches 0xb0f00000, `.all` ~7 MB; confirm with dump) | `&localbus flash@0 compatible "lantiq,nor" bank-width 2 reg <0 0 0x1000000>` (16 MB) | exact |
| flash parts (uboot / env / fw / boardcfg) | partitions: uboot 0x40000, u-boot-env 0x20000, firmware, board_config 0x20000 | adjust offsets to our NOR dump |
| Atheros **AR8316** switch | `&gsw phy-mode="mii"` + swconfig **ar8216** driver probes it on MDIO (AR8216/8236/8316 = one driver) | driver covers it; confirm wiring |
| Ralink **RT28xx** PCI Wi-Fi (n models) | `&pci0 wifi@e,0 compatible "pci1814,3592"` (Ralink), eeprom from board_config via nvmem; `rt2800pci` | same driver, set the right `pci1814,xxxx` id + eeprom offset |
| USB (DWC) | `&usb`, `&usb_phy`, `usb_vbus` regulator on a GPIO | exact |
| Voice (V models): Danube VMMC | `&vmmc` node (`lantiq,vmmc-xway`) | SoC voice side present; DuSLIC/DAA still need drivers (parked) |
| ADSL | Danube on-SoC DSL via danube.dtsi + Lantiq driver | exact |
| **Metanoia VDSL** | — none — | **the work: add a localbus child + driver** |

(The sibling `arv7518pw` is the same board family but with Atheros ath9k Wi-Fi;
use 7510pw22 as the base because its Ralink Wi-Fi matches ours.)

## Where the Metanoia goes in the DT

`danube.dtsi` localbus (the EBU) already exposes two chip-select regions:

```
localbus@0 {
    ranges = <0 0 0x0000000 0x3ffffff>,   /* addrsel0 — NOR flash lives here */
             <1 0 0x4000000 0x4000010>;    /* addrsel1 — second CS */
};
```

The Metanoia HPI (single 8-bit register — the `falcon_port`) sits on a localbus
chip-select.  In the DT it becomes a `localbus` child with a `reg = <cs off
size>` for its 4 KB window, plus the RDY / IRQ / reset GPIOs, consumed by our
driver (port of Planet's GPL `vdsl.ko`).  On Planet's RT3052 the window was
phys `0x1b000000`; the 2850's CS base + the three GPIO lines are the remaining
unknowns — being resolved from DrayOS (Ghidra `drayos_refs.c`) and, failing
that, from a board's EBU ADDRSEL registers.

## Scope summary

* **Comes for free from the template / existing drivers:** Danube bring-up,
  RAM, NOR + partitions, AR8316 switch (swconfig ar8216), RT28xx Wi-Fi
  (rt2800pci), USB, ADSL, serial console, sysupgrade framing.
* **Board-specific edits to the template:** flash partition offsets (from a NOR
  dump), GPIO map (LEDs, buttons, PCI reset, USB vbus, switch reset), Wi-Fi
  PCI id + EEPROM location, model/compatible strings.
* **New work (not in OpenWrt):** the Metanoia VDSL driver + its DT node; later
  the DuSLIC/DAA voice drivers (parked).
* **Install:** either a serial + TFTP u-boot path, or a forged DrayTek `.all`
  (checksum already cracked — see FINDINGS.md); needs the board to confirm the
  bootloader side.

## Flash adequacy

16 MB NOR is fine for a current lantiq/xway build: a modern OpenWrt squashfs +
LuCI image is ~7–9 MB (kernel ~3 MB + squashfs rootfs), and the template's
firmware partition is ~15.5 MB, leaving ~12 MB for rootfs + JFFS2 overlay —
enough for our VDSL/voice packages.  NOR (squashfs + jffs2 overlay), no NAND/UBI.
**8 MB would be the problem size, not 16 MB** — confirm the part is really 16 MB
from the NOR dump before relying on this.

## CO-side termination (the point of CO mode)

With the Metanoia in CO mode the box is the exchange end of the VDSL2 link, so
it can terminate subscriber sessions itself — a self-contained mini
DSLAM + BRAS on the bench: CPE → VDSL2 → our box (CO) → PPPoE server → routed.

OpenWrt has a PPPoE **server** (its stock pppd is client-only):

* **`rp-pppoe-server`** (Roaring Penguin) — supported, UCI config
  (`/etc/config/pppoe-server`, `ac_name`, bound to a logical interface) + LuCI.
  Guide by ahorner (Alex): <https://openwrt.org/user/ahorner/pppoe_server_guide>.
* **accel-ppp** — heavier access-concentrator (PPPoE/L2TP/PPTP/IPoE + RADIUS,
  kernel-accelerated); verify it's in the feed before relying on it.

So the full bench chain is self-contained once CO mode works.

## Needs a board

NOR dump (partition layout), the Metanoia CS base + RDY/IRQ/reset GPIOs, the
exact Wi-Fi PCI id + EEPROM offset, and the full GPIO assignment.
