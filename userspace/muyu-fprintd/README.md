# `muyu-fprintd` — 小米平板 7 Pro 侧边指纹守护进程（实验性 / 尚不稳定）

> [!WARNING]
> **当前状态：实验性（尚不稳定）**  
> 本守护进程已打通侧边电源键 FPC 电容指纹的供电（`vreg_l15b_3p3`）、GPIO（`GPIO 55` 复位 / `GPIO 117` 中断）、QTEE 5.2.0 `fpcmuy` TA、KeyMint 5.3.5 + Gatekeeper 硬件鉴权令牌（HAT）及 `net.reactivated.Fprint` D-Bus 协议，但目前仍处于早期实验阶段，在深度休眠恢复、频繁锁屏/多用户场景或与磁吸键盘鉴权并发时可能存在边缘状态异常，**请务必始终保留密码登录作为兜底**。

## 工作原理
1. **硬件链路**：内核补丁 `0033` 启用 `vreg_l15b_3p3`（3.3V），用户态通过 `/dev/gpiochip*`（TLMM `GPIO 55` / `GPIO 117`）复位与监听手指触碰中断，并通过 `libqcomtee` / `libminkadaptor` 加载 `/usr/lib/firmware/qcom/sm8635/muyu/fpcmuy.mbn`。
2. **TrustZone 鉴权**：录入新指纹时短暂启用 `librpmbservice`（~150ms），与预加载的 `keymaster64` 完成 `0x2706` → `0x2707` → `0x205`（注入封装 HMAC 密钥）及 Gatekeeper `0x21001` / `0x21002`（签发 69 字节 `hw_auth_token_t`），随后立即释放 RPMB 通道以避免与磁吸键盘 `xiaomi_devauth` 冲突。
3. **模板持久化**：加密模板数据库保存在 `/var/lib/muyu-fp/user_0.db`（权限 `0600`），仅可由本机 QTEE 解密。
4. **D-Bus 接口**：实现标准 `net.reactivated.Fprint.Manager` 与 `net.reactivated.Fprint.Device`，可直接配合 `fprintd` 的 `pam_fprintd.so`、`fprintd-list` / `fprintd-enroll` / `fprintd-verify` 与 KDE Plasma 6 锁屏使用。

## 编译与安装（在平板 Arch Linux 上）

1. 先按 [`docs/INSTALL_GUIDE.md`](../../docs/INSTALL_GUIDE.md) 提取并合并 `fpcmuy.mbn` 至 `/usr/lib/firmware/qcom/sm8635/muyu/fpcmuy.mbn`。
2. 安装 `fprintd`（用于提供 `pam_fprintd.so`、D-Bus 策略及命令行工具）：
   ```bash
   sudo pacman -S --needed fprintd
   ```
3. 复用 [`dualboot/sheng_devauth`](../../dualboot/sheng_devauth) 中的 QTEE 头文件与静态库编译 `muyu-fprintd`：
   ```bash
   gcc -O2 -Wall -Wextra -o /usr/local/bin/muyu-fprintd \
     userspace/muyu-fprintd/muyu-fprintd.c \
     -Idualboot/sheng_devauth/minkipc -Idualboot/sheng_devauth/idl \
     -Ldualboot/sheng_devauth/libs \
     -lrpmbservice -lminkadaptor -lqcomtee -lqcbor -lsystemd -lpthread
   ```
4. 安装 systemd 服务覆盖原生 `fprintd.service` 并启动：
   ```bash
   sudo install -m 644 userspace/muyu-fprintd/fprintd.service /etc/systemd/system/fprintd.service
   sudo systemctl daemon-reload
   sudo systemctl enable --now fprintd.service
   ```
5. 录入与验证：
   ```bash
   fprintd-enroll
   fprintd-verify
   ```
6. **PAM 集成（可选）**：
   - KDE Plasma 6 锁屏自带 `/usr/lib/pam.d/kde-fingerprint`，启动 `fprintd.service` 后自动生效；
   - 如需 `sudo` / `polkit-1` 支持，可在 `/etc/pam.d/sudo`（及 `/etc/pam.d/polkit-1`）首条 `auth` 之前加入：
     ```
     auth sufficient pam_fprintd.so
     ```
