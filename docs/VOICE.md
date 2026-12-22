# DrayTek Vigor 2850 voice hardware

Status, 2026-12-15: **parked**.  Worked out from strings in DrayOS 3.8.8.2
(`v2850_a_3882.all`, decompressed with a DrayTek LZ4 decompressor (`draylz4.py`, not in this repository)); no
box has been opened or run.  The VDSL (Metanoia) driver comes first.

Update 2026-12-20: the unit in hand has **no voice hardware** (DrayOS reports
ISDN detect failed, and no FXS was seen), so this needs a V/Vn board to
resume.

## Parts

| Function | Part | Evidence in DrayOS |
|---|---|---|
| Voice DSP | Danube's own voice core (Infineon "VMMC"), reached through the MPS mailbox | `@(#)IFX MIPS24KEc MPS driver, version 2.0.0.0`, `@(#)IFX VMMC device driver, version 1.3.0.5`, `ifx_mps_download_firmware`, `DANUBE_MPS_CHIPID` |
| Telephony API | Infineon TAPI | `@(#)IFX TAPI, version 3.7.1.5`, paths `../TAPI_371/drv_vmmc_130/` |
| FXS (2 ports) | Infineon DuSLIC on PCM to the VMMC | `@(#)IFX DuSLIC device driver, version 1.3.0.5`, `DuSLIC version = %x, type = %x, channels = %x` |
| FXO (1 PSTN port) | discrete line interface, Infineon "DAA abstraction" driver: Danube GPIOs for ring, battery, polarity, parallel off-hook; audio through a DuSLIC channel | `IFX DAA abstraction module, version 1.1.1.0`, `daa_sh_BAT`, `daa_sh_POL`, `daa_sh_APOH`, `drv_daa, failed to open drv_duslic`, `drv_daa, failed to release GPIO reservations` |
| ISDN (some models) | two S0 ports in place of FXS | `[1|2|3|4]:1.FXS1, 2.FXS2, 3.ISDN-S0_1, 4.ISDN-S0_2` |

DrayOS also bridges an FXS port straight to the PSTN line ("Loopthrough to
PSTN", `FXO_CONNECT_ISDN`), and relays fax (`T.38`).

The VMMC voice firmware is loaded by DrayOS at start-up, so it is somewhere
in the decompressed image; not yet located.

## OpenWrt

* VMMC and TAPI: OpenWrt has carried Lantiq `ltq-vmmc` / `ltq-tapi` packages
  for Danube; check whether current releases still have them.
* DuSLIC and the DAA driver: not in OpenWrt as far as known.  They are
  Infineon reference drivers of the same family as those in DrayOS; GPL
  releases of them may exist in other vendors' sources.
* Fits the board-neutral voice interface used by sipd on the VG224 and 3825.

## To do, when resumed

1. Find the VMMC firmware blob in DrayOS (look at what `ifx_mps_download_firmware` is passed).
2. Identify the DuSLIC part and its bus (SPI or the EBU) on a real board.
3. Map the DAA's GPIOs (from DrayOS's DAA board-init code, or the board).
4. Look for GPL DuSLIC / DAA driver sources.
