# Installing OpenWrt on a DrayTek Vigor 2850

This guide installs the OpenWrt image on a Vigor 2850 that is still running
DrayTek's own firmware (DrayOS), using DrayOS's normal firmware upgrade page.
No serial console, opening the case, or special tools are needed.

The whole process takes about 15 minutes, most of it waiting for the router to
write the firmware. **Don't interrupt the upgrade once it starts** (step 5).

For the technical details (flash layout, the `.all` format, serial-console
methods and full recovery), see [FLASHING.md](FLASHING.md).

## What you need

- A Vigor 2850 running DrayOS. Tested on DrayOS 3.8.8.2.
- A computer with an Ethernet port, and a network cable.
- The `V2850_openwrt_<version>.all` file from this project's
  [GitHub Releases page](https://github.com/marrold/Draytek_2850_DSLAM/releases/latest). Check it against `sha256sums.txt` from the same release.
- After the install: a network with a DHCP server and internet access (your
  normal home or office LAN). OpenWrt gets its address by DHCP, and downloads
  the VDSL firmware from the internet (step 8).

> **Keep the file name.** DrayOS only accepts upgrade files whose names
> match `V2850….all`. The release files are already named that way. If you
> build the image yourself, rename `…-squashfs-draytek.all` to something like
> `V2850_openwrt.all`.

## 1. Connect to the router

Connect your computer to one of the router's LAN ports. With DrayOS's default
settings, the router is at **http://192.168.1.1** and gives your computer an
address by DHCP. If your router has been reconfigured, use its current
address instead.

## 2. Log in

Log in to the DrayOS web interface. The factory default username and password
are `admin` / `admin`. If you don't know the password, reset DrayOS to factory
defaults first (hold the recessed reset button for about 10 seconds while the
router is running).

![DrayOS login page](images/install/draytek_login.png)

*The DrayOS login page. (The red "incorrect" message in this screenshot is
from an earlier attempt; you won't see it.)*

## 3. Note the current firmware version

The **System Status** page opens after you log in. Write down:

- the **Firmware Version** (here `3.8.8.2_2471201`), so you can reinstall the
  same DrayOS later if you want to go back;
- the **serial number** from the label on the underside of the router.

![DrayOS System Status page](images/install/draytek_status.png)

Optionally, save your DrayOS settings under **System Maintenance →
Configuration Backup**. Installing OpenWrt doesn't erase that settings area,
but a backup file is handy if you go back to DrayOS.

## 4. Open the firmware upgrade page

In the left-hand menu, click **System Maintenance** to open it, then
**Firmware Upgrade**.

![System Maintenance menu expanded](images/install/draytek_menu.png)

## 5. Upload the OpenWrt image

Under **Web Firmware Upgrade**, click **Choose File**, select the
`V2850_openwrt_<version>.all` file, then click **Upgrade**.

Ignore the **TFTP Firmware Upgrade from LAN** section below it; this guide
doesn't use it.

![Firmware Upgrade page](images/install/draytek_upgrade.png)

DrayOS now shows "Firmware Upgrade is in progress… It must NOT be
interrupted!"

![Firmware upgrade in progress](images/install/draytek_upgrade_progress.png)

**Wait for the "Congratulation!" page. This takes about 8 minutes.** The
progress bar is only an animation and doesn't show how far the write has got.
Don't switch the router off, unplug it, or restart it before the success
page appears. If you do, see [If something goes wrong](#if-something-goes-wrong).

## 6. Restart into OpenWrt

When the upgrade is complete, DrayOS shows "Congratulation! Firmware file has
been uploaded successfully."

![Firmware upgrade complete](images/install/draytek_upgrade_complete.png)

Click **Restart**. The router boots into OpenWrt in about a minute. The first boot takes
a little longer than later ones, because OpenWrt sets up its settings
storage.

## 7. Find the router and log in

Out of the box, OpenWrt on the Vigor 2850:

- bridges all four LAN ports and the VDSL line together;
- gets its own address **by DHCP** (it is no longer at 192.168.1.1, and it
  doesn't run a DHCP server);
- has the hostname **`vigor2850`**;
- has **no root password** until you set one;
- runs SSH and the LuCI web interface (there is no telnet).

Connect one of the LAN ports to your normal network. Then find the address it
was given, from your main router's DHCP lease list (look for `vigor2850`), or
with a network scan. Open `http://<that address>/` in a browser and log in as
`root` with an empty password.

**Set a root password straight away** (LuCI prompts you to, under
**System → Administration**).

## 8. Download the VDSL firmware

The DSP firmware for the VDSL chip is proprietary, so the published image
doesn't include it, and the VDSL line stays down until you add it. The router
downloads it from Planet's website and checks it itself:

- in LuCI: **Network → VDSL → Download VDSL firmware**; or
- over SSH: `vdsl-firmware-install --restart`

This takes about a minute and needs internet access from the router's LAN.
The firmware is kept across later OpenWrt upgrades.

## 9. Save a backup of the router's own data

In LuCI, go to **System → Backup / Flash Firmware → Save mtdblock contents**
and download each of `uboot`, `drayboot-cfg`, `fwdiag` and `ubootconfig`.
These hold the router's MAC address, boot loader and DrayOS settings. The
install never writes them, so they are exactly what was there before. Keep
them somewhere safe.

## Next steps

- Configure the line (CO or CPE mode, band plan, profiles) under
  **Network → VDSL**.
- To route the line, run a PPPoE server, or act as an L2TP LAC instead of
  bridging, see [BUILD.md](BUILD.md#configuration-on-the-box) and
  [LAC.md](LAC.md).
- To upgrade to a newer release later, use the `*-sysupgrade.bin` file under
  **System → Backup / Flash Firmware → Flash new firmware image**, as on any
  OpenWrt device. Don't use the `.all` file for upgrades.

## If something goes wrong

**The router doesn't come back after the upgrade.** If the upgrade was
interrupted, or the router was restarted before the "Congratulation!" page,
the firmware fails its checksum. The router's boot loader (DrayBoot) then
stops in its recovery mode at **192.168.1.1**, waiting for a firmware file.
Nothing else is damaged. Give your computer a static address such as
192.168.1.10/24, connect it to a LAN port, and send the `.all` file by TFTP:

```
tftp -m binary 192.168.1.1 -c put V2850_openwrt_<version>.all
```

(On Windows, enable the "TFTP Client" feature, then run
`tftp -i 192.168.1.1 PUT V2850_openwrt_<version>.all`.)

The upload takes a few seconds, and OpenWrt then boots by itself in about a
minute.

**DrayOS rejects the file straight away.** Check that the file name starts
with `V2850` and ends in `.all`, with only letters, digits and underscores in
between.

**You can't find the router on the network.** Check that it is connected to a
network with a DHCP server. If you have a serial console, `ip addr` shows the
address it got.

## Going back to DrayOS

Download the DrayOS firmware for your version from DrayTek's legacy Vigor 2850
page (for example `v2850_a9_3882.all` for 3.8.8.2_2471201) and send it to
DrayBoot's TFTP recovery mode as above. Getting into recovery mode from a
working OpenWrt install currently needs the serial console (press a key at
DrayBoot's countdown). [FLASHING.md](FLASHING.md#recovery) covers this and
the other recovery methods.
