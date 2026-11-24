# Galaxy Note8 (`greatlte`, Exynos 8895) HakiOS / XNU Handover

**Date:** 2026-11-24  
**Target:** Samsung Galaxy Note8 (`SM-N950FD`, `greatlte`, Exynos 8895, Mali-G71 MP20, 6 GiB RAM, iOS 16.5 `20F66`)  
**Status (`tools/hakios-device.py list`):** `[16 works, 1 partial, 1 missing]` (`camera` partial: kernel `cam_s9=6/7` + `Camera.app` UI/preview pipeline up, live preview pacing/responsiveness still rough; `cellular` missing)

---

## 1. Current Images & Backups

- **Active build & flashed image (`BOOT`):**
  - `C:\Users\Rafi Saputra\Downloads\note8\xnu-greatlte-ios.img` (also copied to `F:\note8\xnu-greatlte-ios.img`)
  - Size: `31,893,520` bytes, `sha256=03a522c7be04705200f5547a1a6efa7202f39867f81400b1c392c284e7d4dedb`
  - **Active `SYSTEM` (`ufs_SYSTEM`, `system.apfs`):** `sha256=a1cb1aa3610bc2e534c2594cc5ed198488c511e691d7cf7b719d469664f3775d` (adds `LocalStorageFileProvider` and 4 `DocumentManagerUICore` `.appex` executables in `sysimage/select-system.py` `KEEP_FRAMEWORK_EXEC`, plus rebuilt persistent `LaunchServices` database so `com.apple.FileProvider.LocalStorage` and `SaveToFiles` are registered).
  - Includes: Panfrost disk cache/retain/lazy-heap/constbuf-clamp, `libhakiosair.dylib` + `HakiosMetal.bundle` (`metal=1`, `RWM_SLOW_DRAW_US` default `0`), `libhakios-eagl.dylib`, `tmu=3` + **`cpufreq_gov=1`** dynamic CPU DVFS (`81 °C` LITTLE / `84 °C` BIG control temps, `949 MHz` LITTLE floor, `hot_cut_mc = 87 °C`, `75/82/88 °C` G3D/MIF thresholds), `thermald` thresholds raised (`82/90/98/105 °C`), `50 ms` `ACPM8895` display-wake clock restore (`hakios.mali.c`), `torch=3`, `max77705_haptic=1` + `LDO36`, `fb_flip=1 fb_rt=1 fb_filter=0 ca_vbl=1` (`@3x`, single-pass scaling without 40 ms settled re-draw), **`s6sy761` auto-recovery** (`CMD_SENSE_ON` on I2C error & power-button press `hakios_s6sy761_wake()`), **`w9018` S Pen** (`PRESS_ON = 0`, 4-round `irq_low()` drain, side button `0x20` → `HAKIOS_BUTTON_HOME`), `hakios.exynos_hsi2c.c` `10 µs` `usi_mode == 3` post-`INT_DONE` spin, `hakios.usbnet.c` (`usb_ecm=1` gated off to keep `COM12` single-function), `shub=6` (`BCM4774` sensor hub, `hub says:` capped at 5 lines), `apple80211` ioctl spam capped at 64 lines, `cam_s9=7` gated off for daily usability, clean `greatloader` startup (no `display_probe` shift, no early-boot debug squares), `keep_metal_from_springboard()` in `inject_sb.c`, **`Files` app "On My iPhone" (`LocalStorageFileProvider` working via `fileprovider_fixes()` in `inject.c`, `exec_inject_conf[2048]` in `xnu/hakios.patch`, and `APFSIOC_SYNC_ROOT_GET_FLAG`/`APFSIOC_SYNC_ROOT_SET_FLAG`/`APFSIOC_GET_PARENT_SYNCROOT` in `xnu/hfs/hfs.patch` `hfs_vnop_ioctl`)**, **`installd` unsigned/ad-hoc IPA support** (`installd_fixes()` in `inject_tweaks.c`), **SpringBoard user-app launch trust & `1125 x 2313` full-screen Classic Mode bypass** (`app_trust_hooks()` & `home_screen_layout()` in `inject_sb.c`), **`log_http` remote app management** (`/unreg_app`, `/rm`, `/install_ipa` + `reg_app -u`), and `greatloader` (`HakiosControl.app`) with `Restart` (`INFORM3=0x12345670` normal PMU `SWRESET`) and `Test Audio Tone` removed.
- **Verified backups in `C:\Users\Rafi Saputra\Downloads\note8\`:**
  - `xnu-greatlte-ios.backup-haptic-torch-tmu-metal.img` (`sha256=0DED32CBA6082FC92D3F21EBB1F5DF494A5DB6A022487B155CDD975D338FF1A9`) — current working haptic + torch + TMU + Metal + EAGL + usbnet build.
  - `xnu-greatlte-ios.backup-torch-tmu-metal.img` (`sha256=46165803661BC89EB5CF528BD8BF3CE809B3AA91B5A0F681212ACBCC1358E496`) — clean torch + TMU + Metal build.
  - `xnu-greatlte-ios.backup-airplay.img` (`sha256=4663A269DA23113A3C7F82D7C7055DB229D33165446FAD1DD460F898C02C48EC`) — pre-`Jesvi-iOS-main` AirPlay/DT2W/HSI2C baseline.

---

## 2. Implemented & Verified Work

### A. Mesa 25.0.7 / Panfrost & Metal on Mali-G71 MP20 (from `Jesvi-iOS-main.zip`)
- **`tools/mesa/panfrost-disk-cache-darwin.patch` + `tools/mk-mesa.sh` + `userland/src/init.c`:**
  - Keys Panfrost shader cache by Mach-O `LC_UUID` instead of ELF `build-id`; `init.c` creates `/private/var/db/hakios-metal-cache` (`01777`). Verified live: `/private/var/db/hakios-metal-cache/501/mesa_shader_cache_db` populated (`index` + `part0..part49`).
- **`tools/mesa/panfrost-retain.patch`:** Extends Panfrost BO cache retention from `2s` → `30s` (`64 MB` budget).
- **`tools/mesa/panfrost-lazy-heap.patch`:** Defers the `128 MB` Bifrost (`dev->arch < 10`) tiler heap BO until first draw (`32 MB` default); `tools/mesa/z-panfrost-xnu-perf.patch` adjusted to apply cleanly after it. Verified GPU VA dropped to `56 MB` across 6 clients.
- **`tools/mesa/panfrost-constbuf-clamp.patch`:** Clamps out-of-bounds/NULL `cb->user_buffer` pushed constant reads to `0` in `panfrost_emit_const_buf` and guards null-texture `pandecode`.
- **`tools/mesa/air/*` + `userland/src/{hakiosmetal_air.m,hakiosdrawable.m,hakios.drawable.h,metal_argument_indices.h,m2m.h}` + `drivers/gpu/hakios.mali.cpp`:**
  - Updated AIR frontend and Metal driver for Panfrost (`HakiosMali`, `libhakiosair.dylib` with 44 `rwa_*` functions, `planeOffset[2]`/`planeRowBytes[2]` in `struct mali_surface`).
  - `userland/build.sh` builds `HakiosMetal.bundle` from `hakiosmetal_air.m` + `hakiosdrawable.m` (`NO_AIR=1` removed from `build_all.py`).
  - Verified on Note8 (`metal=1`): `HakiosTriangle.app` rendered orange/blue triangle with `0` pixel mismatches out of `289,125` pixels; `hakios-gl` compositor stays on OpenGL ES via `keep_metal_from_core_animation()` (`9.33 ms/frame` avg, `6.25–6.44 ms` idle).
  - **App Library folder blur fix:** `userland/src/inject_sb.c` (`keep_metal_from_springboard()`, opt-out via `sb_mtl=1`) hides `HakiosMetalDevice` from `SpringBoard` (`-newTextureLayoutWithDescriptor:` was returning `nil`, turning App Library folder backgrounds gray) while keeping `metal=1` active for apps.
  - **Clean boot splash:** Disabled `display_probe()` in `devices/greatlte/shim/loader.c` (removes the 2.5s `+800`-line DECON framebuffer shift/static on `greatloader` startup) and removed the `48x48` green/blue squares in `~/scion-note8/xnu-src/xnu-8796.121.2/osfmk/arm64/start.s` and `20x20` cyan/yellow checkpoint squares in `~/scion-note8/xnu-src/xnu-8796.121.2/osfmk/arm64/loader_return.c`.
  - **`usb_ecm=1` note (Windows):** Enabling `usb_ecm=1` switches USB to a composite device (`VID_1209&PID_0002`, moving `usb>` serial from `COM12` to `COM13`) and exposes a `network` CDC-ECM interface (`MI_02`) which Windows lacks an inbox driver for (`Error` in Device Manager); macOS/Linux hosts bind CDC-ECM natively.

### B. 3rd-Party OpenGL ES Apps/Games (`libhakios-eagl.dylib`)
- **`userland/src/eagl_app.m` + `userland/build.sh`:**
  - Ported from `Jesvi-iOS-main/userland/src/eagl_app.m` (`EAGL_APPS`, default `AngryBirdsSpace Leos_fortune`). Packed (`225,528` bytes) in `/redwood/lib/libhakios-eagl.dylib`. Not yet tested with a 3rd-party game IPA.

### C. Exynos 8895 TMU & Active Thermal Throttling (`tmu=3`)
- **`drivers/power/hakios.exynos_tmu.c`:**
  - Fixed platform detection (`PE_parse_boot_arg_str("loader_platform", ...)` for `"greatlte"`).
  - Mapped `TMU_TOP @ 0x10080000` (`big` mask `0x3d`, `little` mask `0x02`) and `TMU_SUB @ 0x10084000` (`g3d` mask `0x01`, `isp` mask `0x06`). All 9 sensors read live (`~46–76 °C`) with `110 °C` SoC / `60 °C` battery safety cutoff.
- **`drivers/gpu/hakios.mali.c`:**
  - Added per-domain ACPM CPU throttling alongside `mali_gov` (G3D): `cl1` (M2 big cores) caps `1794 → 1248 MHz` at `80 °C` (recovers `72 °C`); `cl0` (A53 little cores) caps `1690 → 1248 MHz` at `78 °C` (recovers `70 °C`).
- **`userland/src/thermald.c`:** Falls back to `kern.hakios.thermal_max_mc` so `com.apple.system.thermalpressurelevel` updates live (`nominal` / `moderate` verified).

### D. `S2MPB02` Flashlight (`torch=3`) & `MAX77865` Haptic (`max77705_haptic=1`)
- **`drivers/camera/hakios.s2mpb02_torch.c`:** Added `greatlte` (`hsi2c_25@10900000`, `USI10_0` `0x10821020` mode `3`, `CMU_PERIC1` gates `0x20B4`/`0x20B8` mux `0x0260`, `gpe3-4/5`, `torch1` `gpc0-2`, `flash1` `gpc0-1`, repeated `START` in `get()`).
- **`drivers/power/hakios.max77705.c`:** Added `greatlte` `PWM1 @ 0x104C0000`, `gpd0-5` (`0x104D0000` `TOUT1`), `48828 ns` period / `41503 ns` max duty.
- **`devices/greatlte/shim/pmic.c`:** Enabled `S2MPS17 LDO36` (`0x61`, `VDD_MOTOR_3P3` `3.3 V`).
- **`devices/greatlte/shim/mkadt_dreamlte.py` + `userland/src/init.c`:** Added `/product/camera/flash = u32(1)` and `/product/haptics` (`closed-loop = u32(1)`, `supports-3rd-party-haptics = u32(1)`), plus one-time `MobileGestalt` cache invalidation markers (`.hakios-torch-mg`, `.hakios-haptic-mg`).
- **Both Control Center/Lock Screen Flashlight and physical haptic vibration are verified working on device.**

### E. USB CDC-ECM Ethernet (`usb_ecm=1`)
- **`drivers/core/{hakios.usbnet.c,hakios.dwc3.c,hakios.usb_acm.h,conf}` + `drivers/map`:**
  - Ported `redwood_usbnet.c` (`en1` `10.77.0.2/24` + inline DHCP `10.77.0.1`) and CDC-ECM endpoints (`PEP_ECM_OUT/IN/NOTIFY`). Compiled cleanly; gated off unless `usb_ecm=1` is added to `boot-args` (note 607-char `BOOT_LINE_LENGTH` limit—keep `boot-args` under 607 chars).

---

### F. `BCM4774` Sensor Hub (`Phase 3A`, `shub=6`)
- **`drivers/input/hakios.ssp.c` + `drivers/core/hakios.exynos_spi.c` + `xnu/files/bsd/sys/hakios.exynos_spi.h` + `devices/greatlte/shim/pmic.c` + `devices/greatlte/firmware/sensorhub/bcm_sensorhub_a1.bin`:**
  - Decoded `548` pure binary `0xF1` write records (`501,848` bytes) from `bbd_patch_file_great_o.h` into `bcm_sensorhub_a1.bin` (`PatchAddress=0x00800001`).
  - Fixed `gpa2` (`0x40`) / `gpa3` (`0x60`) offsets in `pinctrl@164B0000`, `BCM4774` half-duplex 1-byte-length SSI (`0x00` write / `0x20` read), `USI08` Q-channel (`0x3054`), `gpe2` 2-bit PUD, and `greatlte` sensor formation (`acc=3`, `gyro=3`, `mag=6`).
  - **Verified live on device (`COM12`):** `ASIC 004774a0, ROM 00036a07`, `548` patch records loaded in `18.3 s`, `WHOAMI 0x55`, `found 00000003ff07f6bf`, `0 SPI errors`, `0 bad` frames, streaming `accelerometer`, `gyroscope`, `magnetometer`, `barometer`, `proximity`, and `light` + CoreMotion orientation (`faceUp (5)`).

### G. Front Camera (`S5K3H1`, `Phase 3B`, `cam_s9=6/7`) — Partial
- **`drivers/camera/hakios.exynos_camera.c`:**
  - Fixed `VC1..3` disable stride on `is_8895` (`vc * 0x100u`: `0x1100, 0x1200, 0x1300`) so `VC2` embedded data (`ADDR=0`) no longer stalls `CSIS_DMA`; defaulted `prl = 1` on `is_8895`, cleared `SysMMU_CAM0 MMU_CFG = 0`, set `CDMA_CLK_CTRL = 1`.
  - Fixed `frame_wait()` `last_act_ptr` / `last_returned_ptr` fallback so `stream_loop()` (`cam_s9=7`) stays alive at `30.00 fps` (`0` lost, `0` FIFO errors) even after `DMA_FRM_END0` stops latching on `VCMN_INT_SRC`.
  - **Verified kernel capture:** `cam_s9=6` `camshot 1` and `cam_s9=7` `camshot 1` both capture crisp, properly exposed `1632x1224` RAW10 → RGB frames (`R 83 G 194 B 117` / clean `camshot_live.png`).
- **`devices/greatlte/shim/mkadt_dreamlte.py` + `userland/src/init.c`:**
  - Added `/arm-io/isp` (`camera-rear = 1`) and `.hakios-camera-mg` one-time `MobileGestalt` cache invalidation so `Camera.app` appears on the Home Screen and opens.
- **`xnu/files/iokit/Kernel/MiniIOSurface.cpp` + `userland/src/eagl.c` + `userland/src/log_http.c`:**
  - Added `/media.log` HTTP route in `log_http.c`.
  - Fixed `MiniIOSurface.cpp` `lockCommon()` so `sh->seed` only increments on `trapUnlock` (not `trapLock`), eliminating mid-write `420f` surface reads.
  - Updated `eagl.c` (`surface_to_texture()`) to tightly pack planar `420f` (`GL_R8` `1128x1504` / `GL_RG8` `564x752`, `GL_UNPACK_ROW_LENGTH = 0`) into a reusable `pack_buf` with seed-change retry, eliminating purple `UV` tile corruption and vertical seams (`panel6.png` verified clean with AF/AE tap box).
- **Remaining camera gap:**
  - `mediaserverd` `PrimaryScaler` runs at `~13.4–15 fps` (`~42 ms` CPU debayer/scale/rotate) while `backboardd` + `MiniIOMobileFramebuffer` (`fb_flip=1`) takes `~11.7 ms` GL + `~15.8 ms` display copy (`~50%` late VSYNC swaps), and the user reports the `Camera.app` live preview still feels jumpy/stuck on device despite `mediaserverd`/`exynos_camera` advancing. Rear camera (`S5K2L2` / `IMX333`) is not yet brought up.

### H. Thermal Tuning (`drivers/power/hakios.exynos_cpufreq.c`, `drivers/gpu/hakios.mali.c`)
- Lowered `greatlte` `lit` awake floor `1053000 → 598000` kHz, lowered thermal control points to `65/70 °C` (`hot_cut_mc = 85000`), and added `ACPM8895` 1 Hz Doze/thermal scaling for `G3D` (`546/455/385/260 MHz`) and `MIF` (`1794/1540/1352/1014 MHz`). Verified live on `COM12`.

### I. Filza/`installd` IPA Sideloading, SpringBoard Trust & Full-Screen `1125×2313` Apps
- **`userland/src/inject_tweaks.c` (`installd_fixes()`):** Runs inside `installd` (`/redwood/etc/inject.conf`), hooking `-[MICodeSigningVerifier performValidationWithError:]` to synthesize an ad-hoc `MICodeSigningInfo` carrying `"application-identifier"` on failure (resolving `0xe800801c` on unsigned/local IPAs even when `MIDaemonConfiguration` reports `codeSigningEnforcementIsDisabled == YES`), plus `-[MIExecutableBundle bundleSignatureVersionWithError:]` fallback to `0x20400`.
- **`userland/src/inject_sb.c` (`app_trust_hooks()`):** Hooks `FrontBoardServices` inside `SpringBoard` (`FBSApplicationTrustFacade`, `FBSSignatureValidationService`, `FBSLegacySignatureValidationService` `-trustStateForApplication:`, `FBSApplicationInfo -unauthoritativeTrustState` → `8`, and `-isSignatureVersionSupported` → `YES`) so User apps (`type >= 2`) installed under `/private/var/containers/Bundle/Application/` launch cleanly (`COM12`: `facade=ok sigsvc=ok legacy=ok unauth=ok sigver=ok`).
- **`userland/src/inject_sb.c` (`home_screen_layout()` Classic Mode fix):** On `1125 × 2313` (`375 × 771` pt @ `3x`), hooks `-[SBApplication _bypassesClassicMode]` (`0x1c4aa8de8` → `YES`) and `-[SBApplication _supportedTypeForClassicModeNone]` (`0x1c4aa85a0` → `0x40` iPhone X fallback when `0`) so third-party User apps render full-screen instead of 16:9 letterboxed Classic Mode (`375 × 667`) caused by `375 × 771` missing from Apple's hardcoded size table (`0x19155ff30`) (`COM12`: `bypass=ok supportedType=ok`).
- **`userland/src/log_http.c` & `userland/src/reg_app.m`:** Added `-u` (`unregisterApplication:`) to `reg_app.m`, plus `/unreg_app?path=...`, `/rm?path=...` (scoped to subpaths inside `/private/var/`), and `/install_ipa?ipa=...` (on-device `unzip` + `rename` + `reg_app`) to `log_http` (`:8080`).
- **Verified live on Note8:** Installed `YTKACE_1.1.9_YouTube_iOS16_21.33.6.ipa` via Filza/`installd` into `/private/var/containers/Bundle/Application/33628531-113D-4EC2-AEEA-67405C235406/YouTube.app`, launched full-screen at `1125 × 2313`, and confirmed sustained video playback (with YTKACE HLS / Playback Fix enabled to avoid YouTube's server-side SABR/PoToken ~20 s cutoff).

---

## 4. Remaining Roadmap

1. **Camera (`Phase 3B` finish / optional later):** Diagnose why `Camera.app` live preview feels stuck/jumpy despite `30 fps` kernel + `13.4 fps` `mediaserverd` + `44 fps` `backboardd` (e.g., `CAImageQueue` pacing or `fb_flip` latency), and optionally bring up the rear camera (`S5K2L2`/`IMX333`).
2. **`Phase 3C` (`cellular`):** Samsung Shannon 355 CP baseband bring-up.
3. **Optional polish:** Test `usb_ecm=1` (staying ≤ 607 `boot-args` chars) and `libhakios-eagl.dylib` with an OpenGL ES game; optionally hide `HakiosMetalDevice` from `SpringBoard` to restore App Library folder blur.
