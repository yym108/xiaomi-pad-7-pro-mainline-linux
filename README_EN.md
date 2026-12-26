# Xiaomi Pad 7 Pro (`muyu` / SM8635) Mainline Linux 7.4 + Arch Linux ARM (KDE Plasma 6)

[简体中文](README.md) | **English**

> **Mainline Linux (`7.4.0-rc3`)** port, hardware bring-up, and **non-destructive dual-boot** (stock HyperOS alongside Arch Linux ARM + KDE Plasma 6 Wayland, with one-tap switching) for the **Xiaomi Pad 7 Pro** (`muyu`, Qualcomm Snapdragon 8s Gen 3 / **SM8635** `cliffs`).
>
> 💡 Other Linux distributions and desktop environments should also work fine on this kernel, though the Arch Linux ARM + KDE Plasma 6 customizations in `rootfs/` may require adaptation.
>
> 🔑 **Prerequisite**: Installing Linux obviously requires an unlocked Bootloader and full Root access on your tablet.

> [!WARNING]
> **Early-Stage Stability Notice**: This port was only recently brought up on real hardware. Long-term stability is not yet proven, and many features still need broader testing. Features marked as working reflect short-term verification after boot.

> [!IMPORTANT]
> **HyperOS 3 Firmware Baseline & API-First Policy**:
> - **Firmware Baseline (HyperOS 3)**: All kernel patches, device trees, and extracted proprietary firmware integrations (TrustZone / ADSP / Vendor / sensors / fast-charge / pen wireless charging) are developed and verified against **HyperOS 3** stock firmware. On an A/B dual-boot setup, **disable automatic OTA updates and do not upgrade to HyperOS 4 blindly**: seamless A/B OTA updates write to the inactive `Slot B` and overwrite the Linux boot slot, and major firmware/ARB updates may break PSCI, ADSP sensors, or Xiaomi OEM power/charging protocols.
> - **API-First for Future Features (No Guaranteed Prebuilt UI)**: Because desktop environments and themes vary widely across users, future hardware integrations and system features will **primarily expose clean backend interfaces** (local HTTP/JSON APIs, CLI tools, D-Bus, sysfs, and systemd services) and **may no longer ship or maintain prebuilt GUI widgets/panels**, allowing you to wire them into your preferred desktop or theme freely.
> - **Standalone Hardware Spec Repo**: [`xiaomi-pad-7-pro-hardware`](https://github.com/yym108/xiaomi-pad-7-pro-hardware) (MIT / CC BY 4.0 — verified memory/MMIO/bus/GPIO/peripheral tables, PMIC/SDAM reboot registers, 67W bypass charging & wireless pen TX protocol notes; no kernel driver source)

---

## 📸 Screenshots

| Arch Linux ARM + KDE Plasma 6 Desktop | HyperOS Quick Settings "Switch to Arch Linux" Tile |
| :---: | :---: |
| ![Arch Linux ARM + KDE Plasma 6 Desktop](docs/images/arch-kde6-desktop.jpg) | ![HyperOS Quick Settings Switch Tile](docs/images/hyperos-switch-tile.jpg) |

---

## ✨ Highlights

- **Pure Mainline Linux `7.4.0-rc3`**: Built directly on upstream Linux with **40 self-contained patches** ([`kernel/patches/0001`–`0040`](kernel/patches/)) rather than a downstream Android kernel fork.
- **Non-Destructive A/B Dual-Boot + One-Tap Switching**:
  - Modern Android tablets ship with two independent A/B boot slots (originally designed for seamless OTA updates). This setup leaves **stock HyperOS 100% untouched on Slot A** as a permanent fallback, while running **Arch Linux ARM + KDE Plasma 6** from **Slot B** and a dedicated `80 GiB` partition.
  - **HyperOS → Linux**: Tap the Quick Settings Tile (**切换 Arch Linux**) to cold-boot straight into desktop Linux.
  - **Linux → HyperOS**: Double-click the desktop **Switch to HyperOS** shortcut to return to stock HyperOS.
- **4K60 Hardware Video Decode & Encode**:
  - Full SM8635 (`cliffs`) **Qualcomm Iris VPU 3.3** 2-pipe bring-up with stock QoS register presets, paired with [`radxa-pkg/qcom-va-driver`](https://github.com/radxa-pkg/qcom-va-driver) for zero-copy VA-API acceleration in **Firefox, mpv, FFmpeg, and GStreamer**.
  - Benchmarked at **135–198 FPS** on 4K60 (H.264 / HEVC 8&10-bit / VP9 / AV1) decode, dropping Firefox 4K playback `RDD Process` CPU usage from `158%` to **`~8%`**.
- **Full Xiaomi Focus Pen (`P81c`) Drawing Stack**:
  - **8192-level pressure, 3 side buttons, and 70° tilt**: Zero-dependency Python BLE L2CAP bridge ([`dualboot/focus_pen_ble.py`](dualboot/focus_pen_ble.py)) with automatic `Xiaomi Focus Pen` Bluetooth naming; tilt decoded directly from NT36532 ring-electrode frames.
  - **Wacom-style ergonomics**: KDE Plasma 6 Absolute mode + hover-click side buttons (Lower = Right-Click, Upper = Middle-Click Pan, Focus = `Ctrl+Z` Undo), verified in **Krita 6**.
  - **Magnetic Qi Charging + KDE Panel Widget** ([`rootfs/pen_charger/`](rootfs/pen_charger/)): Auto-charges when snapped to the side with live battery & wattage telemetry.
- **Official Magnetic Keyboard & Touchpad**:
  - Hardware MiAuth handshake via mainline QTEE 5.2.0 + RPMB — eliminates the 8–10 minute disconnect;
  - **100-level native keyboard backlight** (integrated into KDE's Brightness & Color tray slider), top-row Consumer Control media keys, lid auto-sleep/wake, and automatic resume recovery.

---

## 📊 Hardware Support Matrix

| Subsystem | Hardware / Chip | Status | Notes |
| --- | --- | :---: | --- |
| **SoC / Clocks / Bus** | Qualcomm SM8635 (`cliffs`) | ✅ Working | GCC, RPMh, TLMM, IOMMU, UFS deep sleep (`spm_lvl=5` / `rpm_lvl=5`), 3-cluster CPU passive thermal throttling (`75/78°C` `cpufreq` cooling maps) `zstd` ZRAM, and automatic bootloader FDT memory inheritance (single image for 8G/12G/16G SKUs) |
| **Display** | 3200×2136 (3:2) @ 120Hz Dual-DSI DSC 1.1 | ✅ Working | 4nm PHY sync, dual KTZ8866 backlights, Tianma / CSOT panel detected at boot |
| **GPU** | Adreno 735 (`gen71100`) | ✅ Working | Mesa Freedreno + Vulkan (`vulkan-freedreno`), smooth KDE 6 Wayland |
| **Touchscreen** | Novatek NT36532 (SPI TDDI) | ✅ Working | Multi-touch, normal blank/resume recovery |
| **Focus Pen (`P81c`)** | NT36532 THP + BLE L2CAP ATT | ✅ Working | 8192-level pressure, 70° tilt, 3 side buttons, hover-click, auto alias |
| **Pen Qi Charging** | Qualcomm PMIC GLINK OEM | ✅ Working | Auto-charge on attach, `pen_soc` & power telemetry, KDE 6 Plasmoid, anti-magnetic-case auto-retrigger |
| **Magnetic Keyboard** | Nanosic WN8030 (I2C) + WN8012 | ✅ Working | Full keyboard, touchpad, 100-level backlight, media keys, lid sleep, QTEE MiAuth |
| **Wi-Fi / Bluetooth** | Qualcomm WCN7850 | ✅ Working | Wi-Fi 7 (`ath12k`) + Bluetooth 5.4 (`hci_qca`), S3 suspend/resume BT deadlock fixed |
| **Audio Speakers** | Quad AW88261 + AudioReach | ✅ Working | `QUINARY_MI2S_RX`, PipeWire + WirePlumber + UCM2 |
| **Internal Microphones** | WCD9395 (`AMIC1 + AMIC3`) + SoundWire `swr2` | 🔧 Pending Listening Check | Hardware path & AudioReach `TX_CODEC_DMA_TX_3` / UCM2 wired (`<&swr2 1>`), loopback signal verified; awaiting human playback check |
| **Rear Camera** | 50MP Samsung `S5KJN1` + SM8635 CAMSS | ✅ Working | `4080×3072 @ 30fps` color output via `libcamera` SoftISP + `kamoso` photo/video |
| **Front Camera** | 32MP OmniVision `OV32D40` + SM8635 CAMSS | ✅ Working | Custom mainline V4L2 driver + `CAM_CC_CAMNOC_AXI_NRT_CLK` & `CSIPHY4` AON mux; cold-start verified at `3264×1836 @ 30fps`, `3264×2448 @ 30fps`, `6528×4896 (32MP) @ 10fps` color with front/rear switching |
| **ADSP SSC Sensors** | `lsm6dso` Accel / `stk3bcx` ALS / `qmc6308` Compass | ✅ Working | Patched `hexagonrpcd` (auto-restart on resume) + `iio-sensor-proxy`; KDE panel widget adds rotation lock, smooth auto-brightness (KDE `DimDisplay`-aware), ambient KB backlight, dynamic display idle timeouts & Keep-Awake (screen-off, no sleep) toggle |
| **USB-C / DisplayPort** | QMP PHY + WCD9395 USBSS | ✅ Working | USB3, USB gadget networking (`172.16.42.1`), `ttyGS0` serial, DP0 AltMode |
| **Video Decode/Encode** | Qualcomm Iris VPU 3.3 (2-pipe) | ✅ Working | V4L2 M2M + `qcom-va-driver` zero-copy VA-API (4K60 H.264/HEVC 8&10-bit/VP9/AV1 ~135–198 FPS, 1080p60 encode ~345 FPS) |
| **Battery / Power** | `qcom-battmgr` / PMIC GLINK | ✅ Working | Fuel gauge, USB/wireless telemetry, fixed `current_now` sign (KDE charging icon works); auto-unlocks **Xiaomi 67W `PD_PPS` + dual 2:1 charge pumps** (`apdo_max=67W`, `icl=6.10A`, screen-on benchmark **28%→100% in 58 min** / `Full` 62.9 min, low-SOC peak net **`+35.92W`** / `9.10A`, max battery temp **`37.2°C`**), with 24W standard PD fallback; verified safe **0% empty-battery shutdown → red LED pre-charge → ABL slow-charge → auto-boot Slot B Linux & 67W fast charge** recovery; exposes a hardware bypass-charging switch interface (`muyu-power-mode.py bypass on|off|toggle` / `127.0.0.1:18732/bypass_charging?v=on|off|toggle`, locking `thermal_level=15` to exit charge-pump charging and power `Vsys` directly via the PMIC buck; no prebuilt UI included so users can wire custom policies) |
| **Side Power-Button Fingerprint** | FPC Capacitive + QTEE `fpcmuy` TA | ⚠️ Experimental (Unstable) | Brought up `vreg_l15b_3p3` + `GPIO 55/117` + KeyMint/Gatekeeper HAT enrollment, encrypted template storage, and native `net.reactivated.Fprint` D-Bus daemon ([`userspace/muyu-fprintd/`](userspace/muyu-fprintd/)) for KDE 6 lockscreen & `sudo`; still unstable in daily use — keep password login as fallback |
| **Haptics** | — | ⏳ Not Yet | Linear haptic motor not yet brought up |
| **IR Blaster** | — | ⏳ Not Yet | Does anyone really use a tablet as a TV remote? 😂 |

---

## 🗺️ TODO / Roadmap

- [ ] **Internal Microphone Listening Check & Tuning**: WCD9395 `AMIC1 + AMIC3` (`<&swr2 1>`) + AudioReach `MultiMedia3 Capture` path is wired; awaiting human playback review via `krecorder` to tune `rootfs/ucm2/HiFi.conf` gain/array.
- [x] **Rear 50MP Camera (`S5KJN1`)**: Brought up via SM8635 CAMSS/CAMCC + `libcamera` SoftISP + `kamoso` with default color `4080×3072 @ 30fps` photo/video capture.
- [x] **ADSP SSC Sensors (Auto-Rotation / Auto-Brightness / Ambient KB Backlight)**: Brought up accelerometer, ALS, and magnetometer via patched `hexagonrpcd` + `iio-sensor-proxy`, with rotation lock, smooth auto-brightness (including blank/sleep recovery), and 4-step ambient keyboard backlight in the KDE panel widget.
- [x] **S3 Deep Sleep Bluetooth Deadlock Fix**: Removed racy BT watchdog polling and serialized suspend/resume hooks with `flock`; verified instant `rtcwake -m mem` freeze/wake.
- [ ] **Permanent USB Gadget CDC-ECM & Host Quick Toggle**: Verified `ecm.usb0` (~25 MB/s, zero errors) fixes macOS USB-NCM bulk-transfer stalls; next switch `dualboot/build_phase3_initramfs.sh` default to `ecm.usb0` and add a desktop Host/Gadget toggle.
- [x] **Stock Charger Fast-Charging Benchmark**: Verified with the stock Xiaomi 67W charger under mainline Linux — negotiates standard USB-PD `9V / 1.5A` (`12.4W` peak USB input, `~5.8W` net battery charge with screen on, `27.6→29.0°C`; proprietary PPS charge pump is not active).
- [x] **Higher-Wattage PD / Xiaomi 67W Fast Charging & Empty-Battery Recovery**: Automatically authenticates the stock dual-cell battery (`XM_PROP_AUTHENTIC` / `SLAVE_AUTHENTIC`) and sends `XM_PROP_VDM_CMD_VERIFIED (0x19)` + `pd_verified (0x1f)` over PMIC GLINK to unlock **Xiaomi 67W `PD_PPS` (`11V/6.1A` APDO + dual SMB1393 2:1 charge pumps)** — full screen-on benchmark **28% → 100% in 58.0 min** (`Full` cutoff `62.9 min`, 28%→80% in `39.2 min`), **`+35.92W`** peak net battery charge (`9.10A @ 3.95V` at 5% SOC), steady `~24W` avg / `~29W` peak across 40%–80%, and max battery temp **`37.2°C`**; verified full **0% auto-shutdown → hardware red-LED pre-charge (~2 min) → ABL slow-charge (~7–8 min) → auto-boot straight into Slot B Linux with 67W `PD_PPS` restored within 10s**; automatic `input_suspend` AICL unlock (`9V/3A`, `~24W`) for standard 3rd-party USB-PD chargers, plus inverted `BATT_CURR_NOW` sign fix for UPower / KDE.
- [x] **CPU Thermal Throttling & ZRAM OOM Protection**: Added `#cooling-cells = <2>` on `cpu0`–`cpu7` with passive thermal trips (`75°C / 78°C / 78°C`) bound to `cpufreq-cpu0/3/7`, built-in `CONFIG_ZRAM` + `zstd`, and 6 GiB ZRAM userspace setup to prevent OOM during heavy builds/test suites.
- [x] **Front 32MP Camera (`OV32D40`)**: Added mainline `ov32d40` sensor driver, `GCC_QUPV3_WRAP2_S0_CLK` / `qup1_se0` / `CSIPHY4` AON mux, and VFE `camnoc_nrt_axi` clock; cold-start verified at `3264×1836 @ 30fps`, `3264×2448 @ 30fps`, and `6528×4896 @ 10fps` color with clean front/rear switching.
- [x] **UFS Deep Sleep (`spm_lvl=5` / `rpm_lvl=5`)**: Enabled `UFS_PM_LVL_5` natively in `drivers/ufs/host/ufs-qcom.c` and removed initramfs `spm_lvl=1` override.
- [ ] **Advanced Low-Power Offload**: Audited WCN7850 hardware WoWLAN, Nanosic keyboard wake, and NT36532 LPWG double-tap wake; ready to enable on demand.
- [ ] **Tablet Mode (Folded Keyboard Disable)**: Rear hall sensor (`GPIO 100` → `SW_TABLET_MODE`) wired in DTS; awaiting physical 360° fold verification.
- [ ] **Long-Term Stability Testing**: Extended soak testing under load, repeated suspend/resume cycles, and external DisplayPort monitors.
- [ ] **Side Fingerprint Stability Tuning**: End-to-end `fpcmuy` QTEE + KeyMint/Gatekeeper HAT enrollment/verification and [`muyu-fprintd`](userspace/muyu-fprintd/) D-Bus daemon are working experimentally, but still unstable in daily use; continue hardening suspend/resume recovery and lockscreen UX.

---

## 🛠️ Installation Guide & Documentation

For complete step-by-step instructions covering firmware extraction, mainline kernel compilation, Arch Linux ARM rootfs building, non-destructive A/B partitioning, and recovery fallback:

- 📘 **[Complete Build & Dual-Boot Guide (`docs/INSTALL_GUIDE.md`)](docs/INSTALL_GUIDE.md)** — Full step-by-step installation & recovery manual (Chinese).
- 🔧 **[Troubleshooting & Fix Log (`docs/TROUBLESHOOTING.md`)](docs/TROUBLESHOOTING.md)** — Detailed bring-up & bug-fix record (Iris VPU 3.3 4K60 VA-API, DPMS touch/keyboard standby recovery, keyboard backlight, dual-KTZ8866 anti-flash blanking).

> **⚠️ Firmware Notice**: Proprietary Qualcomm & Xiaomi firmware blobs are not redistributed in this repository; extract them from your own device's stock partitions.

---

## 📁 Repository Layout

```text
.
├── README.md                             # Simplified Chinese README
├── README_EN.md                          # English README (this file)
├── docs/
│   ├── INSTALL_GUIDE.md                  # Complete build & dual-boot deployment guide
│   ├── TROUBLESHOOTING.md                # Iris 4K60 VA-API, standby fixes, backlight & anti-flash log
│   ├── images/                           # Documentation screenshots
│   └── device-info/                      # Stock 6.1 kernel config reference
├── kernel/                               # Mainline Linux 7.4-rc3 kernel build & patch series
│   ├── patches/                          # 40 mainline Linux 7.4-rc3 patches (0001..0040)
│   ├── Dockerfile                        # Native ARM64 GCC build container
│   ├── build_kernel.sh                   # Kernel build helper
│   ├── build_initramfs.sh                # Minimal initramfs builder
│   ├── pack_bootimg.py                   # Android Boot Image v4 packer
│   ├── muyu_bringup.config               # Minimal bring-up kernel config fragment
│   └── muyu_slim.config                  # Production slim kernel config (Image < 64 MiB)
├── dualboot/                             # Standalone A/B dual-boot & peripheral bridges
│   ├── build_phase3_initramfs.sh         # Standalone dual-boot switch_root initramfs
│   ├── build_ubuntu_rootfs.sh            # Optional Ubuntu 24.04 rootfs builder
│   ├── focus_pen_ble.py                  # Native L2CAP ATT Focus Pen pressure/button bridge
│   ├── setup_dualboot_disk.py            # UFS LUN 0 GPT splitter (userdata + linux)
│   ├── switch-slot.c                     # Static ARM64 A/B slot switcher (LUN0/LUN4/UFS BSG)
│   ├── switch-slot.py                    # Python reference implementation of A/B slot switcher
│   └── muyu-linux-tile/                  # Native Android Quick Settings Tile
└── rootfs/                               # Arch Linux ARM + KDE Plasma 6 customization
    ├── build_arch_kde6.sh                # Reproducible Arch Linux ARM + KDE Plasma 6 builder
    ├── muyu-hyperos-icon.png             # Custom desktop icon for "Switch to HyperOS"
    ├── ucm2/                             # Quad-speaker ALSA UCM2 profile
    └── pen_charger/
        ├── muyu-pen-charger.py           # Auto Qi magnetic charging daemon + localhost API
        └── org.muyu.pencharger/          # Native KDE Plasma 6 Panel Plasmoid (QML)
```

---

## 🙏 Credits & Acknowledgments

- **[map220v](https://github.com/map220v)** — `hid-nanosic-wn8030` driver and `sheng_devauth` QTEE MiAuth daemon.
- **[radxa-pkg/qcom-va-driver](https://github.com/radxa-pkg/qcom-va-driver)** — Qualcomm Iris VPU userspace zero-copy VA-API driver and kernel HFI/V4L2 patches.
- **[UniXNU/UniXNU-sheng](https://github.com/UniXNU/UniXNU-sheng)** & **[ianchb/sm8550-mainline](https://github.com/ianchb/sm8550-mainline)** — Nanosic WN8030 backlight (`0x23`) and Consumer Control HID report references.
- **[sonicepro/Linux-xiaomi-sheng](https://github.com/sonicepro/Linux-xiaomi-sheng)** — Xiaomi Pad 6S Pro Linux packaging and `devauth` integration reference.
- **Junjie Cao** — Upstream `panel-novatek-nt36532.c` panel driver framework.
- **Qualcomm & Linux Mainline Community** — SM8635/SM8650 drivers, `qcomtee`, `ath12k`, Freedreno/Mesa, and AudioReach.
- **Arch Linux ARM & KDE Plasma** — Rolling ARM64 desktop ecosystem.

---

## 📜 License

- See [`LICENSE`](LICENSE) for the full **GNU General Public License v2.0** text.
- Kernel patches (`kernel/patches/`) follow the original Linux kernel file licenses (**GPL-2.0-only** for drivers, **BSD-3-Clause** for `.dts`, and **GPL-2.0-only OR BSD-2-Clause** for dt-binding headers).
- Userspace scripts, tools, and KDE Plasmoid in this repository are licensed under **GPL-2.0-or-later** unless otherwise noted.
