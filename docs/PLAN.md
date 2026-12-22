# Vigor 2850 OpenWrt — feature plan (2026-12-20)

What the box should do, and how each piece maps to OpenWrt 24.10 on this board
(Danube 333 MHz MIPS 24Kc, 64 MB RAM, 7.56 MB usable flash, AR8316 switch,
Metanoia VDSL2).  The VDSL **data plane** is AR8316 switch port 5 (found
2026-12-20, see BOARD.md); everything below hangs off it.  Status column
updated 2026-12-21; current open items in NEXTSTEPS.md.

## Requirements → implementation

| # | Want | How | Packages | Status |
|---|---|---|---|---|
| 1 | Management IP, optional VLAN (telnet dropped 2026-12-22: SSH + LuCI only) | `mgmt` interface on `br-lan` or `br-lan.<vid>`; busybox `telnetd` bound to that address only.  Telnet is cleartext: keep it on the mgmt VLAN; dropbear SSH stays too. | busybox TELNETD (on by default in 24.10 config) | done (mgmt VLAN 99 on the test rig, telnet service) |
| 2 | VDSL bridged to Ethernet, optional VLAN tag | Linux bridge `dsl0` ↔ LAN ports; optional tag via `dsl0.<vid>` or bridge VLAN filtering.  If the Metanoia's MII lands on an AR8316 port, the bridge can be done **in the switch at line rate**, no CPU. | kernel bridge/8021q (built in), swconfig | done: in-switch (port 5 in a switch VLAN; default VLAN 1 with the LAN) |
| 3 | PPPoE server + RADIUS | `rp-pppoe-server` on interface `vdsl` (eth0.10); pppd `radius.so` for auth/accounting. | rp-pppoe-server, ppp-mod-radius, pppoe-server-aaa | done (local + RADIUS, /etc/config/pppoe) |
| 4 | DHCP server | dnsmasq on the VDSL-side interface | dnsmasq (base) | done (dhcp.vdsl) |
| 5 | NAT a VDSL client | firewall4 zone `vdsl` → `wan`/mgmt with masquerade | firewall4/nftables (base) | done; CPU-bound (see below) |
| 6 | WireGuard client | `proto wireguard` interface, route/NAT VDSL clients out of it | kmod-wireguard, wireguard-tools | packages in the image; not set up/tested |
| 7 | Hand PPP to a further LNS (LAC) | Three options, increasing effort: **(a)** L2 passthrough — just bridge/VLAN the PPPoE frames up to a remote BNG/LAC (falls out of #2).  **(b)** LAC on the box — kernel supports PPPoE↔L2TP channel bridging (`PPPIOCBRIDGECHAN`, Linux ≥ 5.13, we run 6.6); needs a userspace LAC: Katalix go-l2tp `kpppoed`+`kl2tpd` (Go, several MB — run from USB/RAM, not flash) or a small custom C helper.  **(c)** RADIUS-steered per-user tunnelling (Tunnel-* attributes) on top of (b). | kmod-l2tp, kmod-pppol2tp, (xl2tpd for plain LAC/LNS client use) | (a) falls out of #2; (b) done: our own C `lacd` (LAC.md); (c) planned |
| 8 | FXS/FXO via SIP (future) | Danube VMMC + TAPI (`ltq-vmmc`, `ltq-tapi` still in 24.10) + a small SIP UA (baresip, in feeds).  Missing: DuSLIC and DAA drivers.  This unit has no voice hardware (ISDN detect failed; no FXS seen) — parked, see VOICE.md. | ltq-vmmc, ltq-tapi, baresip | parked |

## Flash budget (as planned; measured below)

* Dec-15 image 6.66 MB.  Remove: Wi-Fi stack (no card), ADSL stack (not
  requested), (PPPoE client stays: the server reuses kmod-pppoe + the pppd plugin).  Add: rp-pppoe-server, ppp-mod-radius,
  kmod-l2tp/pppol2tp, xl2tpd, WireGuard (~0.3 MB total, estimate).
* Metanoia `firmware_package.b` is 430 KB and incompressible: ship the CO
  image only, or fetch at boot.
* Expected ~5.5–6 MB image, 1.5–2 MB overlay.  Measured (image 20261220e):
  6.03 MB sysupgrade, ~1.8 MB overlay.  The firmware slot is now
  0x60000–0x7DFFFF (7680 KiB) since the v2 layout.
* Anything big (go-l2tp, FreeRADIUS, Asterisk) goes on USB (extroot) or RAM.

## Performance expectations (estimates; measurements in BOARD.md / FINDINGS.md)

No hardware NAT/PPA offload in OpenWrt for Danube, so everything routed is CPU:
* L2 bridge through the CPU: likely tens of Mbit/s; in-switch bridge: line rate.
* NAT / PPPoE termination: roughly 30–60 Mbit/s.
* WireGuard: roughly 10–20 Mbit/s.
A VDSL2 17a line can carry ~100 Mbit/s, so routed modes will be CPU-limited.
Measured: router-terminated TCP ~54 Mbit/s each way (iperf3); in-switch bridge
up to ~98 Mbit/s, capped by the 100 Mbit/s MII to the Metanoia, ~40 k pps
small-packet limit (FINDINGS.md, "Bridge throughput").  WireGuard not measured.

## Install / upgrade path (requested 2026-12-20)

* **v1 (2026-12-20, superseded):** `kernel_addr=0xb0050000` + plain
  OpenWrt sysupgrade image at 0x50000.
* **v2 (installed 2026-12-21 via DrayBoot TFTP recovery):** DrayTek header + OpenWrt
  lzma-loader in a 64 KB `loader` partition at 0x50000, `firmware` at
  0x60000; image `…-squashfs-draytek.all` for stock DrayOS web/FTP upgrade and
  DrayBoot TFTP recovery, normal `sysupgrade.bin` afterwards (compat 2.0).
  Works with or without `kernel_addr`.  Format, checks and procedures in
  FLASHING.md.  Tested 2026-12-21: DrayBoot TFTP recovery and the stock DrayOS 3.8.8.2 web
  upload (file renamed `V2850_openwrt.all`); back to stock with
  `drayos-3882-full.all`.
* Back to stock: DrayBoot TFTP recovery with a stock `.all`.

## Out-of-the-box behaviour (decided 2026-12-20)
* One bridge: LAN1–4 + VDSL (switch port 5) + CPU in switch VLAN 1,
  switched in hardware.  VDSL in **CO** mode.
* Management = **DHCP client on br-lan** (no static IP); no DHCP server, no
  IPv6 RA/DHCPv6 (never a rogue server on the upstream LAN); no wan/wan6 —
  the upstream is just another LAN port.  Hostname `vigor2850`.
* SSH and web (luci-light) on the LAN.  No telnet (removed 2026-12-22): as in
  stock OpenWrt, root has no password until one is set, and LuCI warns.
* Recovery: OpenWrt failsafe (192.168.1.1) via reset button, serial console.
* Loop caveat: AR8316 hardware bridging has no STP — don't connect the far
  end's Ethernet and this unit's LAN to the same network.
* Other set-ups are native OpenWrt config (since the 2026-12-21 config split;
  `/etc/config/vdsl` is the line only): port 5 in its own (optionally tagged)
  VLAN for a separate bridge, or in VLAN 10 (interface `vdsl`) for routed +
  DHCP/NAT, the PPPoE server (/etc/config/pppoe) or the LAC (/etc/config/lacd).

## TODO (agreed 2026-12-20, not implemented yet): CO/CPE selection without a console

### Reset button (replace /etc/rc.button/reset)
| Hold | Action | Feedback |
|---|---|---|
| < 1 s | nothing | — |
| 2–5 s | toggle CO ↔ CPE: flip vdsl.global.mode, commit, restart vdsl (retrain only, no reboot); log it | mode LED blinks from 2 s |
| 5–30 s | nothing (release cancels) | blinking stops at 5 s |
| ≥ 30 s | factory reset (firstboot + reboot) | fast blink on spare LEDs at 30 s |
| during boot | failsafe (unchanged) | — |
* Show the mode on a spare LED (e.g. VPN on = CPE, off = CO); VDSL LED is
  chip-driven.  Background blinker started on press, killed on release;
  action decided on release from total hold time.
* Optional config switch to disable the button toggle.  WPS button is not
  reachable through the case on this model.

### mode 'auto' (must work auto ↔ auto, not just auto ↔ fixed)
1. Randomised dwell per mode (e.g. 45–120 s) to break symmetry (as Ethernet
   back-off / 1000BASE-T master-slave seed).
2. Stick on progress: if 2.1.5 leaves idle (handshake/training) cancel the
   switch timer and let training finish.
3. Remember the last mode that synced; retry it first after boot / line drop.
4. Optional bias: start in CPE, and/or seed first choice + dwell from the MAC
   (never let MAC alone decide the role).
* Bench-test first: what 2.1.5 shows CO–CO / CPE–CPE vs complementary; firmware
  reload cost (~3 s) per switch.  auto↔auto needs a second Vigor/Metanoia unit;
  the extender only allows auto↔fixed testing.
* Explicit co/cpe stays the recommended setting for known deployments.

## Installed 2026-12-21 evening: research/image/20261221e (sysupgrade, settings kept)

v2 firmware default (from the image; /etc/metanoia override removed), luci-app-vdsl
(Network → VDSL: status + settings), band plans / line / profiles / carrier / rate
limits in UCI, PPPoE users in UCI, lacd status file, metanoia-ctl usage fix, no
stray wan/wan6/dsl, ADSL LED on STP bit 9.  Tested on it: line trains (B8-11,
17a, 35.9/95.3), LAC up; **v1/v2 swap**: `opkg install metanoia-vdsl-firmware-v1`
+ `vdsl.global.firmware=v1` loads the v1 package (trains in a loop with the
Vigor 130, as known), back to v2 → showtime again.
Gotcha: a box whose config was restored from before the 0x60000 layout has no
`system.@system[0].compat_version`, so sysupgrade assumes 1.0 and refuses the
2.0 image; set it to 2.0 (only if /proc/mtd shows "loader" + firmware at 0x60000).
