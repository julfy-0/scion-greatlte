# AGENTS.md

Operational guide for working on the Samsung Galaxy Note8 (`SM-N950FD`, `greatlte`, Exynos 8895, Mali-G71 MP20) HakiOS / XNU (`xnu-8796.121.2`, iOS 16.5 `20F66`) port.

## Workspace Layout & Sync

- **Primary build tree:** a Linux (or WSL) checkout; `~/scion-note8` is the author's.
- **Windows mirror:** the same tree, copied or mounted (e.g. `/mnt/x/scion-greatlte-main`).
  - Edit in either place, and always sync changed files (`drivers/`, `userland/`, `tools/`, `xnu/files/`, `devices/greatlte/`) to the Linux tree before building.
  - Edits to `xnu/files/` headers (e.g. `xnu/files/bsd/sys/hakios.exynos_spi.h`) must also be copied into `xnu-src/xnu-8796.121.2/` unless `xnu/apply.sh` is re-run.
- **Packed `BOOT` outputs:** `<your Downloads>/note8/xnu-greatlte-ios.img`
- **Local reference sources (not part of the tree):**
  - the Note8 Exynos 8895 BSP kernel (Samsung's source release: `cmucal-sfr.c`, `s2mps17`, `max77865_haptic.c`, `bcm_gps_spi.c`, `bbd_patch_file_great_o.h`)
  - the Note8 DTS/DTSI
  - the `Jesvi-iOS-main` tree (`x1slte` / Exynos 990 HakiOS reference)

## Shell & Toolchain Quirks

- **PowerShell on Windows:** Use `;` instead of `&&`. PowerShell strips inner `"` in `wsl -e ...` arguments—pipe multi-line scripts via `@' ... '@ | python -` or `@' ... '@ | wsl -e python3 -`.
- **Userland build env:** `userland/build.sh` requires `PATH` to include `xnu-deps/host/bin` and theos' Linux iOS toolchain (`$THEOS/toolchain/linux/iphone/bin`, for `ldid`), with `ALONE=1 RC=rc.launchd GL=1 BT=1 DEVICE=greatlte QUIET=1 REST=1` (`DEVICE=greatlte` pulls `devices/greatlte/firmware/` into `root/fw/`).
- **Mesa (`tools/mk-mesa.sh`):** Applies `tools/mesa/*.patch` in alphabetical order (`z-panfrost-xnu-perf.patch` must sort last). Set `AIR=1` to build `libhakiosair.dylib` and `air_run`; `userland/build.sh` skips rebuilding `libhakiosair.dylib` if `NO_AIR=1`.
- **Boot-args limit:** XNU's `BOOT_LINE_LENGTH` is **607 characters**. Trailing `boot-args` past 607 characters are silently truncated.
- **CRITICAL — firmware after every userland build:** `userland/build.sh` **resets `root/fw/` to only `bcm_sensorhub_a1.bin` + `mfc_fw.bin`**. Before `mkapfs.py` and `mkimage.sh`, copy all 7 blobs into `userland/root/fw/` (from `/root/work/camroot/fw/`: `bcm4361B0.hcd`, `brcmfmac4361b0-pcie.{bin,txt,clm_blob}`, `mac.info`, plus the 2 above). Without them WiFi/BT fail (`brcmfmac4361b0-pcie.bin: not there`, `bt: no patch`). Verify `apfs-tool ls <root.apfs> /fw` shows 7 entries.
- **Windows screenshots:** `tools/usb-shot.py` imports Unix-only `termios`; on Windows use `python tools/usb-shot-win.py -p COM12 -n 4 -o gd.png` (pyserial). COM12 `shot` works even without WiFi. Screenshot PNGs can be viewed directly with the `read` tool (image input is available).

## Build, Flash & Live Diagnostics

- **Full rebuild & pack:** `make greatlte_defconfig && make kernel`, `(cd userland && ./build.sh)`, then `./devices/greatlte/mkimage.sh -q -b ...` (no boot arguments: the `.config` carries them).
- **Reboot to TWRP remotely:** `GET http://192.168.0.103:8080/twrp` (if screen/network is asleep, send `button lock\n` over `\\.\COM12` first to wake).
- **Flash `BOOT` without wiping `USERDATA` (`/private/var`):**
  ```powershell
  adb wait-for-recovery
  powershell -ExecutionPolicy Bypass -File "docs\note8\flash-note8.ps1" -ImgPath "<your Downloads>\note8\xnu-greatlte-ios.img"
  ```
- **Live debugging:**
  - `\\.\COM12` (Win32 `CreateFileW`): `usb>` console (`help`, `stat`, `sensors`, `bl`, `sysctl`). Note `usb>` `sysctl` returns `EPERM` for sysctls lacking `CTLFLAG_KERN`.
  - `http://192.168.0.103:8080` (or the current `en0` address, e.g. `192.168.1.5`): `/xpc`, `/ls?dir=...`, `/file?path=...`, `/ps`, `/put?path=...` (POST), `/rm?path=...` and `/reg_app?path=...` / `/unreg_app?path=...` (paths under `/private/var/`), `/install_ipa?ipa=...`, `/twrp`, `/net_stat`, `/diag`, `/ml3`, `/lockdown.log`, `/usb`, `/wifi.log`, `/bt.log`. This is a **root HTTP shell** — the reliable way to inspect/remove on-device files; COM12 `usb>` is not a shell (fixed commands only).
  - **`kern.exec_inject`** (`xnu/hakios.patch`, `exec_inject_conf[2048]`, `CTLFLAG_RW` `SYSCTL_STRING`): seeded once by `init` from `/etc/inject.conf`, read at every `exec` to add `DYLD_INSERT_LIBRARIES`. A root app can change it at runtime; greatloader's "OpenGL ES injection…" picker toggles `libhakios-eagl.dylib` per app executable name. Relaunch the target app after changing it; respring via greatloader.
  - `pmsg-ramoops-0` (`0x92004000`, `esslog=2`): preserved across warm PMU reset (`3s` Bixby + Vol Down) and pulled in TWRP via `pull-note8-log.ps1`.

## Exynos 8895 (`greatlte`) Hardware & iOS Gotchas

- **Platform detection in drivers:** Use `PE_parse_boot_arg_str("loader_platform", ...)` (`"greatlte"`) or `/arm-io` `device_type` (`SecureDTLookupEntry`), **not** `PE_get_default("kern.platform", ...)`.
- **Exynos 8895 `USI_V1` vs 9810 `USI_V2`:**
  - `USI_V1` mode values: `3` = I2C (`USI_V1_I2C0_1`), `4` = SPI (`USI_SPI_SINGLE_MODE`), `0xA` = UART+I2C1 (`MAX77865`).
  - `hakios.exynos_hsi2c.c`: On `usi_mode == 3`, `TRANS_STATUS` stays `0x0002000c` after `INT_DONE`; wait for `INT_DONE` on reads too and cap post-STOP poll to `100 µs` (prevents 100 ms / 10 Hz touch stalls). `hakios.s6sy761.c` `chip_read()` must use repeated `START` (`!is_8895`).
- **Display & GPU:**
  - Use `fb_flip=1 fb_rt=1 fb_filter=0 ca_vbl=1`; VGF0 zero-copy scaling is on with `fb_dpp=1 fb_zc=1 fb_ca_hz=120` (`WIN0`, 56 fps scroll, `9 µs` driver time). Enabling VGF0 without `WIN_PIXEL_COUNT`/the `WIN5` restore hits `IDMA_CFG_ERR_IMG_HEIGHT_ROTATION` (`0x10`) and freezes scan-out.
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

## iOSOnAnd tracker

This port's per-phone status is on the iOSOnAnd tracker (https://hackios.appaiproxy.com/device/note8), repo `olivia-hye/scion-greatlte`, phone `note8`.
Follow the `iosonand-tracker` skill (`.claude/skills/iosonand-tracker/SKILL.md`; latest at https://hackios.appaiproxy.com/SKILL.md):
- keep `cli.mjs` outside the repo (`~/.local/share/iosonand/cli.mjs`) and read/verify its sha256 before running;
- ask the user once how tracker updates and release posts should go (`auto`, `ask`, `off` in `~/.config/iosonand/agent-prefs.json`) and update after a phone boot or release as they chose;
- always ask and show the file and caption before uploading any image or video (`--photo`, `media-upload`, `update` with files), even when updates are set to `auto`;
- never include personal data, vendor files or keys, and only claim what a log, capture or pushed doc shows.
