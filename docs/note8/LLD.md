# Low-Level Design (LLD) — Samsung Galaxy Note8 (`greatlte`) HakiOS / XNU Port

**Target Device:** Samsung Galaxy Note8 (`SM-N950FD`, `greatlte`, Exynos 8895, Mali-G71 MP20, 6 GiB RAM)  
**OS Target:** HakiOS / XNU (`xnu-8796.121.2`, Darwin 22.5, iOS 16.5 `20F66`)  
**Build & Workspace:** a Linux/WSL checkout of this tree (`~/scion-note8` in the author's setup); build there, not in the Windows copy

---

## 1. System Architecture & Boot Chain

```mermaid
flowchart LR
    SBOOT["Samsung S-Boot"] --> GL["greatloader Shim (devices/greatlte/shim/loader.c)"]
    GL -->|"ADT + Kernel + root.apfs (/dev/md1)"| XNU["XNU Kernel (xnu-8796.121.2)"]
    XNU -->|"system_apfs=ufs_SYSTEM (RO)"| SYS["iOS 16.5 System Volume (/)"]
    XNU -->|"root.apfs (RO RAM disk)"| RW["/redwood Overlay"]
    XNU -->|"var_hfs=ufs_USERDATA_data (RW)"| VAR["51.8 GiB HFSX (/private/var)"]
    RW -->|"init -> kern.exec_inject + bind mounts"| LAUNCHD["/sbin/launchd & iOS Userland"]
```

### Bootloader Shim (`devices/greatlte/shim/`)
- `loader.c`, `start.S`, `pmic.c`, `display_probe.c`, `touch_probe.c`, `smp_probe.c`, `mkadt_dreamlte.py`
- Initializes `S2MPS17` PMIC rails over SPEEDY (`0x15B50000`), wakes UFS `W-LUN 0xD0`, unmasks DECON trigger, builds the Apple Device Tree (`ADT`) with `artwork-display-gamut = "sRGB"`, `/arm-io/wlan`, `/product/camera` (`flash = 1`), and `/product/haptics` (`closed-loop = 1`, `supports-3rd-party-haptics = 1`), then hands off to XNU.
- **Boot-args constraint:** XNU `BOOT_LINE_LENGTH` is **607 characters**; trailing boot-args past 607 characters are silently truncated.

### Persistent Logging & Recovery
- `xnu-src/xnu-8796.121.2/osfmk/arm64/loader_return.c` (`esslog=2`): writes kernel `printf`/`IOLog` and early loader logs to `pmsg-ramoops-0` (`0x92004000`, `16,372` bytes), preserved across warm PMU `SWRESET` (`INFORM2=0x12345678`, `INFORM3=0x12345674`, 3 s Bixby + Vol Down) and pulled in TWRP via `pull-note8-log.ps1`.
- Normal restart from `HakiosControl.app` writes `INFORM3=0x12345670` for clean PMU `SWRESET`.

---

## 2. Memory Map & Storage Subsystem

### Memory Map (`hakios-extra-ram`)
- High-bank DRAM: `~3.97 GiB` (`0x880000000`–`0x97fffffff`), reserving `0x8f0000000`–`0x8f2000000` for `UFS_PROBE_DMA` + `PRAM`, plus `0x92004000` for `pmsg-ramoops-0`.

### Exynos 8895 UFS & Partitions (`drivers/storage/hakios.ufs.c`)
- Controller at `0x11120000` (`ufs_native=4 ufs_native_soc=exynos8895 ufs_native_write=USERDATA ufs_write=1`).
- **`ufs_SYSTEM` (`system_apfs=ufs_SYSTEM`):** Read-only APFS volume built from `20F66` `rootfs` via `sysimage/select-system.py` + `tools/apfs/mkapfs.py`.
  - `select-system.py` applies a `SMALL = 4 << 20` (4 MiB) filter on framework subpaths; framework-embedded executables larger than 4 MiB must be listed in `KEEP_FRAMEWORK_EXEC` (e.g., `identityservicesd`, `LocalStorageFileProvider`, and the four `DocumentManagerUICore` `.appex`es).
- **`ufs_USERDATA_data` (`var_hfs=ufs_USERDATA_data`):** 51.8 GiB case-sensitive journaled HFSX `/private/var`. Writes route through `ufs_own_write()`, hardware-fenced to `USERDATA`'s LBA range via `ufshc_open_window()`, with `DKIOCSYNCHRONIZE` routed through `ufshc_sync()`.

---

## 3. Display, GPU & Graphics Pipeline

### Display Scan-Out & Panel (`DECON_F` + `S6E3HA8`)
- **DECON_F (`0x12860000`):** Uses `fb_flip=1 fb_rt=1 fb_filter=0 ca_vbl=1` on window `G0` (`1440×2960` @3x, VBL-paced CoreAnimation). `VGF0` (`fb_dpp=1`) is avoided because it fails with `IDMA_CFG_ERR_IMG_HEIGHT_ROTATION (0x10)` on Exynos 8895.
- **DSIM0 (`0x12870000`, `hakios.s6e3ha8.c`):** AOR brightness bridge (`brightness_bridge=2`), panel sleep/wake (`panel=1 panel_blank=1`), and `panel_reset_mode=0` / `panel_restore_all=1` on `is_8895` (avoids Exynos 9810's unmapped `0x14050000` GPIO reset).

### GPU (`Mali-G71 MP20` + Mesa Panfrost + Metal/AIR)
- **Kernel (`drivers/gpu/hakios.mali.c`, `hakios.mali.cpp`, `tools/mesa/hakios-drm/hakios.drm.c`):** Base `0x13900000`, `GPU_ID 0x60a00001` aliased to `0x6000` for Mesa 25.0.7 Panfrost (`shader=0x17771777`, 6-tier ACPM DVFS `G3D 260–546 / MIF 676–1794 / INT 200–667 MHz`, `gpu_cores_off()` in Doze, event-driven `mali_thread`, `mali=9 gpu=1`), `SUBMIT_BATCH`, shared completion page, pooled syncobj snapshots, `xnu_idle_seq`, seed-tracked D-cache clean, and client-wrapped `IOSurface` zero-copy.
- **OpenGL ES (`userland/src/eagl.c`):** Implements `EAGLContext` over Panfrost with `#define fwidth(x) ((x) * 0.0 + 0.02)` for rounded supercircle UI shaders.
- **Metal (`metal=1`, `HakiosMetal.bundle`, `libhakiosair.dylib`):** `userland/src/inject.c` (`keep_metal_from_core_animation()`) and `inject_sb.c` (`keep_metal_from_springboard()`) keep `backboardd` and `SpringBoard` on OpenGL ES while apps use `HakiosMetal.bundle` (`hakiosmetal_air.m` + `libhakiosair.dylib`). Panfrost shader disk cache is keyed by Mach-O `LC_UUID` in `/private/var/db/hakios-metal-cache` (`01777`).

---

## 4. CPU, ACPM DVFS & Thermal Control

- **CPU Topology (`small_cores_after=0`):** 4× Cortex-A53 (`MPIDR 0x100–0x103`, `455–1690 MHz`) + 4× Exynos M2 (`0x000–0x003`, `741–2314 MHz` for 1–2 active cores, `1794 MHz` 3–4 core ceiling).
- **ACPM DVFS (`drivers/core/hakios.exynos_acpm.c`, `hakios.exynos8895_acpm_dvfs_fw.h`):** Loads 23,552-byte `exynos8895_acpm_dvfs.fw` into ACPM SRAM (`0x16500000`, `pid=3 base=0x3800`, ch `0`, `ACPM_VCLK_TYPE 0x0B040000`), dynamically scaling `MIF` (`676–1794 MHz`), `INT` (`200–667 MHz`), `CPUCL0` (`455–1690 MHz`), `CPUCL1` (`741–2314 MHz`), `G3D` (`260–546 MHz`), plus `50 ms` display-wake clock restore.
- **Dynamic Scaling & Thermal (`drivers/power/hakios.exynos_cpufreq.c`, `userland/src/thermald.c`):**
  - `cpufreq_gov=1`: `741–2314 MHz` (M2) / `598–1690 MHz` (A53) awake with touch/frame boost and `68 °C` LITTLE / `72 °C` BIG control temps (`hot_cut_mc = 85 °C`); in Doze floors at `455 / 741 MHz` (`0–1%` avg load, `~46.9 °C`) with `1053 / 1248 MHz` headroom on `200 ms` windows for clean background audio.
  - `TMU_TOP` (`0x10080000`) & `TMU_SUB` (`0x10084000`) (`tmu=3`) read 9 calibrated sensors, feeding `G3D`/`MIF` throttling, `thermald`, and `110 °C`/`60 °C` safety cutoff.

---

## 5. I2C/SPI Buses, Input, Haptics & Sensors

- **Exynos 8895 `USI_V1` (`hakios.exynos_hsi2c.c`, `hakios.exynos_spi.c`):** Mode `3` = I2C, `4` = SPI, `0xA` = UART+I2C1. On `usi_mode == 3`, reads wait for `INT_DONE` and post-STOP polls are capped to `10–100 µs` to prevent 100 ms HSI2C stalls.
- **Touch (`hakios.s6sy761.c`, `s6sy761=2`):** Samsung `sec_ts` (`y661_great`) at `0x48` on `hsi2c_23` (`0x108E0000`, `USI03`), powered by `S2MPS17` `LDO34`/`LDO35`, using repeated `START` (`!is_8895`), zero-I2C Doze sleep without `CMD_SENSE_OFF`, and `10 ms` delayed `CMD_BOOT_STATUS` + `CMD_SENSE_ON` wake recovery. Double-tap wake uses `touch_blank=0` in `inject.c`.
- **S Pen (`Wacom W9018`, `spen=3`):** At `0x56` on `hsi2c_10` (`0x10490000`), `PRESS_ON = 0`, 4-round `irq_low()` drain, side button `0x20` mapped to `HAKIOS_BUTTON_HOME`.
- **GPIO Keys (`hakios.exynos_keys.c`, `exynos_keys=2`):** Power (`gpa2-4`), Vol+ (`gpa0-3`), Vol- (`gpa0-4`), Bixby (`gpa0-6` as Home) on ALIVE GPIO `0x164B0000`.
- **Haptics (`max77705_haptic=1`):** `MAX77865` haptic block (`0x66` on `hsi2c_32@10970000`) + `PWM1` (`0x104C0000`, `gpd0-5 TOUT1`) + `S2MPS17` `LDO36` (`0x61`, `VDD_MOTOR_3P3`).
- **Sensor Hub (`hakios.ssp.c`, `shub=6`):** `BCM4774` on `spi_10` (`0x108C0000`, `USI08` mode `4`), `S2MPS17` `LDO38` (`0x63`), `bcm_sensorhub_a1.bin` (`548` records loaded in `2.8 s`, returning early on `rxf[1] == 0` in `ssi_rx()` and sleeping `250 ms` in Doze), feeding CoreMotion (accel, gyro, mag, baro, proximity, light).

---

## 6. Connectivity, Power, Audio & USB

- **Wi-Fi (`hakios.exynos_pcie.c`, `hakios.brcmfmac.c`):** `BCM4361 B0` (`14e4:441f` rev `03`) on `pcie0` (`0x116A0000`), split 3-viewport iATU (`CFG0 0x11BFF000`, `BAR2 0x11800000`, `BAR0 0x11B00000 -> PCI 0x11C00000`), `SPI 345` (`INTID 377`) `INTx`, `wifi_pcie_coherent=1`, `en0` via `IO80211`/`Apple80211`.
- **Bluetooth (`hakios.bcm4361_bt.c`, `bt=7 BT=1`):** `UART_BT` (`0x10830000`, `200 MHz` `CMU_TOP`, `UCON=0x5`), `S2MPS17` `RTCBUF` `0x11` 32 kHz LPO, `bcm4361B0.hcd`, `BlueTool`/`bluetoothd` + A2DP/AVRCP.
- **Battery & PMIC (`hakios.max77705.c`, `max77705=1 max77705_chg=1`):** `MAX77865` on `hsi2c_32` (`0x10970000`, `USI13` mode `0xA`, `GPE5-6/7`), fuel gauge `0x36` (`fg_resistor=1`), charger `0x69` (`1500 mA` input / `2000 mA` CC, `0–45 °C` thermal limit).
- **Audio (`abox=8 max98506=3 cs47l93=6 cs47l93_hp=1 abox_mic=1`):** `ABOX` (`0x13E50000`) UAIF4 -> `MAX98506` (`0x31` on `hsi2c_11@104A0000`) + `CS47L93` (`spi_3@10460000`, `USI01` mode `4`, `LDO32`/`LDO33`, 26 MHz `CLKOUT0 -> FLL1 49.152 MHz`) + `/dev/hakios-mic` + 3.5 mm jack detect.
- **Torch (`torch=3`):** `S2MPB02` (`0x59` on `hsi2c_25@10900000`, `gpc0-2`/`gpc0-1`).
- **USB (`usb_gadget=5 usb_gadget_fs=1 max77705_usbsw=1`):** Exynos 8895 `DWC3` (`0x10C00000`) + `USBCON` (`0x10E00000`) + `MAX77865` MUIC (`0x25`) providing CDC-ACM `usb>` console on host (`COM12`, `1209:0001`).

---

## 7. Userland Overlay (`/redwood`), Services & Open Items

### `/redwood` (`userland/root.apfs`) & `init.c`
- `init` mounts `root.apfs` (`/redwood`), bind-mounts `/redwood/LaunchDaemons` over `/System/Library/LaunchDaemons`, populates `kern.exec_inject` from `/redwood/etc/inject.conf` (`exec_inject_conf[2048]` in `xnu/hakios.patch`; `libhakios.dylib` injects into `backboardd`, `containermanagerd`, `containermanagerd_system`, `fileproviderd`, plus `libhakios.sb.dylib`, `libhakios.media.dylib`, `libhakios.app.dylib`, `libhakios.tweaks.dylib`, `libhakios.bluetool.dylib`, `libhakios.bluetoothd.dylib`, `libhakios-eagl.dylib`), and manages persistent `MobileGestalt` cache invalidation via `/private/var/db/.hakios-*-mg` markers.
- `fileprovider_fixes()` (`inject.c`): hooks `FPDVolume` `-isEligibleForFPFS:` (returns `YES` for `/private/var`) and `-resolveRoleForVolume:` (maps `/private/var` to role `1`) so `fileproviderd` activates `com.apple.FileProvider.LocalStorage` ("On My iPhone") on the persistent HFSX `/private/var` volume; paired with `APFSIOC_SYNC_ROOT_GET_FLAG`, `APFSIOC_SYNC_ROOT_SET_FLAG`, and `APFSIOC_GET_PARENT_SYNCROOT` in `hfs_vnop_ioctl` (`xnu/hfs/hfs.patch`: `bsd/hfs/hfs_fsctl.h`, `bsd/hfs/hfs_readwrite.c`) so `FileProvider.framework`'s `_fpfs_fgetfileattrs` / `LocalStorageFileProvider` enumerates files cleanly on HFSX.
- `installd_fixes()` (`userland/src/inject_tweaks.c`): injects into `installd` via `/redwood/etc/inject.conf` and hooks `-[MICodeSigningVerifier performValidationWithError:]` (synthesizing an ad-hoc `MICodeSigningInfo` carrying `"application-identifier"` on failure so unsigned/local IPAs bypass `0xe800801c`) plus `-[MIExecutableBundle bundleSignatureVersionWithError:]` fallback (`0x20400`).
- `app_trust_hooks()` & `SBApplication` Classic Mode bypass (`userland/src/inject_sb.c`): hooks `FrontBoardServices` inside `SpringBoard` (`FBSApplicationTrustFacade`, `FBSSignatureValidationService`, `FBSLegacySignatureValidationService` `-trustStateForApplication:`, `FBSApplicationInfo -unauthoritativeTrustState` → `8`, and `-isSignatureVersionSupported` → `YES`) so User apps installed under `/private/var/containers/Bundle/Application/` launch, and inside `home_screen_layout()` (`1125 × 2313`, `375 × 771 pt`) hooks `-[SBApplication _bypassesClassicMode]` → `YES` and `-[SBApplication _supportedTypeForClassicModeNone]` → `0x40` fallback so third-party apps render full-screen instead of 16:9 letterboxed Classic Mode.
- `log_http` (`:8080`, paired with `reg_app.m` `-u` unregister support) exposes `/ls`, `/file`, `/ps`, `/xpc`, `/put`, `/rm`, `/reg_app`, `/unreg_app`, `/install_ipa`, and `/twrp`.

### Current Open Items
1. **Camera (`partial`):** `cam_s9=6/7` + `Camera.app` preview pipeline work, currently gated off in default boot-args while live preview pacing is refined.
2. **Video (`mfc=5`):** Exynos 8895 MFC v11 (`0x13CE0000`) passes 6/6 H.264 decode tests, currently gated off in default boot-args to avoid Safari YouTube jitter.
3. **Cellular:** Samsung Shannon 355 CP not started.
