
# Draytek_2850_DSLAM

An OpenWRT based firmware that turns a Draytek Vigor 2850 into a single line VDSL DSLAM.

## How?

I've previously experimented with VDSL Ethernet extenders: a pair of boxes that carry Ethernet over a single twisted pair for several hundred metres. One end acts as the "Central Office" (CO) and the other as the "Customer Premises Equipment" (CPE), and they form a VDSL link between them.

Although they're sold as a pair, an ordinary VDSL modem will usually sync to an extender in CO mode. That means:

- they're (mostly) standards compliant
- you could use the CO end as a DSLAM, but at ~£300 a pair, that isn't very appealing.

Many of these extenders, such as Planet's VC-230N, look like the same box under different brands, and inside they use a Metanoia chipset: the **MT2301** VDSL2 DSP and its **MT3301** analogue front end. If we can find cheaper hardware with the same chips, we might be able to turn it into a DSLAM.

Enter the [DrayTek Vigor 2850](https://www.draytek.co.uk/products/legacy/vigor-2850), possibly the only consumer router with that chipset. Out of the box it only works as the CPE end, but perhaps we can change that...

DrayTek's own firmware (DrayOS) is closed, so we replaced it with OpenWrt, which already supports the 2850's Infineon Danube processor. Planet publishes the extenders' GPL source, which includes a Linux driver for the Metanoia chips, and we ported it to OpenWrt. We worked out how the chips are wired up by probing the board, then loaded the CO firmware from Planet's extender instead of DrayTek's CPE-only one. The image is packaged in DrayTek's own firmware format, so it installs from the stock web interface.

## It works!
OpenWrt 24.10 runs on the 2850 and the line works in both CO and CPE mode. In CO mode a DrayTek Vigor 130 syncs at VDSL2 30a, around 96/162 Mbit/s on a short cable.

What it can do:

- **Bridge** the VDSL line to the LAN ports in hardware, which is the default setup
- **Route** the line, with DHCP and NAT
- **Terminate PPPoE**, with local users or RADIUS
- **Act as a LAC**, handing PPPoE sessions to a remote L2TP LNS
- **Set line options** such as band plans (including Openreach-style 998ADE17), profiles and rate limits
- **Be managed** over SSH or a LuCI web page

## Limitations

- It's a single line, and throughput is limited by a 100 Mbit/s link between the VDSL chip and the switch.
- Routed traffic goes through a 333 MHz CPU, so expect about 50 Mbit/s. For the best performance, bridge the VDSL line and the Ethernet ports and do routing etc. on another device. This is the default setup.
- The Metanoia DSP firmware is proprietary and isn't in this repository or in published images. Your own build downloads it from Planet's site; a published image downloads it on the router (Network → VDSL, or `vdsl-firmware-install`).
- It's only been tested on one board, which had no Wi-Fi or voice hardware.

## Installing

Download the DrayTek-format `V2850_openwrt_<version>.all` file from the [latest release](https://github.com/marrold/Draytek_2850_DSLAM/releases/latest), or [build it yourself](docs/BUILD.md). You can upload it through the stock DrayOS web interface or the DrayBoot TFTP recovery mode, and go back to stock the same way. [docs/INSTALL.md](docs/INSTALL.md) walks through it step by step, with screenshots; [docs/FLASHING.md](docs/FLASHING.md) has the technical details. The install doesn't touch the parts of the flash that are specific to your router (its MAC address, boot loader and DrayOS settings). Saving a copy of them from the OpenWrt web interface afterwards is recommended ([how](docs/INSTALL.md#9-save-a-backup-of-the-routers-own-data)). A full flash dump before installing is optional and needs a serial console ([details](docs/FLASHING.md#before-you-install-whats-unit-specific-and-how-to-back-it-up)).

## More

- [docs/BUILD.md](docs/BUILD.md): how to build, and how to configure the box
- [docs/INSTALL.md](docs/INSTALL.md): step-by-step install guide
- [docs/FLASHING.md](docs/FLASHING.md): installing, and recovering the box (technical)
- [docs/BOARD.md](docs/BOARD.md): hardware notes and the bring-up log
- [docs/NEXTSTEPS.md](docs/NEXTSTEPS.md): current status and what's still open
- [CONTRIBUTING.md](CONTRIBUTING.md): how to send changes

## License

GPL-2.0, see [LICENSE](LICENSE). The VDSL driver is derived from the GPL Metanoia driver in Planet's VC-230N firmware. The Metanoia DSP firmware that the build downloads is proprietary and is not covered by this licence.
