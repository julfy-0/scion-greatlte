# Galaxy Note8 (`greatlte`, Exynos 8895) XNU / HakiOS Bring-Up — Full Documentation

**Target Device:** Samsung Galaxy Note8 (`SM-N950FD`, `greatlte`, Exynos 8895, Mali-G71 MP20, 6 GiB RAM, `1440×2960` S6E3HA6 panel)  
**Build Tree (WSL):** `~/scion-note8`  
**Partial Mirror (Windows):** `C:\Users\Rafi Saputra\Downloads\note8\scion-kernel-note9\`  
**Output Boot Image:** `C:\Users\Rafi Saputra\Downloads\note8\xnu-greatlte-ios.img` & `F:\note8\xnu-greatlte-ios.img`  
**Reference Kernels:**
- `F:\KryptonKernel-N950F-master.zip` (Samsung Note8 `N950F` Exynos 8895 BSP kernel + DTS)
- `F:\android_kernel_samsung_universal8895-9.zip` (Exynos 8895 AOSP/LineageOS kernel + `exynos8895_acpm_dvfs.fw.ihex` + `acpm_dvfs.c`)

---

## 1. Subsystem Status Matrix

| Subsystem | Status | Verified Result / Current State |
|---|---|---|
| **Bootloader Shim (`greatloader`)** | **Working** | Non-verbose boot with centered bold white `greatloader` splash (`devices/greatlte/shim/loader.c`). Wakes UFS `W-LUN 0xD0`, unmasks DECON trigger, builds Exynos 8895 ADT (`artwork-display-gamut=sRGB`, `/arm-io/wlan`). |
| **Warm Reboot & Logs (`esslog=2`)** | **Working** | `pmsg-ramoops-0` (`0x92004000`, 16,372 bytes) recovered cleanly in TWRP via 3 s Bixby + Vol Down warm PMU `SWRESET` (`INFORM2=0x12345678`, `INFORM3=0x12345674`). |
| **Memory Map (`hakios-extra-ram`)** | **Working** | ~3.97 GiB high-bank DRAM (`0x880000000`–`0x97fffffff`, reserving `0x8f0000000..0x8f2000000` for `UFS_PROBE_DMA` + `PRAM`). |
| **Persistent Storage (`var_hfs=ufs_USERDATA_data`)** | **Working** | Native Exynos 8895 UFS (`0x11120000`, `ufs_native=4 ufs_native_soc=exynos8895 system_apfs=ufs_SYSTEM`) + **51.8 GB HFSX** `/private/var` on `USERDATA` with hardware-fenced `ufshc_open_window` writes (`24,247 writes / 638 MB` synced cleanly on exit). |
| **CPU & ACPM DVFS (`exynos8895_acpm_dvfs.fw`)** | **Working** | All 8 cores online (`small_cores_after=0`: 4× A53 @ `1.69 GHz` + 4× M2 @ `1.794 GHz`). 23,552-byte ACPM DVFS firmware loaded (`pid=3 base=0x3800`, ch `0`, `0x0B040000 | idx`): `MIF 1.794 GHz`, `INT 667 MHz`, `CPUCL0 1.69 GHz`, `CPUCL1 1.794 GHz`, `G3D 546 MHz`. |
| **Mali-G71 MP20 GPU (`mali=9 gpu=1`)** | **Working (546 MHz)** | Panfrost OpenGL ES 3.1 (`GPU_ID=0x60a00001` aliased to `0x6000`, `shader=0x17771777`, `mmu=0x2830`, `threads=384`). 0 failed job chains; fragment jobs `266–359 µs` (`546 MHz`). |
| **Display Scan-Out & UI (`fb_flip=1 fb_rt=1 ca_vbl=1`)** | **Working (44 fps)** | Hardware page-flipping on `G0` (`0x12860000`) + VBL pacing (`ca_vbl=1`) hitting **44 fps (`159/225` frames `< 18 ms`, median `< 17 ms`)**. `VGF0` (`fb_dpp=1`) hits `idma_err=10` on 8895. `eagl.c` `fwidth` fix renders rounded UI; `artwork-display-gamut=sRGB` fixes Safari/WebKit black tiles. |
| **Panel Brightness & Sleep (`panel=1`)** | **Working** | `hakios.s6e3ha8.c` (`DSIM0` `0x12870000`, AOR mode `panel_gamma=0`): working Control Center brightness slider and Power-button screen sleep/wake (`panel=1 panel_blank=1 brightness_bridge=2 touch_blank=1`). |
| **Touch, S Pen & Keys** | **Working** | `sec_ts` (`y661_great`, `0x48` on `0x108E0000`, `s6sy761=2`), Wacom `W9018` (`0x56` on `0x10490000`, `spen=3`), `touch_blank=1`, GPIO keys (`exynos_keys=2`). |
| **Battery & Fast Charging (`MAX77865`)** | **Working** | `hsi2c_32@10970000` (`USI13` `0x1082102C` mode `0xA`, `GPE5-6/7` `0x109800C0`): `0x36` fuel gauge (`fg_resistor=1` → `156.25 µA/LSB`, `0.5 mAh/LSB`, `FG_TEMP 0x08`) and `0x69` charger (`1500 mA` input / `2000 mA` CC within `0–45 °C`, verified `+755 mA` net charging). |
| **Wi-Fi (`BCM4361 B0`, `pcie0@116A0000`)** | **Working** | `14e4:441f` rev `03` (SEMCO `82 33`, `nvram.txt_r02j_b0`), Exynos 8895 PHY/PCS + split 3-viewport iATU, **`SPI 345` (`INTID 377`) hardware `INTx`**, **`wifi_pcie_coherent=1`** cache-coherent 44 MB DMA, `brcmfmac=8` + `/arm-io/wlan` + `en0` + Safari working. |
| **Bluetooth (`BCM4361 B0`, `uart@10830000`)** | **Testing Fix** | Fixed `CMU_TOP` `UART_BT` (`0x10C8=2, 0x18D0=1` → exact `200 MHz` from `PLL_SHARED2_DIV2`), restored `UCON=0x5` (`clksel_mask=0`), skipped 9810 `USI_CON`, enabled `S2MPS17 RTCBUF 0x11` bit `0x04`, embedded `bcm4361B0_semco.hcd`, and rebuilt `userland` with **`BT=1`** (`BlueTool` + `bluetoothd`). |
| **Audio / Cameras / Sensors / USB Gadget** | **Not Started** | Next targets: `ABOX` (`0x13E50000`) + `CS47L93` + `MAX98506` (`0x31`), cameras, sensors, DWC3 USB console, and Port Control app. |

---

## 2. Detailed Implementation & Fixes

### A. Persistent Logging & Automated TWRP Workflow
- **`xnu-src/xnu-8796.121.2/osfmk/arm64/loader_return.c`**:
  - `esslog=2` writes kernel `printf`/`IOLog` + early loader log to Note8 TWRP's `pmsg-ramoops-0` (`0x92004000`, 16,372 bytes).
  - Warm PMU reset (`0x16480000`): `INFORM2=0x12345678`, `INFORM3=0x12345674`, `SWRESET=1` returns to TWRP with zero DRAM bit decay.
- **Host PowerShell Automation (`C:\Users\Rafi Saputra\Downloads\note8\`):**
  - `flash-note8.ps1`: pushes `xnu-greatlte-ios.img`, verifies `/tmp/boot.img` SHA-256, flashes `/dev/block/by-name/BOOT` (`/dev/block/sda7`), verifies block readback SHA-256, and runs `adb reboot`.
  - `pull-note8-log.ps1`: pulls `/sys/fs/pstore/pmsg-ramoops-0` from TWRP into `logs/pmsg-*.txt`.
  - `format-userdata-hfs.ps1`: formats Note8's 51.8 GB `USERDATA` (`13,259,387` × 4 KB blocks) as a case-sensitive journaled HFSX volume and verifies SHA-256 readback.

### B. Persistent 51.8 GB `/private/var` (`USERDATA`)
- **`drivers/storage/hakios.ufs.c`**:
  - Extended `ufs_native=4` (`ufs_own`) so `ufs_write=1` + `ufs_native_write=USERDATA` exposes `/dev/ufs_USERDATA_data` alongside `/dev/rufs_USERDATA`.
  - Routes block strategy writes through `ufs_own_write()` (hardware-fenced exclusively to `USERDATA`'s `start_lba..blocks` via `ufshc_open_window()`) and `DKIOCSYNCHRONIZE` through `ufshc_sync()`.
  - Verified on Note8: `ufs: synced (0); 24247 writes, 638 MB this run`.

### C. ACPM DVFS & Performance (`MIF 1.794 GHz`, `INT 667 MHz`, `CPU 1.69/1.794 GHz`, `GPU 546 MHz`, `ca_vbl=1`)
- **`drivers/core/hakios.exynos8895_acpm_dvfs_fw.h`** & **`drivers/core/hakios.exynos_acpm.c`**:
  - Embedded 23,552-byte `exynos8895_acpm_dvfs.fw`, patched `struct plugin` stride to `0x2c` (`+0x1c`/`+0x24`/`+0x28`), attached `pid=3 base=0x3800 err=0`, and set `acpm_ch_dvfs = 0u`.
- **`drivers/gpu/hakios.mali.c`**:
  - Aliased `0x60a0` → `0x6000` for Panfrost; boosted `ACPM_VCLK_TYPE` (`0x0B040000`) domains: `dvfs_mif=1794000`, `dvfs_int=667000`, `dvfs_cpucl0=1690000`, `dvfs_cpucl1=1794000` (4-core safe ceiling; `2.314 GHz` is 1–2 core only and caused panics across 4 active M2 cores), `dvfs_g3d=546000` (stock Mali-G71 MP20 max).
- **`ca_vbl=1` (`userland/src/inject.c`):** hooks CoreAnimation's frame clock to `DECON`'s 60 Hz refresh notifications, lifting active UI pacing from `~22–27 fps` to **`44 fps` (`159/225` frames `< 18 ms`, median `< 17 ms`)**.

### D. Display, Safari sRGB Fix & Panel (`DECON_F` + `S6E3HA8` + `eagl.c`)
- **`devices/greatlte/shim/mkadt_dreamlte.py`**: set `artwork-display-gamut = "sRGB"` on `/device-tree/product` (replacing donor `P3`), fixing Safari/WebKit's black 10-bit `w30r`/`b3a8` tiles and eliminating `p3c` warnings.
- **`userland/src/eagl.c`**: `#define fwidth(x) ((x) * 0.0 + 0.02)` fixes Mali-G71 Panfrost derivative bug in `supercircleImage()` rounded UI shaders.
- **`drivers/gpu/hakios.s6e3ha8.c`**: `DSIM0` (`0x12870000`), AOR brightness slider (`brightness_bridge=2`), and Power-button sleep/wake (`panel_blank=1`).

### E. Battery & Fast Charging (`MAX77865`)
- **`drivers/power/hakios.max77705.c`** & **`devices/greatlte/configs/greatlte.config`**:
  - `hsi2c_32@10970000` (`USI13` `0x1082102C` mode `0xA`, `CMU_PERIC1` `0x10800000` gates `0x20CC`/`0x20D0` mux `0x02C0` at `26 MHz`, `GPE5-6`/`GPE5-7` at `0x109800C0`).
  - `MAX77865` fuel gauge (`0x36`, `fg_resistor=1` → `156.25 µA/LSB`, `0.5 mAh/LSB`, `FG_TEMP 0x08`) and charger (`0x69`: `CHG_INT_OK` `0xB2` bit 6 `CHGIN_OK`, `CHG_CNFG_06` unlock + watchdog kick, `CHG_CNFG_09 = 1500 mA`, `CHG_CNFG_02 = 2000 mA` with `0–45 °C` thermal limit). Verified `+755 mA` net charging.

### F. Wi-Fi (`BCM4361 B0` on `pcie0@116A0000`)
- **`drivers/wifi/hakios.exynos_pcie.c`**:
  - Exynos 8895 addresses (`CFG 0x11BFF000`, `SYSREG 0x11421000`, `PMU 0x16480000`, `GPIO_ALIVE 0x164B0000`, `CMU_TOP 0x15A82078`, `gpj1-0/2/3` at `0x11430000`, `gates_8895`/`qchs_8895`).
  - Exynos 8895 PHY/PCS calibration (`pci-exynos8895_cal.c`: `cmn_8895[48]`, `trsv_8895[156]`, Kangchen double-write).
  - Split 3-viewport iATU (`CFG0` `0x11BFF000`, `BAR2` 3 MB at `0x11800000`, `BAR0` CPU `0x11B00000` → PCI `0x11C00000`) + `quirk_brcm_enable` BAR0 retry.
  - `loader_log_line()` in `hakios_exynos_pcie_quiesce()` (avoids interrupt-disabled console panic on exit).
- **`drivers/wifi/hakios.brcmfmac.c`** & **`xnu-deps/build/brcmfmac/out/brcmfmac.o`**:
  - Built `brcmfmac.o` via `./tools/mk-brcmfmac.sh`.
  - Embedded Note8 `B0` firmware (`bcmdhd_sta.bin_b0`, `nvram.txt_r02j_b0`, `bcmdhd_clm.blob`, `/efs/wifi/.mac.info`) into `userland/root/fw/`.
  - Enabled **`SPI 345` (`INTID 377`)** hardware `INTx` and **`wifi_pcie_coherent=1`** (`SYSREG_FSYS1 + 0x700` bits `9:8 = 3`).
  - Added `/arm-io/wlan` (`marconi-wifi`) to `mkadt_dreamlte.py` so `launchd` starts `wifid` + `en0` DHCP.

### G. Bluetooth (`BCM4361 B0` on `uart@10830000`)
- **`drivers/bluetooth/hakios.bcm4361_bt.c`**:
  - `UART_BT = 0x10830000`, `CMU_PERIC1` `0x207C`/`0x2080` + `QCH 0x3040` + `mux 0x0180`, `gpa4-1..4` at `0x164B00A0` (with pull-up `0x33330`), `BT_EN = gpj1-7` & `BT_WAKE = gpj1-4` at `0x11430000`, `S2MPS17 RTCBUF 0x11` bit `0x04`.
  - Fixed `CMU_TOP` `0x10C8 = 2` (`DIV_PLL_SHARED2_DIV2` 400 MHz) / `0x18D0 = 1` (`/ 2` = `200 MHz`), restored `UCON = 0x5` (`clksel_mask = 0`), skipped 9810-only `USI_CON`, and rebuilt `userland/root.apfs` with **`BT=1`**.

---

## 3. Current Build & Pack Command

```bash
# 1. Build brcmfmac.o once
./tools/mk-brcmfmac.sh

# 2. Build userland/root.apfs (with GL=1, BT=1, and fw-wifi / fw-bt staged)
(cd userland && PATH="$PWD/../xnu-deps/host/bin:$PATH" ALONE=1 RC=rc.launchd GL=1 BT=1 NO_AIR=1 QUIET=1 REST=1 ./build.sh)

# 3. Configure and build hakios-kernel
make greatlte_defconfig
make kernel

# 4. Pack xnu-greatlte-ios.img
./devices/greatlte/mkimage.sh -q \
  -b "/mnt/c/Users/Rafi Saputra/Downloads/note8/stock_note8_boot.img" \
  -o xnu-greatlte-ios.img -k hakios-kernel -r userland/root.apfs \
  s6sy761=2 spen=3 exynos_keys=2 ufs_native=4 ufs_native_soc=exynos8895 \
  ufs_native_write=USERDATA ufs_write=1 system_apfs=ufs_SYSTEM var_hfs=ufs_USERDATA_data \
  esslog=2 small_cores_after=0 mali=9 gpu=1 fb_flip=1 fb_rt=1 ca_vbl=1 \
  panel=1 panel_blank=1 brightness_bridge=2 touch_blank=1 max77705=1 max77705_chg=1 \
  wifi_pcie=6 wifi_pcie_ungate=1 wifi_pcie_coherent=1 wifi_vendor=0 \
  brcmfmac=8 brcmfmac_tcm_idx=1 wifi=1 bt=7 bt_keep=1 bt_vendor=0 bt_hcd=bcm4361B0.hcd
```
