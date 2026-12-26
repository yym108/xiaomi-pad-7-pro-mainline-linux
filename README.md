# 小米平板 7 Pro（`muyu` / SM8635）主线 Linux 7.4 + Arch Linux ARM (KDE Plasma 6)

**简体中文** | [English](README_EN.md)

> 为 **小米平板 7 Pro**（代号 `muyu`，高通骁龙 8s Gen 3 / **SM8635** `cliffs`）移植的 **主线 Linux `7.4.0-rc3`** 内核、全套外设驱动与 **无损双系统方案**（原厂 HyperOS 与 Arch Linux ARM + KDE Plasma 6 彼此独立，一键切换）。
>
> 💡 安装其他 Linux 发行版与桌面环境（GUI）原则上同样可行，但本仓库中针对 Arch Linux ARM + KDE Plasma 6 的用户态优化与修复脚本可能不直接适用，需按目标发行版自行适配。
>
> 🔑 **前提条件**：显而易见，刷机装 Linux 需要平板已解锁 Bootloader 并具备完整 Root 权限，没有权限的话就别瞎折腾了。

> [!WARNING]
> **早期可用性说明**：本项目刚刚在真机上跑通不久，长时间连续运行的稳定性尚待验证，不少功能也仍需更多场景实测。当前文档中标注「可用 / 正常」的功能，均代表开机及短时间日常使用验证通过。

> [!IMPORTANT]
> **HyperOS 3 固件基线与接口化说明**：
> - **固件基线（HyperOS 3）**：本仓库内核补丁、DTS 与全套闭源固件提取（TrustZone / ADSP / Vendor / 传感器 / 快充 / 触控笔反充）均基于 **HyperOS 3** 原厂底层开发与验证。若已部署 A/B 双系统，**请关闭系统自动更新且不要直接升级至 HyperOS 4**：一方面 Android A/B 无缝 OTA 会直接覆写 `Slot B` 清除 Linux 启动分区，另一方面跨大版本固件及防回滚（ARB）变动可能导致 PSCI、ADSP 传感器或小米 OEM 供电/反充协议不兼容。
> - **后续功能仅留接口、不保证提供预制 UI**：桌面审美与主题方案因人而异，后续版本新增或迭代的硬件控制与系统适配功能将**以标准底层接口为主**（本地 HTTP/JSON API、CLI 命令、D-Bus / sysfs / systemd 服务），**可能不再推送或维护预制好的图形 UI / 面板小组件**，便于你按需接入任意桌面环境或第三方主题面板。
> - **独立硬件规格库**：[`xiaomi-pad-7-pro-hardware`](https://github.com/yym108/xiaomi-pad-7-pro-hardware)（MIT / CC BY 4.0，收录本机已实机验证的内存/MMIO/总线/GPIO/外设拓扑、PMIC/SDAM 重启寄存器、67W 旁路供电与无线反充协议，不含内核驱动源码）

---

## 📸 实机截图

|                      Arch Linux ARM + KDE Plasma 6 桌面                       |                       HyperOS 控制中心「切换 Arch Linux」磁贴                        |
| :-------------------------------------------------------------------------: | :------------------------------------------------------------------------: |
| ![Arch Linux ARM + KDE Plasma 6 Desktop](docs/images/arch-kde6-desktop.jpg) | ![HyperOS Quick Settings Switch Tile](docs/images/hyperos-switch-tile.jpg) |

---

## ✨ 项目亮点

- **纯净主线 Linux `7.4.0-rc3`**：并非基于 Android 下游内核魔改，而是直接在官方主线 Linux 上整理出 **40 个清晰独立的补丁**（[`kernel/patches/0001`–`0040`](kernel/patches/)），便于后续跟进新版本内核。
- **不破坏原厂系统的无损双系统 + 一键双向切换**：
  - 小米平板 7 Pro 硬件自带 A/B 两套独立的启动分区（原本用于系统无缝 OTA 更新）。本方案把原厂 **HyperOS 完整留在主槽位（Slot A）不动**，把 **Arch Linux ARM + KDE Plasma 6** 装在副槽位（Slot B）以及独立的 `80 GiB` 分区里，两套系统互不干扰，随时有原厂系统兜底。
  - **HyperOS → Linux**：下拉控制中心点击快捷磁贴「切换 Arch Linux」，直接重启冷启动进入桌面 Linux。
  - **Linux → HyperOS**：双击桌面「切换回 HyperOS」图标，一键切回原厂系统。
- **4K60 硬件视频解码与编码（超低功耗观影）**：
  - 为骁龙 8s Gen 3 的 **Qualcomm Iris VPU 3.3** 补齐双管线配置与原厂 QoS 寄存器预设，搭配 [`radxa-pkg/qcom-va-driver`](https://github.com/radxa-pkg/qcom-va-driver) 打通 **Firefox / mpv / FFmpeg / GStreamer** 的零拷贝硬件解码。
  - 真机实测 4K60（H.264 / HEVC 8&10-bit / VP9 / AV1）硬解可达 **135–198 FPS**；Firefox 在线播放 4K 视频时，解码进程 CPU 占用从软解的 `158%` 降至 **`~8%`**。
- **小米焦点触控笔（`P81c`）全功能绘画体验**：
  - **8192 级压感 + 三侧键 + 70° 倾角**：零外部依赖纯 Python 蓝牙直连桥接（[`dualboot/focus_pen_ble.py`](dualboot/focus_pen_ble.py)），自动命名为 `Xiaomi Focus Pen`；倾角直接从屏幕触控帧实时解算。
  - **开箱即用的数位板逻辑**：KDE Plasma 6 绝对定位 + 悬停侧键映射（下键=右键、上键=中键平移、焦点键=`Ctrl+Z` 撤销），已在 **Krita 6** 实测流畅绘画。
  - **磁吸无线充 + 桌面电量小组件**（[`rootfs/pen_charger/`](rootfs/pen_charger/)）：吸在平板侧边自动开启 Qi 无线充电，任务栏实时显示笔电量和充电功率。
- **原装磁吸键盘 & 触控板完整适配**：
  - 打通硬件级 MiAuth 认证（QTEE 5.2.0 + RPMB），彻底解决官方磁吸键盘 8~10 分钟自动断连问题；
  - 支持 **100 级原生背光**（KDE 托盘「亮度与色彩」直接拖动调节）、顶排多媒体快捷键、合盖自动息屏 / 开盖自动亮屏，以及休眠唤醒后自动重连。

---

## 📊 硬件适配状态

| 子系统 | 硬件 / 芯片 | 状态 | 说明 |
| --- | --- | :---: | --- |
| **SoC / 时钟 / 总线** | Qualcomm SM8635 (`cliffs`) | ✅ 正常 | GCC、RPMh、TLMM、IOMMU、UFS 深度休眠（`spm_lvl=5` / `rpm_lvl=5`）、CPU 三簇被动温控降频（`75/78°C` `cpufreq` cooling maps）、`zstd` ZRAM，以及启动时自动继承 Bootloader FDT 内存映射（单内核通吃 8G/12G/16G 机型） |
| **屏幕显示** | 3200×2136 (3:2) @ 120Hz 双 DSI DSC 1.1 | ✅ 正常 | 4nm PHY 同步、双 KTZ8866 背光、启动时自动识别天马 / 华星面板 |
| **GPU 图形加速** | Adreno 735 (`gen71100`) | ✅ 正常 | Mesa Freedreno + Vulkan（`vulkan-freedreno`），KDE 6 Wayland 流畅渲染 |
| **触摸屏** | Novatek NT36532 (SPI TDDI) | ✅ 正常 | 多点触控，息屏/休眠唤醒正常 |
| **焦点触控笔（`P81c`）** | NT36532 THP + BLE L2CAP ATT | ✅ 正常 | 8192 级压感、70° 倾角、三侧键、悬停直触 |
| **触控笔磁吸无线充** | Qualcomm PMIC GLINK OEM | ✅ 正常 | 吸附自动充、电量 `pen_soc`、功率遥测、KDE 6 面板小组件；支持第三方磁吸壳防干扰自动复充 |
| **磁吸键盘 & 触控板** | Nanosic WN8030 (I2C) + WN8012 | ✅ 正常 | 全键位、多点触控板、100 级背光、多媒体键、合盖息屏、QTEE MiAuth |
| **Wi-Fi / 蓝牙** | Qualcomm WCN7850 | ✅ 正常 | Wi-Fi 7（`ath12k`）+ 蓝牙 5.4（`hci_qca`），已根治 S3 深睡蓝牙 D 状态死锁与唤醒卡顿 |
| **音频外放** | 四扬声器 AW88261 + AudioReach | ✅ 正常 | `QUINARY_MI2S_RX`，PipeWire + WirePlumber + UCM2 |
| **内置麦克风** | WCD9395（`AMIC1 + AMIC3`）+ SoundWire `swr2` | 🔧 待实听验收 | 硬件链路与 AudioReach `TX_CODEC_DMA_TX_3` / UCM2 已打通（`<swr2 1>`），实测环回有信号，待亲耳试听验收音质与增益 |
| **后置摄像头** | 50MP Samsung `S5KJN1` + SM8635 CAMSS | ✅ 正常 | `4080×3072 @ 30fps` 彩色直出（`libcamera` SoftISP + `kamoso` 拍照/录像） |
| **前置摄像头** | 32MP OmniVision `OV32D40` + SM8635 CAMSS | ✅ 正常 | 自研主线 V4L2 驱动 + `CAM_CC_CAMNOC_AXI_NRT_CLK` / `CSIPHY4` AON 复用；冷启实测 `3264×1836 @ 30fps`、`3264×2448 @ 30fps`、`6528×4896 (32MP) @ 10fps` 彩色直出，前后摄切换正常 |
| **ADSP 传感器** | `lsm6dso` 加速度 / `stk3bcx` 光感 / `qmc6308` 磁力计 | ✅ 正常 | 补丁版 `hexagonrpcd`（休眠自动重启）+ `iio-sensor-proxy`；状态栏小组件集成旋转锁、平滑自动亮度（兼容 KDE `DimDisplay` 防卡暗）、环境键盘背光、动态息屏时长及「☕ 后台保活（息屏不休眠）」开关 |
| **USB-C / 视频输出** | QMP PHY + WCD9395 USBSS | ✅ 正常 | USB3、USB 调试网卡（`172.16.42.1`）、`ttyGS0` 串口、DP0 AltMode |
| **视频硬解 / 编码** | Qualcomm Iris VPU 3.3 (2-pipe) | ✅ 正常 | V4L2 M2M + `qcom-va-driver` VA-API 零拷贝（4K60 H.264/HEVC 8&10-bit/VP9/AV1 ~135–198 FPS，1080p60 硬编 ~345 FPS） |
| **电池 / 供电** | `qcom-battmgr` / PMIC GLINK | ✅ 正常 | 电量计、USB/无线电源状态、已修充电电流符号（KDE 充电图标正常）；自动解锁**小米原厂 67W `PD_PPS` + 双电荷泵快充**（`apdo_max=67W`、`icl=6.10A`，亮屏实测 **28%→100% 耗时 58 分钟** / `Full` 62.9 分钟，低电量峰值净充 **`+35.92W`** / `9.10A`，全程电池最高仅 **`37.2°C`**，非小米头自动回落 24W 标准 PD）；已实测**空电自动关机 → 红灯预充 → ABL 慢充抬压 → 自动开机进 Linux 并秒握 67W 快充**无损恢复；已开放硬件旁路供电开关接口（`muyu-power-mode.py bypass on|off|toggle` / `127.0.0.1:18732/bypass_charging?v=on|off|toggle`，底层锁定 `thermal_level=15` 退出电荷泵由 PMIC Buck 直供整机，不预制 UI，便于按需接入自定义策略） |
| **侧边电源键指纹** | FPC 电容指纹 + QTEE `fpcmuy` TA | ⚠️ 实验性（尚不稳定） | 已打通 `vreg_l15b_3p3` + `GPIO 55/117` + KeyMint/Gatekeeper HAT 录入、加密模板持久化与原生 `net.reactivated.Fprint` D-Bus 守护进程（[`userspace/muyu-fprintd/`](userspace/muyu-fprintd/)），可配合 KDE 6 锁屏与 `sudo` 使用，但目前尚不稳定，建议保留密码兜底 |
| **线性马达** | — | ⏳ 未适配 | 线性马达暂未点亮 |
| **红外遥控** | — | ⏳ 未适配 | 不是真有人用平板红外遥控吗 😂 |

---

## 🗺️ TODO 列表

- [ ] **内置麦克风实听验收与调音**：硬件链路（WCD9395 `AMIC1 + AMIC3` + `<&swr2 1>` + AudioReach `MultiMedia3 Capture`）已打通，待通过 `krecorder` 实听回放并微调 `rootfs/ucm2/HiFi.conf` 增益/阵列。
- [x] **后置 50MP 摄像头（`S5KJN1`）**：已通过 SM8635 CAMSS/CAMCC + `libcamera` SoftISP + `kamoso` 实现默认彩色 `4080×3072 @ 30fps` 拍照与录像。
- [x] **ADSP SSC 传感器（自动旋转 / 自动亮度 / 自动键盘背光）**：已通过补丁版 `hexagonrpcd` + `iio-sensor-proxy` 接入加速度计、环境光与磁力计，并在 KDE 面板小组件中集成旋转锁、平滑自动亮度（含息屏/休眠状态机修复）与 4 档环境键盘背光。
- [x] **S3 深睡蓝牙唤醒卡顿修复**：已移除竞态轮询并加 `flock` 串行化，实测 `rtcwake -m mem` 瞬时冻结/唤醒零卡顿。
- [ ] **USB Gadget 永久切 CDC-ECM & Host 一键切换**：已验证 `ecm.usb0`（~25 MB/s 零错包）彻底解决 macOS USB-NCM 大流量卡死，后续将 `dualboot/build_phase3_initramfs.sh` 默认切换为 `ecm.usb0` 并提供桌面 Host/Gadget 一键切换。
- [x] **原厂充电器充电功率测试**：已实测小米原厂 67W 充电器在主线 Linux 下握手标准 USB-PD `9V / 1.5A`（USB 输入峰值 `12.4W`，亮屏电池净充 `~5.8W`，电池温升温和 `27.6→29.0°C`；未启用小米私有 PPS 电荷泵快充）。
- [x] **突破 12W PD 限流 / 小米 67W 满血快充与空电冷启验证**：通过 PMIC GLINK 自动下发原厂双电芯认证（`XM_PROP_AUTHENTIC` / `SLAVE_AUTHENTIC`）+ 小米 UVDM 认证（`XM_PROP_VDM_CMD_VERIFIED (0x19)` + `pd_verified (0x1f)`），已成功在主线 Linux 下点亮**小米原厂 67W `PD_PPS`（`11V/6.1A` APDO + 双 SMB1393 2:1 电荷泵均流）**；亮屏开机实测 **28% → 100% 用时 58 分钟**（`Full` 停充 `62.9 min`，28%→80% 仅 `39.2 min`），5% 低电量峰值电池净充 **`+35.92W`**（`9.10A @ 3.95V`），40%–80% 稳态均值 `~24W` / 峰值 `~29W`，全程电池最高仅 **`37.2°C`**；并已通过**空电自动关机 → 红灯硬件预充（~2 min）→ ABL 慢充抬压（~7–8 min）→ 自动开机进入 Slot B 主线 Linux 并 10 秒内恢复 67W `PD_PPS` 快充**全链路无损验证；非小米普通 PD 头自动通过 `input_suspend` 脉冲解锁满血 `9V/3A`（`~24W`）；同时修复了 `BATT_CURR_NOW` 符号反置导致的 KDE 电池充电图标异常。
- [x] **高负载温控与内存防 OOM 优化**：在 DTS 中为 `cpu0`–`cpu7` 补齐 `#cooling-cells = <2>` 及三簇被动温控降频策略（`75°C / 78°C / 78°C` 绑定 `cpufreq-cpu0/3/7`），内核内置 `CONFIG_ZRAM` + `zstd` 压缩后端，用户态默认配置 6 GiB ZRAM 防止编译/全量单测 OOM。
- [x] **前置 32MP 摄像头（`OV32D40`）**：新增主线 `ov32d40` 驱动、补齐 `GCC_QUPV3_WRAP2_S0_CLK` / `qup1_se0` / `CSIPHY4` AON mux 与 VFE `camnoc_nrt_axi` 时钟，冷启验证 `3264×1836 @ 30fps`、`3264×2448 @ 30fps`、`6528×4896 @ 10fps` 彩色直出，前后摄无缝切换。
- [x] **UFS 深度休眠（`spm_lvl=5` / `rpm_lvl=5`）**：在 `drivers/ufs/host/ufs-qcom.c` 原生启用 `UFS_PM_LVL_5` 并移除 initramfs 的 `spm_lvl=1` 覆写，休眠功耗与唤醒恢复稳定。
- [ ] **深度休眠（`deep`）进阶低功耗卸载**：已完成 WCN7850 硬件 WoWLAN、Nanosic 键盘唤醒、NT36532 双击亮屏（LPWG）调研，后续按需开启。
- [ ] **平板模式（键盘 360° 反折防误触）**：背部霍尔传感器（`GPIO 100` → `SW_TABLET_MODE`）已接入 DTS，待实机反折验证。
- [ ] **长时间稳定性验证**：覆盖高负载、频繁休眠唤醒、外接 DP 显示器等场景的持续稳定性测试。
- [ ] **侧边指纹识别稳定性优化**：已实现 `fpcmuy` QTEE + KeyMint/Gatekeeper HAT 录入/验证及 [`muyu-fprintd`](userspace/muyu-fprintd/) D-Bus 守护进程，当前使用尚不稳定，后续继续打磨深睡唤醒恢复与锁屏交互体验。

---

## 🛠️ 操作指南与延伸文档

完整的固件提取、内核编译、Arch Linux ARM 根文件系统构建、A/B 双系统无损分区部署与救砖兜底步骤，请直接阅读独立指南：

- 📘 **[完整构建与双系统部署指南 (`docs/INSTALL_GUIDE.md`)](docs/INSTALL_GUIDE.md)** — 从零到一键双向切换的完整实操手册（含分区安全注意事项与 Fastboot 恢复命令）。
- 🔧 **[疑难排障与修复记录 (`docs/TROUBLESHOOTING.md`)](docs/TROUBLESHOOTING.md)** — Iris VPU 3.3 4K60 VA-API 零拷贝、DPMS 息屏触控与磁吸键盘恢复、键盘背光、双 KTZ8866 息屏防闪花等完整排障实录。

> **⚠️ 固件声明**：高通与小米原厂闭源固件不包含在本仓库中，需按指南从你自己的设备原厂分区提取。

---

## 📁 仓库目录结构

```text
.
├── README.md                             # 简体中文说明（本文件）
├── README_EN.md                          # English README
├── docs/
│   ├── INSTALL_GUIDE.md                  # 完整构建与双系统部署指南
│   ├── TROUBLESHOOTING.md                # 硬件解码、待机修复、键盘背光与息屏防闪花排障实录
│   ├── images/                           # 文档展示截图
│   └── device-info/                      # 原厂 6.1 内核配置参考
├── kernel/                               # 主线 Linux 7.4-rc3 内核构建与补丁集
│   ├── patches/                          # 40 个主线 Linux 7.4-rc3 补丁 (0001..0040)
│   ├── Dockerfile                        # 原生 ARM64 GCC 内核编译容器
│   ├── build_kernel.sh                   # 内核构建脚本
│   ├── build_initramfs.sh                # 最小 initramfs 构建脚本
│   ├── pack_bootimg.py                   # Android Boot Image v4 打包脚本
│   ├── muyu_bringup.config               # 最小点亮内核配置片段
│   └── muyu_slim.config                  # 精简生产内核配置（Image < 64 MiB）
├── dualboot/                             # 独立 A/B 双系统与外设桥接工具
│   ├── build_phase3_initramfs.sh         # 独立双系统 switch_root initramfs 脚本
│   ├── build_ubuntu_rootfs.sh            # 可选 Ubuntu 24.04 rootfs 构建脚本
│   ├── focus_pen_ble.py                  # 原生 L2CAP ATT 焦点笔压感/侧键桥接服务
│   ├── setup_dualboot_disk.py            # UFS LUN 0 无损分区切分脚本 (userdata + linux)
│   ├── switch-slot.c                     # 静态编译 ARM64 A/B 槽位切换器 (LUN0/LUN4/UFS BSG)
│   ├── switch-slot.py                    # A/B 槽位切换器 Python 参考实现
│   └── muyu-linux-tile/                  # HyperOS 快捷控制中心磁贴源码
└── rootfs/                               # Arch Linux ARM + KDE Plasma 6 系统定制
    ├── build_arch_kde6.sh                # 一键可复现 Arch Linux ARM + KDE Plasma 6 构建脚本
    ├── muyu-hyperos-icon.png             # 「切换回 HyperOS」自定义桌面图标
    ├── ucm2/                             # 四扬声器 ALSA UCM2 配置
    └── pen_charger/
        ├── muyu-pen-charger.py           # 磁吸无线充守护进程 + 本地 JSON API
        └── org.muyu.pencharger/          # KDE Plasma 6 原生面板小组件 (QML)
```

---

## 🙏 致谢

- **[map220v](https://github.com/map220v)** — `hid-nanosic-wn8030` 磁吸键盘驱动与 `sheng_devauth` QTEE 认证方案。
- **[radxa-pkg/qcom-va-driver](https://github.com/radxa-pkg/qcom-va-driver)** — 高通 Iris VPU 用户态 VA-API 零拷贝驱动与内核 HFI/V4L2 补丁参考。
- **[UniXNU/UniXNU-sheng](https://github.com/UniXNU/UniXNU-sheng)** & **[ianchb/sm8550-mainline](https://github.com/ianchb/sm8550-mainline)** — Nanosic WN8030 背光协议（`0x23`）与 Consumer Control 多媒体键参考。
- **[sonicepro/Linux-xiaomi-sheng](https://github.com/sonicepro/Linux-xiaomi-sheng)** — 小米平板 6S Pro Linux 打包与 `devauth` 集成参考。
- **Junjie Cao** — 上游 `panel-novatek-nt36532.c` 面板驱动框架参考。
- **高通与 Linux 主线社区** — SM8635/SM8650 底层驱动、`qcomtee`、`ath12k`、Freedreno/Mesa 及 AudioReach。
- **Arch Linux ARM & KDE Plasma** — 极客友好的 ARM64 桌面生态。

---

## 📜 开源协议

- 本仓库根目录附带完整 [`LICENSE`](LICENSE)（**GNU General Public License v2.0**）。
- 内核驱动补丁（`kernel/patches/`）遵循 Linux 内核原文件协议（驱动程序为 **GPL-2.0-only**，设备树 `.dts` 为 **BSD-3-Clause**，dt-bindings 头文件为 **GPL-2.0-only OR BSD-2-Clause**）。
- 仓库内的用户态脚本、工具与 KDE 面板小组件除非另有说明，均遵循 **GPL-2.0-or-later** 协议。
