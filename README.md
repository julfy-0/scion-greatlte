# Samsung Galaxy Note8 (`greatlte`, SM-N950FD) — HakiOS / XNU Port

iOS 16.5 (`20F66`, Darwin 22.5 / `xnu-8796.121.2`) running on the **Samsung Galaxy Note8 (`SM-N950FD`, `greatlte`, Exynos 8895, Mali-G71 MP20, 6 GiB RAM)** booted directly from S-Boot via `greatloader`.

- **Device README & Build/Pack:** [`devices/greatlte/README.md`](devices/greatlte/README.md)
- **Low-Level Design (LLD):** [`docs/note8/LLD.md`](docs/note8/LLD.md)
- **Handover & Image Hashes:** [`docs/note8/HANDOVER.md`](docs/note8/HANDOVER.md)
- **Detailed Bring-Up Notes:** [`docs/note8/CHANGES_AND_FINDINGS.md`](docs/note8/CHANGES_AND_FINDINGS.md)

## What works on the Note8 (`greatlte`)

| Area | State | Details / Key Files |
|---|---|---|
| Boot, 8 cores (`4× A53 + 4× M2`), ACPM DVFS, `cpufreq_gov=1` | **works** | `devices/greatlte/shim/`, `hakios.exynos_acpm.c`, `hakios.exynos_cpufreq.c` |
| Display (`1440×2960` S6E3HA6, DECON `G0` flip, AOR brightness, sleep/wake, `1125×2313` full-screen user apps) | **works** | `hakios.s6e3ha8.c`, `hakios.exynos_dpu.c`, `inject_sb.c`, `fb_flip=1 fb_rt=1 ca_vbl=1` |
| GPU (Mali-G71 MP20 @ `546 MHz`, Panfrost OpenGL ES + Metal/AIR) | **works** | `hakios.mali.c`, `tools/mesa/`, `userland/src/eagl.c`, `HakiosMetal.bundle` |
| Touch (`sec_ts` + I2C/power-wake recovery) & S Pen (`Wacom W9018`) | **works** | `hakios.s6sy761.c`, `hakios.w9018.c`, `hakios.exynos_hsi2c.c` |
| GPIO Keys & Warm TWRP Reset (`pmsg-ramoops-0`) | **works** | `hakios.exynos_keys.c`, `loader_return.c` (`esslog=2`) |
| Persistent `/private/var` (`51.8 GiB` HFSX on `USERDATA`), `ufs_SYSTEM`, & Files (`On My iPhone`) | **works** | `hakios.ufs.c`, `select-system.py`, `inject.c` (`fileprovider_fixes`), `xnu/hfs/hfs.patch` (`hfs_vnop_ioctl`) |
| Userland, Filza/`installd` IPA Sideloading, SpringBoard Trust & `log_http` (`:8080`) | **works** | `inject_tweaks.c` (`installd_fixes`), `inject_sb.c` (`app_trust_hooks`), `log_http.c`, `reg_app.m` |
| Wi-Fi (`BCM4361 B0` PCIe + `brcmfmac`) & Bluetooth (A2DP / AVRCP) | **works** | `hakios.exynos_pcie.c`, `hakios.brcmfmac.c`, `hakios.bcm4361_bt.c` |
| Audio (`ABOX` + `MAX98506` + `CS47L93` + mic + 3.5 mm + AirPlay) | **works** | `hakios.exynos_abox.c`, `hakios.max98506.c`, `hakios.cs47l93.c` |
| Battery & Fast Charging (`MAX77865` FG + 7.5–10 W charger) | **works** | `hakios.max77705.c` (`max77705=1 max77705_chg=1`) |
| Haptic (`MAX77865` + `PWM1`), Torch (`S2MPB02`), Thermal (`TMU`), Sensors (`BCM4774`), USB (`DWC3`) | **works** | `hakios.exynos_tmu.c`, `hakios.ssp.c`, `hakios.usb_gadget.c` |
| Camera (front 8 MP `S5K3H1` + rear tele `S5K3M3`, on-demand) | **works** | `hakios.exynos_camera.c`, `camera_isp.c`, `cam_s9=7 cam_s9_ondemand=1 cam_s9_flip=1`; rear wide `S5K2L2`/73C3 in bring-up |
| Video (`Exynos 8895 MFC v11`, 6/6 H.264 test frames) | **works** | Gated off in default boot-args (`mfc=5`) while debugging Safari YouTube jitter |
| Cellular (Shannon 355 CP) | **missing** | Not started |

> Based on the `scion-kernel-note9` fork (`crownlte`) and upstream HakiOS/Scion. Nothing here carries Apple's files, keys, or any device's identity; the iOS system image is built from an IPSW you supply yourself.

---

## What was changed, and why

### Screen off and on (`drivers/gpu/hakios.s6e3ha8.c`)
- Display-off alone (DCS 28) left the panel faintly lit. Off is now 28 + sleep-in, with the DECON's frames held
  (`hakios_scanout_hold`, `drivers/gpu/hakios.exynos_dpu.c`) so nothing is sent to a sleeping panel.
- This panel cannot be woken from a bare sleep-in: it came back with black horizontal lines and smudges. Samsung's own kernel
  (and so TWRP) never does that: every blank is a power-down, every unblank a full power-up and init. The wake now does the
  same as Samsung's `_dsim_enable` / `panel_drv.c`:
  1. the reset line (`gpa3-4`) is held low while the panel sleeps;
  2. at the wake, the DSI clock lane is taken to LP-11 (stop state) **before** the reset is released;
  3. it goes back to HS, then Samsung's whole init follows (DSC + PPS, sleep-out, scaler/CASET/PASET, SET_AREA, TE, the
     boot loader's FFC/ISC/edge-dimming/brightness registers);
  4. `disp_det` (`gpg2-2`) and DCS 0A are checked. If the panel is not up it is reset again, up to three times, and if it
     never comes up the run goes back to the loader with the log kept.
- The panel answers a DCS read with an acknowledge-and-error report first and its data a moment later. Reads gave up too early,
  and the next read took the leftover data, so values were shifted one read along. Those wrong values, written into a freshly
  reset panel, left it "up" and black after the Apple logo. Reads now wait for the data. The boot loader's registers are read
  with no frame going out, twice, and kept only when both reads agree, and every write-back is read back.
- A second screen-off while already asleep (seen after a backboardd restart at boot) now sends nothing; before, it broke the
  asleep state and the panel was never woken.
- `MiniIOMobileFramebuffer.cpp`: while the panel sleeps there is no TE, so a flip not taken is no longer taken for a broken
  scan-out (which used to drop the scaler path for good: ghosting and stutter after every screen-off).

### Auto-Lock (`userland/src/inject_sb.c`)
With no CommCenter (no cellular), SpringBoard's `SBTelephonyManager` retried every second
(`_handleTelephonyDaemonRestart` → `handleCallControlFailure:` → `updateCalls` → `resetIdleTimer`), and every retry reset
the idle timer, so the screen never locked. The resets made inside that retry are dropped; the retry itself, and every other
reset (touch, buttons), are left alone. Log-only hooks of SpringBoard's idle timer stay in (`hakios: idle:` lines).

### Charging (`drivers/power/hakios.max77705.c`)
The charger was only read, never set, so iOS charged at 1-2 W. The driver now sets CNFG_09 (input limit) and CNFG_02 (charge
current) to 2000 mA behind CHGPROT, clears the watchdog, and limits the charge to 500 mA outside 0-45 °C.
`max77705_chg=0` turns it off.

### Bluetooth
- `inject_bluetoothd.c`: a missing H4 transport callback crashed bluetoothd at power-off; it is filled with a no-op.
- `userland/bluetool/D22AP.deepsleep.script`: there was none, so bluetoothd waited for a timeout after every power-off.
- `inject_bluetool.c`: answers to slow MobileGestalt questions are cached, which takes power-on to about 0.7 s.
- `inject_sb.c`: Control Center's Bluetooth button read a BluetoothManager of its own that never attached (grey button). It is
  given the shared one.

### Video recording (`mfc_encoder.c`, `inject_media.c`, `hakios.exynos_mfc.c`)
- The software HEVC encoder could not keep up, and hooking VideoToolbox through `__interpose` or the GOT never reaches
  shared-cache callers. The MFC is registered as a real VideoToolbox encoder plugin for `avc1`/`hvc1` instead.
- mediaserverd's capture graph is kept from crashing after the stop, and audio buffers longer than a second (garbage
  timestamps from the audio node) are dropped, so the movie is finished and plays.
- Known: the recorded sound ticks/stutters. Still being worked on.

### Also
- S Pen: `inject.c` handled 10 fingers and the pen is finger 11. Ghost touches around the pen tip are dropped while the pen is
  near.
- Storage: larger UFS slot buffers, sleeping waits, and 30-second write statistics (`hakios.ufshc.c`).
- Keys: **Bixby + volume-down held for 3 s** ends the run and goes back to the loader with the log kept. This is the way
  out when the screen is dark and the touch screen dead. (Volume-down + power is the phone's forced restart, which loses the
  log.)
- `kern.hakios.ustacks` (`hakios.input.c`): write a process name to dump its user stacks to the log.

## Building it

This is not an installer tree: the Note8 boots `greatloader` (a Samsung BOOT image made by
`devices/greatlte/mkimage.sh`) straight from S-Boot, so there is no `scion-installer` step and no UEFI. The kernel,
userland and boot image are built here; the iOS system image comes from your own
`iPhone10,3,iPhone10,6_16.5_20F66_Restore.ipsw`.

```sh
make unpack IPSW=/path/to/iPhone10,3,iPhone10,6_16.5_20F66_Restore.ipsw   # once
make images
make greatlte_defconfig && make kernel
./devices/greatlte/mkimage.sh -q -b /path/to/stock_note8_boot.img \
  -o xnu-greatlte-ios.img -k hakios-kernel -r userland/root.apfs
```

The `.config` carries the command line the port was verified with (display, touch, camera, Wi-Fi, ...); `make
config` shows it and `tools/hakios-config.py args` prints it. `var_hfs` keeps `/private/var` on USERDATA, which must
have been formatted as HFS+ once (this **erases Android's data**). Back up Boot, System and EFS in TWRP first. The
kernel's boot-argument line holds 607 characters, past which the tail is cut silently: check the log's "Boot args"
line after changing it. [`devices/greatlte/README.md`](devices/greatlte/README.md) has the build detail, the
firmware the image packs, and the flashing steps.

Testing: end a run with Bixby + volume-down held for 3 s (warm reset into TWRP, log kept in `pmsg-ramoops-0`), or
with five fingers on the screen for 1.5 s. Pull the log in TWRP with `docs/note8/pull-note8-log.ps1`. A forced
restart loses it.

---

*The original Scion README follows, unchanged.*

# Scion

English · [中文](README.zh.md) · [Українська](README.uk.md)

**Scion runs iOS 16.5 on Android phones, on Apple's open-source XNU kernel and our own drivers, with no emulator on the Galaxy S9.**
This is an experiment, not a finished ROM: you build it yourself from your own copy of iOS, and nothing of Apple's is in these repositories.
Website: **[scion-project.github.io](https://scion-project.github.io)**.

Scion is built on [HakiOS](https://github.com/oosexgang/hakios-xnu-kernel), and this repository is a fork of it.

## Phones

| Phone | State | What to expect |
|---|---|---|
| **Galaxy S9** (SM-G960F, Exynos) | **Works** | iOS on all eight cores: touch, GPU, Wi-Fi, speakers, microphone, front camera, Bluetooth, sensors, vibration, battery. Tested on only a few phones so far |
| **Galaxy S9+** (SM-G965F, Exynos) | **Unproven** | Nobody has run it. The installer does a 2-minute first run that only collects a log, then returns to TWRP. The screen may stay black |
| **Galaxy Note9** (SM-N960F, Exynos) | **Unproven** | The same first run as the S9+ |
| **Pixel 10** | **Virtual machine, in progress** | iOS 16.5 in a VM on the phone's own hypervisor, through the [Scion app](https://github.com/Scion-Project/scion). It reaches the home screen; touch was still being fixed at its last status. It has no ready-made install for other owners yet |

Snapdragon and Korean (`N`) models are not supported, and the installer refuses them.

## Install on a Galaxy S9

You need an unlocked bootloader, TWRP, a computer with about 20 GB free, and your own `iPhone10,3,iPhone10,6_16.5_20F66_Restore.ipsw`. No ready-made download exists, because the installer contains iOS's own files and is yours alone.

1. **Back up.** In TWRP, back up Boot, System and EFS, and copy the backup to a computer. EFS holds your IMEI.
2. **Build the installer** with [scion-installer](https://github.com/Scion-Project/scion-installer):
   ```sh
   git clone https://github.com/Scion-Project/scion-installer && cd scion-installer
   ./build-installer.sh --ipsw /path/to/iPhone10,3,iPhone10,6_16.5_20F66_Restore.ipsw
   ```
3. **Flash it.** Copy `out/scion-exynos9810-installer.zip` to the phone, install it in TWRP, and reboot to System. Don't use `adb sideload`, which can't send a file over 2 GB.

To leave iOS, hold five fingers on the screen for 1.5 seconds; the phone restarts into TWRP and keeps the log. Restore your Boot and System backups to go back to Android.
The installer's [README](https://github.com/Scion-Project/scion-installer#readme) and [step-by-step notes](https://github.com/Scion-Project/scion-installer/blob/main/universal/TESTING.txt) have the detail.

## Known issues

- **Unexpected restarts:** one tester has reported the phone rebooting by itself. The cause isn't known yet, so please send a log if it happens to you.
- **No mobile network:** no cellular data, calls or SMS. Use Wi-Fi.
- **No rear cameras:** only the front camera works. Headphones don't work either.
- **No App Store or Apple services:** no Apple ID, iCloud, App Store or iMessage, and that won't change. Sileo is included, but refreshing sources and installing packages haven't been tested.
- **Settings may not survive a restart:** if USERDATA still holds Android's data, `/private/var` lives in memory and is emptied at every boot. Keeping it needs a separate installer that formats USERDATA, which erases Android's data.
- **The passcode doesn't protect your files:** there is no Secure Enclave and files aren't encrypted. The passcode protects keychain items only, a 6-digit code can be guessed offline by anyone who reads the flash, and forgetting it loses the keychain ([details](docs/keystore.md)). Don't enable Erase Data.
- **The clock may be wrong at first:** the installer leaves the hardware clock out.

## Send logs

Save the logs in TWRP right after the problem, before anything else, because a full power-off loses them:

```sh
cp /sys/fs/pstore/* /sdcard/ 2>/dev/null; cat /proc/last_kmsg > /sdcard/last_kmsg.txt
```

If `/sdcard` isn't there, use `/external_sd`, or `/tmp` and `adb pull`. Then [report a bug](https://github.com/Scion-Project/scion-kernel/issues/new?template=bug.yml) with `last_kmsg.txt` and your phone's model, or [send a tester report](https://github.com/Scion-Project/scion-kernel/issues/new?template=tester-report.yml) if it worked. Never attach the installer, the system image or your IPSW: they contain Apple's files.

---

# For developers

Everything below is about the kernel itself. Scion's code still uses HakiOS's names (`hakios_*`, `/dev/hakios-*`, `kern.hakios.*`) so that it keeps merging with upstream, so "HakiOS" below means this kernel.

**Apple's open-source Darwin kernel (XNU, xnu-8796.121.2) on Android phones (Qualcomm, Samsung Exynos)**, the way Android is Linux on
phones: a boot loader of its own, drivers of its own, a configuration system and a version of its own. The same kernel runs in
QEMU with nothing of Apple's and nothing of any phone's (`make qemu-open`).

**Documentation: [docs/](docs/index.md)**, also on the project's website (`hakios-web`). Start with [Getting started](docs/getting-started/index.md), [Port a device](docs/porting/index.md) or the
[Architecture](docs/concepts/architecture.md).

## What works

| | POCO X5 Pro 5G (`redwood`) | QEMU `virt` |
|---|---|---|
| Lock screen, home screen, Control Center, the stock apps | yes | yes (slow: the CPU is emulated) |
| Touch, multitouch, buttons | yes | yes |
| All 8 CPU cores, the big one at 2.4 GHz | yes | no |
| GPU rendering on Adreno (OpenGL ES through Mesa) | yes | no |
| Speakers, microphone, the battery's level | yes | sound only |
| Wi-Fi, cameras, vibration | yes | network only |
| `/private/var` kept across reboots, Sileo, SSH | yes | no |
| Metal | partly: a device Metal loads; buffers and libraries; nothing drawn yet | partly |
| Cellular | partly: the modem is up, the SIM bound, the network seen; no registration yet | no |
| Bluetooth, charging under this kernel, Apple's services | no | no |

Every part, as each device's own `device.conf` records it: [Devices](docs/devices/index.md). The rows about the lock screen and the
apps describe what happens when you add layer 2 below yourself.

### Galaxy S9 (`starlte`, SM-G960F, Exynos 9810)

This repository is Scion-Project's fork of HakiOS. Its main addition is the Galaxy S9 port, which boots the iOS 16.5 user space
you build from your own IPSW. The device repository is [scion-starlte](https://github.com/Scion-Project/scion-starlte), and the
TWRP installer comes from [scion-installer](https://github.com/Scion-Project/scion-installer).
[scion-starlte's README](https://github.com/Scion-Project/scion-starlte#readme) says what has been seen on the phone and how to
build and install by hand, with each part's boot-arguments. [docs/devices/starlte.md](docs/devices/starlte.md) is generated from
the device's own `device.conf` at the revision `devices/manifest.conf` pins.

### Galaxy S9+ (`star2lte`, SM-G965F) and Galaxy Note9 (`crownlte`, SM-N960F): written, never run

The same SoC and, by Samsung's device trees, the same board as the S9's for everything the drivers touch, so they share the
S9's drivers and the loader's S9 platform under their own names (`loader_platform=`, written by their image scripts).
**Nobody has run any of it on either phone.** There is no UEFI of their own (Silicium has no target for them): their images
borrow the S9's, only when asked (`mkimage.sh -U`). Their device repositories,
[scion-star2lte](https://github.com/Scion-Project/scion-star2lte) and [scion-crownlte](https://github.com/Scion-Project/scion-crownlte),
say what differs from the S9, where each fact comes from, and what to try first; scion-installer's `universal/` installer
takes all three phones.

## The three layers

1. **The open core**: the kernel port, the loader, the drivers, the tools. All source, in these repositories.
2. **What you put on top**: the kernel can start a user space that you supply. It was built so that it can start the Darwin userland 16.5
   user space, which you lay out yourself from files you download from Apple; nothing of it is shipped, and nothing is
   circumvented to get it. Whether you may do that, and whether you want to, is your decision.
3. **Apple's services** (activation, Apple ID, iCloud, the App Store): not supported and not a goal.

By default the loader goes into RAM through `fastboot boot`, the system lives in RAM for a session, and a reboot brings the phone
back to its own Android. The one thing written by default is the loader's own log (a few KB) to the `logdump` partition; with
`ufs_write=1` the kernel writes only to a partition `darwin` that you create yourself. This is a research bench, not a ROM.

## Quick start

```sh
git clone https://github.com/Scion-Project/scion-kernel.git   # this fork; upstream is oosexgang/hakios-xnu-kernel
cd scion-kernel
make doctor           # what this machine lacks, and what to do
make qemu-open        # the open kernel in QEMU: nothing of Apple's, nothing of a phone's
```

Darwin in QEMU (Linux, 12 GB of disk, Apple's IPSW downloaded for you), and a session on the phone:
[QEMU](docs/getting-started/qemu.md), [On the phone](docs/getting-started/phone.md).

```sh
make redwood_defconfig   # the phone's configuration: the common kernel + the SC7280's + the phone's own
make kernel              # the kernel with the drivers that configuration builds
make phone SECS=600      # a 10-minute session on the phone, in RAM
```

## Repositories: common, SoC, device, UEFI

| Repository | What |
|---|---|
| [scion-kernel](https://github.com/Scion-Project/scion-kernel) (upstream: [hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel/tree/main)) | **common**: the kernel port, every common driver, the loader, user space, the tools, this documentation, and `devices/qemu` |
| [hakios-sm7325](https://github.com/oosexgang/hakios-sm7325) | POCO X5 Pro 5G: its defconfig, status, UEFI platform, firmware script, and its SoC's layer (`soc/`: the Qualcomm SC7280 family) |
| [hakios-uefi](https://github.com/oosexgang/hakios-uefi) | the firmware that starts the loader: Mu-Silicium with HakiOS's boot path, banner and name, and HakiOS's U-Boot (`u-boot/`) |
| [hakios-metal](https://github.com/oosexgang/hakios-metal) | Metal's command model on the Adreno, through the kernel's GPU driver |
| [scion-starlte](https://github.com/Scion-Project/scion-starlte) | Galaxy S9 (Scion fork): its defconfig, status, UEFI platform and prebuilt UEFI, image script, and its SoC's layer (`soc/`: the Exynos 9810) |
| [scion-star2lte](https://github.com/Scion-Project/scion-star2lte), [scion-crownlte](https://github.com/Scion-Project/scion-crownlte) | Galaxy S9+ and Note9: their defconfigs, status (nothing seen), image script, and the same `soc/` as the S9's; no UEFI yet |
| [scion-installer](https://github.com/Scion-Project/scion-installer) | Scion fork: the S9's TWRP installer (boot image to `BOOT`, the system image you build to `SYSTEM`) |

`devices/manifest.conf` in the common repository names each one and the revision it is at (in this fork, the Scion-Project forks of them); `tools/hakios-device.py sync` clones them
into `devices/` and `uefi/`. One repository per device: it carries its SoC's layer, and `tools/hakios-device.py new` makes one. [How the repositories fit](docs/porting/repositories.md).

```sh
git clone https://github.com/Scion-Project/scion-kernel.git && cd scion-kernel
tools/hakios-device.py sync      # the SoC, device and UEFI repositories, at the revisions the manifest names
```

A device of your own is a repository over the common one: `tools/hakios-device.py new` makes it from the phone's own device tree,
with every phone driver left out until it is ported. Each driver is an option of the kernel's own configuration (`CONFIG_HAKIOS_*`,
XNU's `options` and `conf/files`), so a device's defconfig builds exactly the drivers it has.
[Port a device](docs/porting/index.md), [Drivers in the configuration](docs/drivers-config.md).

## What is in the repository, and what never is

In it: only our own code and data: the patch to Apple's open-source XNU (`xnu/hakios.patch`, APSL 2.0) and our files, the boot
loader, our programs and libraries, the tools, `prebuilt/` (built from this source; the loader **without** any Apple data:
`make loader` makes the one that starts Darwin, on your machine, from your own IPSW), and the device and SoC directories.

This fork adds:

| Directory | Contents |
|---|---|
| `avf/` | XNU as a guest of Android's own hypervisor (AVF/crosvm) for [Scion](https://github.com/Scion-Project/scion); see `avf/README.md` |
| `xnu/patches/` | numbered kernel patches applied after `hakios.patch` and the drivers (AVF platform, virtio-pci, virtio-gpu, display, camera, sound, torch, battery) |

Never in it: any file of Darwin (you build the system image on your machine from an IPSW you get yourself and hand to
`sysimage/unpack.sh`; nothing is downloaded for you, decrypted or circumvented); the phone's firmware (pulled from your own phone into
`fw-*/`, which git ignores); keys, certificates, activation, or anything that would make the phone pass as an iPhone to Apple.

## Independent, and Apple-free at the core

HakiOS is an independent research project. It is **not affiliated with or endorsed by Apple**;
"Darwin", "iPhone", "XNU" and "Apple" are named only to describe what the code works with. The core
kernel, the boot loader and the open tools build and run with nothing of Apple's:

```sh
make qemu-open      # the open kernel + a placeholder loader + a tiny raw-syscall user space, in QEMU
```

No IPSW, no Darwin user space, no firmware. Booting the stock Darwin user space (`make qemu`,
`make phone`) is an optional path that needs the IPSW and the phone's firmware, which you supply
from your own device.

## Licenses and the legal side

My code is under the license of the files it changes: the XNU patch under the Apple Public Source
License 2.0 (Apple publishes XNU under it; the terms are met: changes are published as source,
notices are kept), the rest as the file headers say. Darwin, its images, Apple's trademarks and the
phone's firmware belong to their owners, are not in this repository and are not distributed by me;
everyone takes them from their own phone and their own IPSW. "Darwin", "iPhone" and "Apple" are
named only to describe what the code works with. If you believe a file here infringes anyone's
rights, open an issue and I will remove it.

The detail is in separate files: `LEGAL.md` (what is and is not distributed, and the limits of
these statements), `COMPLIANCE.md` (how the APSL 2.0 and other terms are met, and the items still
to verify), `THIRD_PARTY_LICENSES.md` (every third-party component with origin and license), and
`NOTICE` (the short canonical list). None of this is legal advice.

hakios is an experimental project focused on bringing darwin to android hardware. our goal is to make hakios free and accessible to everyone.

owners:
@oodze - founder
@netusd - adversting / ceo-dev
@wannqn - dev 
@hxfuxyyXD - dev
Rhaenja Hun（杭润嘉） — Developer / Sponsor

tym sicilium for the sources!
