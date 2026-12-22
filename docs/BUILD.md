# Vigor 2850 OpenWrt build — what's here and how to build

Status 2026-12-21.  OpenWrt 24.10, lantiq/xway, kernel 6.6.163, profile
`draytek_vigor2850`.  Built on a Linux build host and **running on the unit** (see
[FLASHING.md](FLASHING.md) for install, [NEXTSTEPS.md](NEXTSTEPS.md) for status).

## Layout (`vigor2850/openwrt/`)

```
package/kernel/metanoia-vdsl/        kernel driver (kmod-metanoia-vdsl): HPI via CPLD,
                                     reset latch, fw download, DSP frames, ioctls
package/utils/metanoia-ctl/          userspace tool: load CO/CPE image, get/set MIBs,
                                     connect/disconnect, band plans
package/firmware/metanoia-vdsl-firmware/  downloads Planet zip, extract-fw.py -> blob (v2; -v1 optional)
package/metanoia-vdsl-config/        /etc/config/vdsl (line only), init.d vdsl,
                                     uci-defaults 95-vigor2850-defaults, 97-vdsl-split-migrate
package/network/pppoe-server-aaa/    pppoe-server wrapper: /etc/config/pppoe, local/RADIUS auth
package/network/lacd/                PPPoE -> L2TP LAC (src/, test/lacrobust.sh), /etc/config/lacd
package/luci-app-vdsl/               LuCI: Network -> VDSL (status + settings)
package/luci-app-pppoe-server/       LuCI for the PPPoE server
package/luci-app-lacd/               LuCI for lacd
target/linux/lantiq/dts/danube_draytek_vigor2850.dts   device tree (loader@50000, firmware@60000)
target/linux/lantiq/image/danube.mk.vigor2850-snippet  Device/ definition (+ loader, draytek.all)
target/linux/lantiq/patches-6.6/     950 Danube part id 0x110, 951 AR8316 MII/POSTRIP
target/linux/lantiq/xway/base-files/ 02_network, 05_compat-version, preinit header fix-up
scripts/mkdraytek.py                 builds the DrayTek .all installer
build.config                         seed .config
```

## How to build (`/work/openwrt`)

`openwrt/build.sh` does all of this on a fresh Debian/Ubuntu host.  By hand:

1. Copy our `package/*` directories into the tree's `package/` (same paths).
2. Copy the DTS to `target/linux/lantiq/dts/`, the patches to
   `target/linux/lantiq/patches-6.6/`, and `xway/base-files/` into the tree.
3. Append the Device snippet to `target/linux/lantiq/image/danube.mk`.
4. `cp build.config openwrt/.config && cd openwrt && make defconfig && make -j$(nproc)`.

Outputs: `…-squashfs-sysupgrade.bin`, `…-squashfs-draytek.all` (installer),
`…-initramfs-kernel.bin` (RAM boot), plus .ipks.  Copies kept in `image/<date>/`.

## Configuration on the box

`/etc/config/vdsl` is the **line only**: `enabled`, `mode co|cpe`,
`firmware v2|v1` (or `package`), `bandplan`, `line`, `profiles`, `carrier`,
`{max,min}_rate_{down,up}`.  Everything else is native OpenWrt config:

* VDSL side = switch port 5.  Default: port 5 in VLAN 1 = hardware-bridged with
  LAN1–4; move it to VLAN 10 (interface `vdsl` = eth0.10, firewall zone `vdsl`,
  dhcp.vdsl) for routed / PPPoE server / LAC use.
* PPPoE server: `/etc/config/pppoe` (pppoe-server-aaa; local users or RADIUS).
* LAC: `/etc/config/lacd` ([LAC.md](LAC.md)).
* Management: DHCP client on br-lan; SSH and LuCI (no telnet).

(The earlier `role bridge|routed|pppoe|lac` options and `vdsl-setup` were
removed on 2026-12-21; 97-vdsl-split-migrate converts old configs.)

## History: first build (2026-12-15, before the board)

The first cut proved the driver/tool/config *compile* against the lantiq
kernel (6.6.159): `kmod-metanoia-vdsl`, `metanoia-ctl`, `metanoia-vdsl-config`
.ipks and an image, after fixing the kmod Makefile (missing `kernel.mk`), the
build-as-root guard (`FORCE_UNSAFE_CONFIGURE=1`) and the DTS (`&gpios`, not
`&stp0`).  Its hardware placeholders (16 MB flash, HPI address, GPIOs, LED
bits, `dsl0` data plane, Wi-Fi) were all replaced once the board arrived; see
[BOARD.md](BOARD.md).  A full Ghidra decompile of DrayOS
(not in this repository) was made then; on-board work since uses
`tools/drayos/osdis.py`.

## Build infrastructure (decided 2026-12-20)

**Now:** a Debian/Ubuntu build host with the OpenWrt 24.10 tree at
`/work/openwrt` and our sources at `/work/vigor/openwrt` (`openwrt/build.sh`
sets this up from scratch).

**Long term — quick builds:**
1. Move our packages (metanoia-vdsl, metanoia-ctl, metanoia-vdsl-config) into
   a git repo laid out as an OpenWrt **feed**.
2. **Package builds:** the official SDK container
   (`openwrt/sdk:lantiq-xway-<release>`) builds the feed in minutes — locally
   or in CI.  kmods must match the kernel of the image they load on.
3. **Device image:** a full-tree build is needed while the board isn't
   upstream.  Bake a container image with the tree *after* toolchain+kernel
   build (push to GHCR), so CI/new VMs only do incremental builds; or keep a
   snapshot of the build host.  Optionally use the SDK's toolchain as an external
   toolchain to skip gcc entirely.
4. **End state:** upstream the DTS + Device definition to OpenWrt.  Then the
   official **Image Builder** assembles images in seconds from prebuilt
   packages, and only our feed needs compiling.

## GitHub Actions (`.github/workflows/build.yml`, 2026-12-22)

* **Push a tag `v*`** (e.g. `git tag v1.0.0 && git push origin v1.0.0`): builds
  the public image and, once the tests pass, makes a **draft GitHub
  Release** with `V2850_openwrt_<tag>.all` (dots → `_`: DrayOS's upgrade page
  only takes `V2850\w*.all`), `vigor2850-openwrt-<tag>-sysupgrade.bin`, the
  manifest and `sha256sums.txt`; release notes say how to get the DSP
  firmware.  Check the draft (notes, files; try the image on a router), then
  publish it on GitHub (Releases → Edit → Publish release).
* **Pull requests** (and manual runs): the same build, uploaded as a workflow
  **artifact** (`vigor2850-openwrt-pr<N>-<sha>`, kept 14 days), never a
  release.  A newer push to the PR cancels the older run.
* **Tests** (`.github/workflows/test.yml`, 2026-12-22): `tests/run.sh` on every
  push and pull request, in under a minute, without a router or an OpenWrt
  tree: the `.all` packer, the first-boot loader header hook, the firmware
  installer (on a made-up Planet-style zip) and static checks.  A tag's
  draft release waits for it.
* Always `PUBLIC=1`; a check step fails the job if any `firmware_package*.b`
  or `metanoia-vdsl-firmware*` ipk appears in the image or `bin/`, or if the
  installer is missing.
* Clones OpenWrt `openwrt-24.10` from GitHub (`OPENWRT_REF` / `OPENWRT_REPO`),
  caches `dl/`; a full build (toolchain included) takes ~1.5–2 h on a GitHub
  runner.  `build.sh` takes `WORK`, `V`, `OPENWRT_*`, `SKIP_DEPS` and uses
  `sudo` for apt when not root.
* The OpenWrt branch moves: two tags built a month apart get different
  OpenWrt commits (`DISTRIB_REVISION` shows it).  Pin `OPENWRT_REF` to a
  release tag (e.g. `v24.10.x`) for reproducible releases.

## Two kinds of image: own build vs published (2026-12-22)

The Metanoia DSP firmware is Planet's / Metanoia's proprietary blob.  The
source tree never contains it: only URLs and hashes
(`package/firmware/metanoia-vdsl-firmware/firmware.mk`).
* **Own build** (`build.sh`): the build downloads Planet's zip and extracts the
  firmware into `metanoia-vdsl-firmware`, which is **in the image**.  Fine for
  your own use; don't publish that image or that ipk.
* **Published build** (`PUBLIC=1 build.sh`): the firmware packages are not
  built at all (no download, no ipk in `bin/`); the image gets
  **`metanoia-vdsl-firmware-installer`** instead.  On first boot the VDSL
  service reports "no DSP firmware"; **Network → VDSL** shows a *Download VDSL
  firmware* button, or run `vdsl-firmware-install` (`v2` default, `v1`, `all`;
  `--restart`).  It tries each known source in turn (below), checks the
  zip's sha256, streams it through busybox `unzip | unlzma | unlzma | cpio`
  and checks the extracted firmware's sha256 — the same hashes as the build,
  whatever the source.  About 30 s per version on the Vigor; ~0.5 MB
  of flash each; kept across sysupgrade (`/lib/upgrade/keep.d`).  This is
  what OpenWrt does for non-redistributable firmware (the Lantiq VRX200
  vectoring firmware installer).
* busybox in both images has `unzip`, `unlzma` and `cpio` (`build.config`).

Sources (`firmware.mk`, `FW_V*_SOURCES`; checked 2026-12-22).  The same two
firmware packages ship in several Planet downloads:

| Firmware | Zip | Where | Initramfs offset |
|---|---|---|---|
| v2 `9062bd47…` | `FW_VC-230Nv2_v2.0b131014.zip` (`f35f0550…`) | Planet, Wayback, ftp.asm.cz | 3,395,584 |
| v2 `9062bd47…` | `FW_VC-230v2_v2.0b130822.zip` (`bf56d004…`, VC-230 v2) | ftp.asm.cz, Wayback (saved 2026-12-22) | 3,395,584 |
| v1 `7d4a5170…` | `FW-VC-230N_v1.1b121005.zip` (`966de9cd…`) | Planet, Wayback | 3,395,584 |
| v1 `7d4a5170…` | `FW-VC-230_v10b100922.zip` (`dbe1cd43…`, VC-230 hw 1) | ftp.asm.cz, Wayback (saved 2026-12-22) | 3,092,480 |

Tested on the Vigor (2026-12-22, image built with `PUBLIC=1`): first boot
reports "no DSP firmware"; `vdsl-firmware-install v2 --restart` fetched from
Planet, extracted and checked in 65 s, the line trained and LAC came up; a
sysupgrade kept the firmware (line up again without reinstalling).  Also
tested: Planet blocked → Wayback; Planet + Wayback blocked → ftp.asm.cz;
`--file` with each zip (incl. the 3,092,480-offset one), with an extracted
`.b`, and with an unknown file (refused).

If every download disappears: `vdsl-firmware-install --file <zip or
firmware_package.b>` takes any copy you have, identifies a known zip by its
sha256 and extracts it (the result is still checked); for builds, put the
zip in OpenWrt's `dl/` and it is used without downloading.  Without the CO
firmware a box can still run as a **CPE** from DrayOS's own copy
(`firmware_package_drayos_cpe.b` in the stock firmware / your flash backup;
CPE-only).

## Metanoia firmware source (for a redistributable build)

**Current (2026-12-21): two packages; only v2 is in the default image.**
* `metanoia-vdsl-firmware` = Planet **VC-230Nv2 2.0b131014** (default):
  `/lib/firmware/metanoia/firmware_package_v2.0b131014.b`, with
  `firmware_package.b` linking to it.  Zip sha256 f35f0550…, blob sha256 9062bd47….
* `metanoia-vdsl-firmware-v1` = Planet **VC-230N 1.1b121005**:
  `firmware_package_v1.1b121005.b`.  Zip sha256 966de9cd…, blob 7d4a5170….
  Built as a module (`=m`) next to the image: install it with
  `opkg install metanoia-vdsl-firmware-v1_*.ipk` (about 440 KB on the overlay).
* Selected with `uci set vdsl.global.firmware=v1|v2` (default v2) and
  `/etc/init.d/vdsl restart`.  `vdsl.global.package` (explicit path) wins.
  A missing file or unknown value falls back to `firmware_package.b`, with a
  log line.
* Why v2 is the default: v1.1 doesn't train with a DrayTek Vigor 130 (Lantiq,
  vectoring) but v2.0 does; see FINDINGS.md.  Both build from one Makefile
  (v1 via `Download/planet-v1`), with the same `extract-fw.py`.

History below.

The bundled `firmware_package.b` (CO + CPE DSP images + binary-driver MIB map)
comes from Planet's VC-230N firmware, downloaded from Planet's site:
* **https://www.planet.com.tw/storage/products/26688/FW-VC-230N_v1.1b121005.zip**
  (3,859,165 B, Last-Modified 2013-03-15; checked live 2026-12-20).  Inside:
  `FW-VC-230N_v1.1b121005.bin` = uImage → LZMA kernel → LZMA initramfs
  (cpio at 0x33d000) → `/mtd/bin/firmware_package.b` (439,606 B).
* Older build: `.../26688/FW-VC230N_10b091230.zip` (3,564,656 B, 2010).
The package is Metanoia/Planet proprietary: do not commit it to a public tree.
**Done (2026-12-21):** `package/firmware/metanoia-vdsl-firmware` downloads the
zip at build time (Planet URL, Wayback `id_` raw URL as mirror, PKG_HASH
966de9cd…), and `extract-fw.py` (stdlib Python: uImage → LZMA → cpio) pulls
out `firmware_package.b`, checked against sha256 7d4a5170…  The blob is no
longer in the source tree (private copies in `research/firmware-private/`).  Alternative
for later: extract DrayTek's CPE-only package from the user's own flash.
* **Wayback copies (verified byte-identical, 2026-12-20):**
  - v1.1: https://web.archive.org/web/20261220210755/https://www.planet.com.tw/storage/products/26688/FW-VC-230N_v1.1b121005.zip
    sha256 966de9cdb9cfd6dfe3e328cedd772d7350965e86703585c09aa80777fd255046
  - v2.0b131014 (VC-230N hw v2, newer Metanoia package, MIB 010510, CO 191,388 B):
    https://web.archive.org/web/20261220210845/https://www.planet.com.tw/storage/products/48417/FW_VC-230Nv2_v2.0b131014.zip
    sha256 f35f0550593f04c3ca085e5da08e07cbb78cc85d06b17282922e08d1c31e8be4
