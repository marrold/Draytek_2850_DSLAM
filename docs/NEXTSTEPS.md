# Vigor 2850 — status and next steps (2026-12-21)

## Where it is

OpenWrt 24.10 (kernel 6.6.163) is installed on the unit (flash layout v2,
compat_version 2.0) and runs the Metanoia VDSL2 chip in **CO and CPE** mode
with our own driver.  All of the "needs a board" items from the 2026-12-15
plan are resolved; details in [BOARD.md](BOARD.md):

* Metanoia HPI at CS0 + 0xF00000 (0xb0f00000), behind the XC9572XL CPLD;
  reset via a CPLD latch at 0xb0800000; no RDY/IRQ GPIOs.
* Data plane = AR8316 **port 5** (POSTRIP 0x01065B75, port 5 forced 100M FD).
* Flash is **8 MB**, not 16 MB; layout in [FLASHING.md](FLASHING.md).
* LEDs (STP bits), buttons (reset GPIO 3, WPS GPIO 21), front-panel port map.
* No Wi-Fi card and no voice/ISDN hardware on this unit.
* DSP frame + MIB protocol ported; firmware download, connect, line stats.
* Install: forged DrayTek `.all` through the stock DrayOS web upload or
  DrayBoot TFTP recovery; normal sysupgrade afterwards.

Working features (tested on a test rig: a MikroTik as subscriber and LNS, a
DrayTek Vigor 130 and a Planet extender as the far end): bridge
(hardware, port 5 in a switch VLAN), routed + DHCP + NAT, PPPoE server (local
or RADIUS auth), LAC to an L2TP LNS ([LAC.md](LAC.md)), band plans / profiles
/ rate limits, LuCI pages (luci-app-vdsl, -pppoe-server, -lacd).  Default CO
firmware is Planet v2.0b131014 (trains with a Vigor 130; v1.1 does not).

## Open

1. **CO/CPE selection without a console** — reset-button toggle and mode
   `auto` (agreed design in [PLAN.md](PLAN.md), not implemented).
2. **VDSL LED** — not on the STP; probably CPLD- or Metanoia-driven.
3. **LAC** — steering by domain and by RADIUS is done (LAC.md).  Open:
   failover to the next endpoint / priority group in a RADIUS reply,
   hostnames as endpoints, RADIUS accounting from the LAC, a second RADIUS
   server; whether RouterOS uses the proxy authentication.
4. **Bridge throughput** (FINDINGS.md, "Bridge throughput") — downstream is capped by
   the 100 Mbit/s MII; gigabit → 100M step-down drops bursts (try 802.3x
   flow control on the LAN port); small packets cap at ~40 k pps, in the
   Metanoia PTM path or the Vigor 130 — needs a different CPE to tell.
5. **Voice** — parked (no hardware on this unit), see [VOICE.md](VOICE.md).
6. **Build infrastructure** — feed repo + SDK builds, upstream the device
   (plan in [BUILD.md](BUILD.md)).
7. **Install walkthrough with screenshots** (for the README / a new
   `docs/INSTALL.md`, written for someone who has never opened the box).
   Simulate a first install as a new user would do it, from a unit back on
   stock firmware:
   * Put the unit back on stock DrayOS first (DrayBoot TFTP recovery with
     `drayos-3882-full.all`, FLASHING.md "Recovery"), and check it boots and
     its web interface works.
   * **Path A — stock web interface:** log in to DrayOS, System Maintenance
     → Firmware Upgrade, upload the published `.all` (renamed to match
     `V2850\w*.all`), restart.  **Done 2026-12-22:** [INSTALL.md](INSTALL.md)
     with screenshots (login, status, menu, upgrade, progress, the
     "Congratulation!" page).
   * **Path B — DrayBoot TFTP recovery:** how to get the `DrayBoot #`
     prompt / TFTP mode (key at the countdown, or the reset-button method if
     there is one — check), the PC's address, the `tftp` command for Windows,
     macOS and Linux, and what the console / LEDs show while it writes.
   * **After the install:** find the box (it takes a DHCP address on the LAN;
     how to find it), first LuCI login and the "No password set!" banner,
     set a password, **Network → VDSL → Download VDSL firmware** (published
     images), then Quick setup.  Screenshot each step.
   * **Going back to stock**, both ways, with screenshots.
   * Note every place a new user could get stuck (file name rule, IP
     addresses, which LAN port, how long each step takes, what "done" looks
     like) and fix the docs or the image where it's the image's fault.
   Screenshots need a browser on the bench PC (or a browser the session can
   drive); store them in `docs/img/install/`.
