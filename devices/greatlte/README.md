# Samsung Galaxy Note8 (`greatlte`, SM-N950FD, Exynos 8895)

HakiOS / XNU (`xnu-8796.121.2`, iOS 16.5 `20F66`) on the Samsung Galaxy Note8 (`SM-N950FD`, `greatlte`, Exynos 8895, Mali-G71 MP20, 6 GB LPDDR4X RAM) booted directly from S-Boot via `greatloader` (`shim/loader.c`).

## State (Device-Verified, 19-29 November 2026)

`tools/hakios-device.py list` -> **`[17 works, 0 partial, 1 missing]`** (`device.conf`, `porting.toml`, `board.toml`; see also `../../docs/note8/HANDOVER.md` and `../../docs/note8/LLD.md`):

- **CPU & ACPM DVFS (`works`):** all 8 cores online (`small_cores_after=0`: 4x Cortex-A53 @ `1.69 GHz` + 4x Exynos M2 @ `1.794 GHz` 4-core ceiling), `exynos8895_acpm_dvfs.fw` loaded into ACPM SRAM (`0x16500000`, `pid=3 base=0x3800`, ch `0`, `ACPM_VCLK_TYPE = 0x0B040000`) boosting `MIF` (`1.794 GHz`) and `INT` (`667 MHz`), plus `cpufreq_gov=1` dynamic scaling (`650-1794 MHz` M2, `949-1690 MHz` A53, `81 °C` LITTLE / `84 °C` BIG control temps, `hot_cut_mc = 87 °C`).
- **Memory (`works`):** ~3.97 GiB high-bank DRAM (`0x880000000-0x97FFFFFFF` via `hakios-extra-ram`, reserving `0x8F0000000-0x8F2000000` for `UFS_PROBE_DMA` and `PRAM`).
- **GPU & Metal (`works`):** Mali-G71 MP20 (`0x13900000`, `GPU_ID=0x60a00001` aliased to `0x6000` for Mesa 25.0.7 Panfrost, `546 MHz` via ACPM DVFS, `mali=9 gpu=1`), rounded supercircle UI (`fwidth` derivative workaround + Panfrost GPU mirror blit in `userland/src/eagl.c`), `SUBMIT_BATCH` + shared completion page + pooled syncobjs + `xnu_idle_seq` + seed-tracked D-cache clean + client-wrapped IOSurface zero-copy (`11–15 ms` Home swipes), `metal=1` (`HakiosMetal.bundle` + `libhakiosair.dylib` for apps while `backboardd`/`SpringBoard` stay on OpenGL ES), Panfrost shader disk cache (`/private/var/db/hakios-metal-cache`), and `artwork-display-gamut = "sRGB"` in `shim/mkadt_dreamlte.py` so Safari / WebKit renders 8-bit `BGRA` tiles instead of black 10-bit `P3` tiles.
- **Display & Panel (`works`):** S6E3HA6 `1440x2960` AMOLED on `DSIM0` (`0x12870000`) and `DECON0` (`0x12860000`), hardware page-flipping on `G0` (`fb_flip=1 fb_rt=1 fb_filter=0 ca_vbl=1`), Control Center brightness slider via AOR, flicker-free sleep/wake (`panel=1 panel_blank=1 brightness_bridge=2 touch_blank=0`, `panel_reset_mode=0` + `panel_restore_all=1` on Exynos 8895, event-driven `hasBlankedScreen`), double-tap-only wake (`userland/src/inject.c`), and full-screen `1125x2313` (`375x771` pt) third-party user apps (`SBApplication` Classic Mode hooks in `userland/src/inject_sb.c`).
- **Touch, S Pen & Keys (`works`):** Samsung `sec_ts` (`y661_great`, `0x48` on `hsi2c_23@108E0000`, `s6sy761=2` with USI_V1 repeated START + post-`INT_DONE` stop cap + automatic `CMD_SENSE_ON` recovery on I2C error and power-button wake), Wacom W9018 S Pen (`0x56` on `hsi2c_10@10490000`, `spen=3`), GPIO keys (`exynos_keys=2`: Power `gpa2-4`, Vol Up `gpa0-3`, Vol Down `gpa0-4`, Bixby `gpa0-6` as Home + 3s Bixby+VolDown warm PMU `SWRESET` to TWRP preserving `pmsg-ramoops-0` at `0x92004000`).
- **Storage (`works`):** native Exynos 8895 UFS driver (`0x11120000`, `ufs_native=4 ufs_native_soc=exynos8895 ufs_native_write=USERDATA ufs_write=1 system_apfs=ufs_SYSTEM var_hfs=ufs_USERDATA_data`) with persistent 51.8 GiB HFSX `/private/var`; `sysimage/select-system.py` includes `LocalStorageFileProvider` and `DocumentManagerUICore` `.appex`es, `fileprovider_fixes()` in `userland/src/inject.c` (`exec_inject_conf[2048]` in `xnu/hakios.patch`) marks `/private/var` eligible/home role for `fileproviderd`, and `xnu/hfs/hfs.patch` implements `APFSIOC_SYNC_ROOT_GET_FLAG`, `APFSIOC_SYNC_ROOT_SET_FLAG`, and `APFSIOC_GET_PARENT_SYNCROOT` in `hfs_vnop_ioctl` so Files app **On My iPhone** (`com.apple.FileProvider.LocalStorage`) enables and enumerates files cleanly on HFSX.
- **Video (`works`):** Exynos 8895 MFC v11 (`0x13CE0000`, `mfc=5 mfc_zc=1 mfc_irq=1`) passes 6/6 H.264 test frames; currently gated off in default boot-args while debugging Safari YouTube jitter.
- **Battery & Fast Charging (`works`):** Maxim `MAX77865` on `hsi2c_32@10970000` (`USI13` `0x1082102C` mode `0xA`, `GPE5-6/7` `0x109800C0`): fuel gauge (`0x36`, `fg_resistor=1` -> `156.25 uA/LSB`, `0.5 mAh/LSB`, `FG_TEMP 0x08`) and 7.5-10 W charger tuning (`0x69`, `1500 mA` input / `2000 mA` CC within `0-45 C`, `max77705=1 max77705_chg=1`).
- **Audio (`works`):** Exynos 8895 `ABOX` (`0x13E50000`, `UAIF4`) -> Maxim `MAX98506` speaker amp (`0x31` on `hsi2c_11@104A0000`, `abox=8 max98506=3`), `CS47L93` codec (`spi_3@10460000`, `cs47l93=6 cs47l93_hp=1 abox_mic=1`), Bluetooth A2DP/AVRCP, and AirPlay `_raop._tcp`.
- **Wi-Fi (`works`):** Broadcom `BCM4361 B0` (`14e4:441f` rev `03`, SEMCO `82 33`, `nvram.txt_r02j_b0`) on `pcie0@116A0000` using Exynos 8895 PHY/PCS tables and Samsung's split 3-viewport iATU (`CFG0` `0x11BFF000`, `BAR2` 3 MB at `0x11800000`, `BAR0` CPU `0x11B00000` -> PCI `0x11C00000`) + Linux `brcmfmac` (`wifi_pcie=6 wifi_pcie_ungate=1 wifi_pcie_coherent=1 wifi_vendor=0 brcmfmac=8 brcmfmac_tcm_idx=1 wifi=1`).
- **Bluetooth (`works`):** `BCM4361 B0` on `UART_BT` (`0x10830000`, `gpa4-1..4` `0x164B00A0`, `BT_EN gpj1-7`, `BT_WAKE gpj1-4`, `S2MPS17 RTCBUF 0x11` 32 kHz LPO on, `bt=7 bt_keep=1 bt_vendor=0 bt_hcd=bcm4361B0.hcd`): pairing, A2DP audio (`AVDTP STREAMING`), and AVRCP volume sync verified.
- **Sensors (`works`):** `BCM4774` sensor hub (`spi_10@108C0000`, `S2MPS17 LDO38`, `bcm_sensorhub_a1.bin`, `shub=6`) feeding CoreMotion.
- **Userland & Jailbreak (`works`):** `lockdownd` + editable device name, `BCM4361` multicast/mDNS (`IFF_ALLMULTI`), `Sileo 2.5.1` + `/var/jb` + `ElleKit` + `OpenSSH` (`system.apfs`), Filza/`installd` IPA sideloading (`installd_fixes()` in `userland/src/inject_tweaks.c`), SpringBoard `FrontBoardServices` launch trust (`app_trust_hooks()` in `userland/src/inject_sb.c`), and `log_http` remote app management (`/unreg_app`, `/rm`, `/install_ipa` + `reg_app -u`).
- **USB (`works`):** Exynos 8895 `DWC3` (`0x10C00000`) + `USBCON` v1.0 (`0x10E00000`) + `MAX77865` MUIC (`0x25`) CDC-ACM kernel log & interactive `usb>` console (`1209:0001`, `usb_gadget=5 usb_gadget_fs=1 max77705_usbsw=1`), optional `usb_ecm=1`, plus `pmsg-ramoops-0` (`esslog=2`).
- **Thermal, Torch & Haptic (`works`):** Exynos 8895 `TMU_TOP` (`0x10080000`) & `TMU_SUB` (`0x10084000`, `tmu=3`, 9 calibrated sensors + `thermald` pressure + active CPU/GPU thermal throttling + `110 °C`/`60 °C` cutoff), `S2MPB02` flash LED (`0x59` on `hsi2c_25@10900000`, `gpc0-2`/`gpc0-1`, `torch=3` + `/product/camera/flash` in ADT), and `MAX77865` haptic (`PWM1@104C0000`, `gpd0-5`, `S2MPS17 LDO36`, `max77705_haptic=1` + `/product/haptics` in ADT).
- **Camera (`works`):** front `S5K3H1` 8 MP (`0x35` on `hsi2c_27@10920000`, `AK7372` AF at `0x0c` on `hsi2c_28@10930000`, CSIS1) and rear telephoto `S5K3M3` (`0x2d` on `hsi2c_3@109B0000`, `AK7371` AF at `0x0f` on `hsi2c_4@109C0000`, CSIS2) in `Camera.app`: upright preview, live sensor switching, contrast/tap AF, auto-exposure and still capture, powered down when the app is not open (`cam_s9=7 cam_s9_ondemand=1 cam_s9_flip=1`). The rear wide `S5K2L2` behind the `73C3` companion is still in bring-up (`cam_s9_rear_probe=2`, off by default — see `docs/note8/HANDOVER.md` section L).
- **Cellular (`missing`):** Samsung Shannon 355 CP not started.

## Build & Pack

```sh
./tools/mk-brcmfmac.sh                       # once: builds brcmfmac.o for BCM4361 Wi-Fi
make greatlte_defconfig && make kernel       # .config: the drivers, and the verified command line
(cd userland && PATH="$PWD/../xnu-deps/host/bin:$PATH" ALONE=1 RC=rc.launchd GL=1 BT=1 DEVICE=greatlte QUIET=1 REST=1 ./build.sh)

./devices/greatlte/mkimage.sh -q \
  -b /path/to/stock_note8_boot.img \
  -o xnu-greatlte-ios.img -k hakios-kernel -r userland/root.apfs
```

No boot arguments on the `mkimage.sh` line: with a `greatlte` `.config` it takes them from it, which is the
command line the phone was verified with (`system_apfs=ufs_SYSTEM var_hfs=ufs_USERDATA_data gpu=1 metal=1
ca_vbl=1 fb_flip=1 fb_rt=1 fb_filter=0 fb_threads=4 cpufreq_gov=1 wifi=1 bt=7 fb_dpp=1 fb_zc=1 fb_ca_hz=120
cam_s9=7 cam_s9_rear_probe=2 cam_s9_ondemand=1 cam_s9_flip=1`; `tools/hakios-config.py args` prints it, and
`tools/hakios-config.py check` checks it against the kernel's 607-character limit). Words after the options
override it, and `-a "..."` appends to the daily set. The drivers' `greatlte` branches default to their full
step count (`s6sy761=2`, `spen=3`, `exynos_keys=2`, `mali=9`, `panel=1`, `ufs_native=4`, `max77705=1`,
`abox=8`, `cs47l93=6`, `shub=6`, `tmu=3`, `wifi_pcie=6`, `brcmfmac=8`, `bt=7`, `usb_gadget=5`, …), so only
overrides belong there.

`devices/greatlte/firmware/` holds the MFC and sensor-hub blobs the image packs; they are the phone's own
firmware and are git-ignored (`firmware/README.md` says where each comes from). Wi-Fi/Bluetooth firmware is
read from the phone's `VENDOR` partition or `fw/` of the built userland.
