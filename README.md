
# Draytek_2850_DSLAM

An OpenWRT based firmware that turns a Draytek Vigor 2850 into a single line VDSL DSLAM.

## How?

I've previously experimented with "VDSL Ethernet Extenders" - a pair of boxes that can extend ethernet over a single twisted-pair for several hundred meters. One operates as the "Central Office" end  and the other operates as the "Customer Premises Equipment" end, and form a VDSL connection between them.

Despite being sold as a pair, a standard VDSL consumer modem will usually sync to an extender in "CO" mode, which:

  a) Confirms they're (mostly) standards compliant
  b) Means you could buy a pair and use them as "DSLAM" - but at ~£300 a pair, this isn't particularly appealing.

If you go digging, many of these devices look identical, and if you dig a bit deeper you'll find they use a Metanoia chipset. So if we can find cheaper hardware using the same chipset, we might be able to get it to function as a DSLAM.

Enter the [Draytek 2850](https://www.draytek.co.uk/products/legacy/vigor-2850), possibly the only consumer modem/router that features the Metanoia chipset we're looking for. Out of the box, it'll only function as the CPE side, but perhaps we can modify it...

## It works!
OpenWrt 24.10 runs on the 2850, with our own driver for the Metanoia chip, and it can load the CO firmware from a Planet VDSL extender. In CO mode a DrayTek Vigor 130 syncs at VDSL2 30a, around 96/162 Mbit/s on a short cable. CPE mode works too.

What it can do:

- **Bridge** the VDSL line to the LAN ports in hardware, which is the default setup
- **Route** the line, with DHCP and NAT
- **Terminate PPPoE**, with local users or RADIUS
- **Act as a LAC**, handing PPPoE sessions to a remote L2TP LNS
- **Set line options** such as band plans (including Openreach-style 998ADE17), profiles and rate limits
- **Be managed** over SSH or a LuCI web page

## Limitations

- It's a single line, and throughput is limited by a 100 Mbit/s link between the VDSL chip and the switch.
- Routed traffic goes through a 333 MHz CPU, so expect about 50 Mbit/s.
- The Metanoia DSP firmware is proprietary and isn't in this repository or in published images. Your own build downloads it from Planet's site; a published image downloads it on the router (Network → VDSL, or `vdsl-firmware-install`).
- It's only been tested on one board, which had no Wi-Fi or voice hardware.

## Installing

The build produces a DrayTek-format `.all` file. You can upload it through the stock DrayOS web interface or the DrayBoot TFTP recovery mode, and go back to stock the same way. [docs/INSTALL.md](docs/INSTALL.md) walks through it step by step, with screenshots; [docs/FLASHING.md](docs/FLASHING.md) has the technical details. Keep a backup of your flash first.

## More

- [docs/BUILD.md](docs/BUILD.md): how to build, and how to configure the box
- [docs/INSTALL.md](docs/INSTALL.md): step-by-step install guide
- [docs/FLASHING.md](docs/FLASHING.md): installing, and recovering the box (technical)
- [docs/BOARD.md](docs/BOARD.md): hardware notes and the bring-up log
- [docs/NEXTSTEPS.md](docs/NEXTSTEPS.md): current status and what's still open
- [CONTRIBUTING.md](CONTRIBUTING.md): how to send changes

## License

GPL-2.0, see [LICENSE](LICENSE). The VDSL driver is derived from the GPL Metanoia driver in Planet's VC-230N firmware. The Metanoia DSP firmware that the build downloads is proprietary and is not covered by this licence.
