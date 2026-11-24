# AGENTS.md

Operational guide for working on the Samsung Galaxy Note8 (`SM-N950FD`, `greatlte`, Exynos 8895, Mali-G71 MP20) HakiOS / XNU (`xnu-8796.121.2`, iOS 16.5 `20F66`) port.

## Workspace Layout & Sync

- **Primary WSL build tree:** `~/scion-note8`
- **Windows mirror:** `C:\Users\Rafi Saputra\Downloads\note8\scion-kernel-note9\`
  - Edit in the Windows mirror or WSL, and always sync changed files (`drivers/`, `userland/`, `tools/`, `xnu/files/`, `devices/greatlte/`) to `~/scion-note8` before building.
  - Edits to `xnu/files/` headers (e.g. `xnu/files/bsd/sys/hakios.exynos_spi.h`) must also be copied into `~/scion-note8/xnu-src/xnu-8796.121.2/` unless `xnu/apply.sh` is re-run.
- **Packed `BOOT` outputs:** `C:\Users\Rafi Saputra\Downloads\note8\xnu-greatlte-ios.img` and `F:\note8\xnu-greatlte-ios.img`
- **Local reference sources:**
  - `F:\KryptonKernel-N950F-master.zip` (Note8 Exynos 8895 BSP kernel, `cmucal-sfr.c`, `s2mps17`, `max77865_haptic.c`, `bcm_gps_spi.c`, `bbd_patch_file_great_o.h`)
  - `C:\Users\Rafi Saputra\Downloads\note8\dts-ref\` (Note8 DTS/DTSI)
  - `C:\Users\Rafi Saputra\Downloads\note8\Jesvi-iOS-main.zip` (`x1slte` / Exynos 990 HakiOS reference)

## Shell & Toolchain Quirks

- **PowerShell on Windows:** Use `;` instead of `&&`. PowerShell strips inner `"` in `wsl -e ...` arguments—pipe multi-line scripts via `@' ... '@ | python -` or `@' ... '@ | wsl -e python3 -`.
- **Userland build env:** `userland/build.sh` requires `PATH` to include `~/scion-note8/xnu-deps/host/bin` and `/home/irfs/theos/toolchain/linux/iphone/bin` (`ldid`), with `ALONE=1 RC=rc.launchd GL=1 BT=1 DEVICE=greatlte QUIET=1 REST=1` (`DEVICE=greatlte` pulls `devices/greatlte/firmware/` into `root/fw/`).
- **Mesa (`tools/mk-mesa.sh`):** Applies `tools/mesa/*.patch` in alphabetical order (`z-panfrost-xnu-perf.patch` must sort last). Set `AIR=1` to build `libhakiosair.dylib` and `air_run`; `userland/build.sh` skips rebuilding `libhakiosair.dylib` if `NO_AIR=1`.
- **Boot-args limit:** XNU's `BOOT_LINE_LENGTH` is **607 characters**. Trailing `boot-args` past 607 characters are silently truncated.

## Build, Flash & Live Diagnostics

- **Full rebuild & pack:** `wsl -e python3 "/mnt/c/Users/Rafi Saputra/AppData/Local/Temp/opencode/build_all.py"` (or manually: `make greatlte_defconfig && make kernel`, `(cd userland && ./build.sh)`, `./devices/greatlte/mkimage.sh -q -b ...`).
- **Reboot to TWRP remotely:** `GET http://192.168.0.103:8080/twrp` (if screen/network is asleep, send `button lock\n` over `\\.\COM12` first to wake).
- **Flash `BOOT` without wiping `USERDATA` (`/private/var`):**
  ```powershell
  adb wait-for-recovery
  powershell -ExecutionPolicy Bypass -File "C:\Users\Rafi Saputra\Downloads\note8\flash-note8.ps1"
  ```
- **Live debugging:**
  - `\\.\COM12` (Win32 `CreateFileW`): `usb>` console (`help`, `stat`, `sensors`, `bl`, `sysctl`). Note `usb>` `sysctl` returns `EPERM` for sysctls lacking `CTLFLAG_KERN`.
  - `http://192.168.0.103:8080`: `/xpc`, `/ls?dir=...`, `/file?path=...`, `/ps`, `/put?path=...`, `/rm?path=...`, `/reg_app?path=...`, `/unreg_app?path=...`, `/install_ipa?ipa=...`, `/twrp`.
  - `pmsg-ramoops-0` (`0x92004000`, `esslog=2`): preserved across warm PMU reset (`3s` Bixby + Vol Down) and pulled in TWRP via `pull-note8-log.ps1`.

## Exynos 8895 (`greatlte`) Hardware & iOS Gotchas

- **Platform detection in drivers:** Use `PE_parse_boot_arg_str("loader_platform", ...)` (`"greatlte"`) or `/arm-io` `device_type` (`SecureDTLookupEntry`), **not** `PE_get_default("kern.platform", ...)`.
- **Exynos 8895 `USI_V1` vs 9810 `USI_V2`:**
  - `USI_V1` mode values: `3` = I2C (`USI_V1_I2C0_1`), `4` = SPI (`USI_SPI_SINGLE_MODE`), `0xA` = UART+I2C1 (`MAX77865`).
  - `hakios.exynos_hsi2c.c`: On `usi_mode == 3`, `TRANS_STATUS` stays `0x0002000c` after `INT_DONE`; wait for `INT_DONE` on reads too and cap post-STOP poll to `100 µs` (prevents 100 ms / 10 Hz touch stalls). `hakios.s6sy761.c` `chip_read()` must use repeated `START` (`!is_8895`).
- **Display & GPU:**
  - Use `fb_flip=1 fb_rt=1 ca_vbl=1` (`fb_dpp=1` `VGF0` fails with `IDMA_CFG_ERR_IMG_HEIGHT_ROTATION`).
  - `hakios.s6e3ha8.c`: Keep `panel_reset_mode=0` and `panel_restore_all=1` on `is_8895` (skips 9810's unmapped `0x14050000` GPIO reset).
  - `userland/src/eagl.c`: Keep `#define fwidth(x) ((x)*0.0 + 0.02)` for rounded supercircle UI shaders on Mali-G71 Panfrost.
  - `metal=1`: `inject.c` (`keep_metal_from_core_animation()`) keeps `backboardd` on OpenGL ES (`eagl.c`) while apps use `HakiosMetal.bundle` (`hakiosmetal_air.m` + `libhakiosair.dylib`).
- **ADT & Persistent `MobileGestalt` Cache:**
  - `devices/greatlte/shim/mkadt_dreamlte.py` injects `/product/camera` (`flash = u32(1)`) and `/product/haptics` (`closed-loop = u32(1)`, `supports-3rd-party-haptics = u32(1)`).
  - Because `/private/var` (`var_hfs=ufs_USERDATA_data`) is persistent, new ADT hardware capabilities require unlinking `/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist` once (handled by marker files in `userland/src/init.c`).
- **PMIC (`S2MPS17` over SPEEDY `0x15B50000`):** `devices/greatlte/shim/pmic.c` powers `LDO34`/`LDO35` (touch), `LDO36` (`0x61`, `VDD_MOTOR_3P3` haptic), and `LDO38` (`0x63`, `vdd_mcu_1p8` sensorhub).
- **CPU/GPU DVFS & Thermal:** `ACPM8895` (`hakios.mali.c`) runs `cl0` at `1.69 GHz`, `cl1` at `1.794 GHz` (safe 4-core ceiling; `2.314 GHz` panics across 4 M2s), and `G3D` at `546 MHz` with `tmu=3` (`TMU_TOP @ 0x10080000`, `TMU_SUB @ 0x10084000`) per-domain throttling.
- **IPA Sideloading, App Trust & `1125 x 2313` Full-Screen UI:**
  - `userland/src/inject_tweaks.c` (`installd_fixes()`): injects into `installd` (`/redwood/etc/inject.conf`) so unsigned/ad-hoc IPAs pass `MICodeSigningVerifier` without `0xe800801c`.
  - `userland/src/inject_sb.c` (`app_trust_hooks()` & `home_screen_layout()`): hooks `FrontBoardServices` (`FBSApplicationTrustFacade` / `FBSSignatureValidationService` / `FBSApplicationInfo`) so User apps under `/private/var/containers/Bundle/Application/` launch, and bypasses `SBApplication` Classic Mode (`_bypassesClassicMode`, `_supportedTypeForClassicModeNone`) on `1125 x 2313` (`375 x 771 pt`) so third-party apps render full-screen instead of 16:9 letterboxed.
