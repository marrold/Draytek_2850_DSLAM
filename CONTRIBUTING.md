# Contributing

Pull requests are welcome, small or large, written by hand or with an AI tool. This page is the rules; the detail is in the docs it links.

## Before you start

- **Small fixes:** open a pull request.
- **Anything bigger** (the VDSL driver or the device tree, the flash layout, the `.all` format or the install path, the default network setup, how the DSP firmware is fetched, a new package): open an issue first and say what you plan. How the image is built and configured is in [docs/BUILD.md](docs/BUILD.md); the hardware is in [docs/BOARD.md](docs/BOARD.md); the flash and install are in [docs/FLASHING.md](docs/FLASHING.md).
- One change per pull request. Name the issue it closes.

## Licence

- GPL-2.0 ([LICENSE](LICENSE)). By sending a pull request you license it under these terms.
- Every new source file starts with an `SPDX-License-Identifier` line.
- No code under a licence that cannot be combined with GPL-2.0. Third-party code says where it came from in its header, as `openwrt/package/network/lacd/src/md5.c` does.
- **Never proprietary files.** No Metanoia DSP firmware (`firmware_package*.b`), no DrayOS or DrayBoot images, no Planet firmware, no flash dumps or backups, no decompiled code, and no image from your own build (it contains the DSP firmware). The source tree holds only URLs and hashes for the firmware ([docs/BUILD.md](docs/BUILD.md#two-kinds-of-image-own-build-vs-published-2026-12-22)). `.gitignore` keeps `research/` out; check `git status` anyway. A flash backup holds the router's MAC address and settings: keep it private.

## What a pull request needs

1. **The tests pass**, and you say what else you tested. `sh tests/run.sh` takes a few seconds and needs no router (below). CI runs it on every push and pull request ([.github/workflows/test.yml](.github/workflows/test.yml)).
2. **New behaviour has a test** where it can run without a router: the `.all` packer and the first-boot hook in `tests/`, the firmware installer in `tests/test-firmware-install.sh`.
3. **It builds.** CI builds every pull request ([.github/workflows/build.yml](.github/workflows/build.yml)), about 1.5 to 2 hours without the builder image, and fails if any DSP firmware ends up in the image.
4. **Tried on a router** if it touches the driver, the device tree, boot, flash or install: say what you ran, and with which modem at the other end of the line. If you have no router, say so; someone with one will try it.
5. **Docs updated** in the same pull request: the page in `docs/` for that part, and [docs/NEXTSTEPS.md](docs/NEXTSTEPS.md) if what works has changed.

## Testing without a router

Needs python3, busybox (with `unzip`, `unlzma` and `cpio`), a C compiler and make; shellcheck and node are used if installed. No proprietary firmware is needed: the tests make stand-ins with the same structure.

```
sh tests/run.sh                        # everything, a few seconds
python3 tests/test_mkdraytek.py        # the .all packer: DrayOS and DrayBoot's header and checksum rules
sh tests/test-loader-header.sh         # the first-boot hook that shrinks the loader header
sh tests/test-firmware-install.sh      # vdsl-firmware-install and extract-fw.py, with fake downloads
sh tests/test-lacd-config.sh           # lacd's configuration checks (lacd -t)
sh tests/test-static.sh                # shell, Python and LuCI syntax, shellcheck, host builds of lacd and metanoia-ctl
```

The `lacd` bench is separate: `sudo openwrt/package/network/lacd/test/bench.sh` (about 6 minutes) runs lacd against two xl2tpd LNSes, PPPoE clients in network namespaces and FreeRADIUS. It needs root and changes the PPP and FreeRADIUS secrets while it runs, so use a VM, or let CI run it: it runs on pull requests that touch lacd, and a release waits for it ([docs/LAC.md](docs/LAC.md#test-bench)).

## Building

`openwrt/build.sh` sets up an OpenWrt 24.10 tree and builds the image; `PUBLIC=1` builds the published kind, without the DSP firmware. CI is the exact recipe. Details, outputs and the two kinds of image: [docs/BUILD.md](docs/BUILD.md).

## Trying a build on a router

- **Start from RAM.** From the `DrayBoot #` prompt on the serial console, TFTP the initramfs image and `bootm` it: nothing from flash is mounted, and a reset brings back what was there ([docs/BOARD.md](docs/BOARD.md)).
- **Never write** `uboot`, `drayboot-cfg`, `fwdiag` or `ubootconfig`. They hold the boot loader, the MAC address and the U-Boot environment, and OpenWrt maps them read-only on purpose. Code that writes them will not be merged.
- **Recovery:** DrayBoot is never written, so its TFTP recovery mode at 192.168.1.1 always works ([docs/FLASHING.md](docs/FLASHING.md#recovery)).
- The serial console is 3.3 V, 115200 8N1. Check the pins with a meter first ([docs/BOARD.md](docs/BOARD.md)).

## Code

- Kernel code (`openwrt/package/kernel/`) follows Linux kernel style.
- Packages follow OpenWrt's package conventions; settings live in UCI config, not in scripts.
- LuCI pages are client-side JavaScript views, as in the existing `luci-app-*` packages.
- Shell scripts are POSIX `sh` for busybox.
- Each file opens with a comment that says what it is for. Comments say why, in plain sentences.
- Small: the router has 8 MB of flash and about 1.8 MB for settings. Say what a new package or dependency costs in size.

## Writing

- **Markdown is not hard-wrapped** in new or rewritten docs. One paragraph is one line.
- Docs are short and plain, and link rather than repeat.

## Commit messages

```
Area: what changed, in the present tense

Why, and anything a reviewer would not see in the diff. One paragraph per line. Issue #N.
```

The area is the part changed: `Driver`, `VDSL`, `LuCI`, `LAC`, `PPPoE`, `Build`, `CI`, `Installer`, `Docs`. No full stop on the subject. A body is optional when the subject says it all.

## AI-assisted contributions

Welcome, on one condition: **you have read, checked and tested what you send**, and you can answer questions about the change. Untested output will be closed.

Point your tool at this file and the docs for the part you are changing before it writes anything.
