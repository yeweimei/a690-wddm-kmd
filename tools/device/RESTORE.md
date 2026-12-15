# MateBook (Adreno 690 / SC8280XP) 设备备份与恢复说明

备份脚本：`tools/device/backup-device.ps1`（只读采集 + 本地落盘备份，不安装/卸载/禁用任何驱动，不修改注册表或 Vulkan 文件）。
本文件描述如何采集，以及需要回退时的手动恢复步骤。**恢复动作均需人工确认后执行，且在执行前保留当前状态快照。**

## 1. 采集备份

### 1.1 在 MateBook 本机（管理员 PowerShell）

```powershell
# 默认输出到 repo 的 device-dump/（脚本位于 tools/device/ 时）或 %USERPROFILE%\a690-device-backup
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\device\backup-device.ps1

# 指定目录
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\device\backup-device.ps1 -OutputDir D:\device-dump
```

### 1.2 通过 SSH（从 Linux 开发机）

```bash
tools/device/collect-device-dump.sh
```

脚本会把 `backup-device.ps1` 传到 MateBook，远程执行到
`C:\Users\huawei\a690-device-backup\matebook-<timestamp>`，再把该目录拉回
`device-dump/`（大文件 >20MB 不传，仅留清单/哈希）。

### 1.3 备份内容

| 路径 | 内容 |
|---|---|
| `host/host-info.txt` | 主机/OS/SecureBoot/testsigning/磁盘/系统还原点/WinRE |
| `host/bcd.txt` | `bcdedit /enum {current}` 原文 |
| `host/pnputil-enum-drivers.txt` | 全部第三方驱动包（oemNN.inf）清单 |
| `pnp/gpu-pnp.txt` | GPU PnP 属性、Win32_VideoController、SignedDriver、`pnputil /resources`（IRQ/内存窗口） |
| `pnp/gpu-enum.reg` | `HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\VEN_QCOM&DEV_0636...`（含 LogConf/BootConfig/AllocConfig） |
| `registry/display-class.reg` | `{4d36e968-...}` 显示类键（0000/0001 实例，含 VulkanDriverName/OpenCLDriverName/InfPath） |
| `registry/qcdx-service.reg` | `HKLM\SYSTEM\CurrentControlSet\Services\QCDX` |
| `registry/vulkan-khronos.reg` / `vulkan-khronos-state.txt` | Vulkan ICD/Layer 注册表 |
| `driverstore/<pkg>/...` | `qcdx8280*` + `qcdxext_qrd8280*` 包内 ≤20MB 文件原样副本 |
| `driverstore-files.csv` | 每文件：包名、相对路径、大小、时间、文件版本、SHA256、是否复制、备注 |
| `driverstore-packages.csv` | 各包汇总 |
| `vulkan/turnip/vulkan/*` | Turnip 安装树（`vulkan_freedreno.dll`、`.bak`、`turnip_icd.json`、启动 cmd） |
| `vulkan/icd/...` | `qcom_vk_stock` / `C:\qcvk` 的 JSON（二进制仅记录哈希） |
| `vulkan-files.csv` | 所有 Vulkan 相关文件（Turnip/stock/loader）路径、大小、版本、SHA256 |
| `manifest.json` | 全量索引，包括大文件（`qcdxwsaum.img` 等）的路径/大小/SHA256 |
| `backup-check.txt` | 自检结果（副本完整性） |

> 大文件（默认 >20MB，如 `qcdxwsaum.img` 153 MB、`qcgpuarm64xcompilercore.so` 等）**只记录路径/大小/SHA256，不复制**。
> 需要整包原件时，直接从 DriverStore 或厂商驱动安装包重新获取，并用 CSV 中的 SHA256 校验。

## 2. 恢复前置检查

1. 确认 `host/host-info.txt` 中的 `SecureBoot=False`、`testsigning=Yes` 与备份时一致；若做过改动需先恢复 BCD：
   ```powershell
   bcdedit /set testsigning on
   bcdedit /set nointegritychecks off
   ```
   并用 `Confirm-SecureBootUEFI` / UEFI 设置确认 Secure Boot 关闭。
2. 确认 `C:\Windows\System32\DriverStore\FileRepository\qcdx8280-2026.inf_arm64_72d6003ed059a4bc` 仍存在（即使被自研驱动替代，DriverStore 包通常仍在）。
3. 备份当前状态（再次运行一次 `backup-device.ps1` 到新时间戳目录）以便回滚回滚。
4. 确认有本地控制台、WinRE 可用（`reagentc /info` 显示 Enabled）。当前备份时**没有系统还原点**，首次替换驱动前应先手工创建：
   ```powershell
   Enable-ComputerRestore -Drive C:\   # 若系统保护未开启
   Checkpoint-Computer -Description "pre-a690-kmd" -RestorePointType MODIFY_SETTINGS
   ```

## 3. 恢复场景

### 场景 A：自研 KMD 已安装，要切回高通官方驱动（首选路径）

优先用 DriverStore 里现有的官方包重新绑定，不需要重装 exe：

```powershell
# 查看设备与驱动
pnputil /enum-devices /instanceid "ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0"

# 方案 A1：用 pnputil 重新添加/绑定官方 INF（oem161.inf 或备份包 INF）
pnputil /add-driver "C:\Windows\System32\DriverStore\FileRepository\qcdx8280-2026.inf_arm64_72d6003ed059a4bc\qcdx8280-2026.inf" /install
# 若设备仍绑定自研驱动，强制更新到指定 INF：
pnputil /update-driver /instanceid "ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0" "C:\Windows\System32\DriverStore\FileRepository\qcdx8280-2026.inf_arm64_72d6003ed059a4bc\qcdx8280-2026.inf"
```

`pnputil /add-driver` 语法在部分系统版本上无 `/install` 与 `/update-driver`，可用：
```powershell
pnputil /add-driver <inf> /install
```
或设备管理器 → 显示适配器 → 更新驱动程序 → 浏览计算机 → 从列表选择
`Qualcomm(R) Adreno(TM) 8cx Gen 3 (oem161.inf)`。完成后重启。

### 场景 B：DriverStore 官方包损坏/被删

用备份目录重新注入（备份中 ≤20MB 文件齐全；>20MB 文件如 `qcdxwsaum.img` 未复制，需从原始厂商包补齐）：

1. 把 `device-dump/matebook-*/driverstore/qcdx8280-2026.inf_arm64_72d6003ed059a4bc/` 复制到临时目录（如 `C:\qcdx-restore\`）。
2. 从厂商驱动包/DriverStore 另一副本取回大文件，核对 `driverstore-files.csv` 中的 SHA256。
3. 补全后：
   ```powershell
   pnputil /add-driver "C:\qcdx-restore\qcdx8280-2026.inf" /install
   ```
   该目录包含 `qcdx8280-2026.cat` 签名目录文件，保持与原包一致。

### 场景 C：注册表状态被改坏（离线/风险最高）

仅在确认驱动绑定键被改错、或 Vulkan ICD 注册项丢失时使用：

- Vulkan ICD 注册项（在线导入即可）：
  ```powershell
  reg import device-dump\matebook-*\registry\vulkan-khronos.reg
  ```
  恢复后应为：
  - `HKLM\SOFTWARE\Khronos\Vulkan\Drivers` 下存在 `C:\qcvk\qcvk_icd_arm64x.json`（官方）与 `C:\Program Files\Turnip\vulkan\turnip_icd.json`（Turnip，按需）。
  - `ImplicitLayers` 为 Steam Overlay / Fossilize 两项。
- 显示类键 `display-class.reg`、`QCDX` 服务键、`gpu-enum.reg`：**不要在线整键导入**（含设备实例状态/资源分配）。只应在 WinRE 离线加载 SYSTEM hive 时按需比对/恢复，并在操作前备份当前 hive（`reg save`）。一般优先用场景 A 的 PnP 重新绑定替代注册表导入。

### 场景 D：Turnip Vulkan 文件

备份 `vulkan/turnip/vulkan/` 下保存了当前 `vulkan_freedreno.dll`、`vulkan_freedreno.dll.bak`、`turnip_icd.json`。
恢复时先关闭占用 Vulkan 的程序，再复制回 `C:\Program Files\Turnip\vulkan\` 并核对 `vulkan-files.csv` 中的 SHA256：

```powershell
Copy-Item <backup>\vulkan\turnip\vulkan\vulkan_freedreno.dll 'C:\Program Files\Turnip\vulkan\vulkan_freedreno.dll' -Force
Copy-Item <backup>\vulkan\turnip\vulkan\turnip_icd.json 'C:\Program Files\Turnip\vulkan\turnip_icd.json' -Force
```

官方 stock ICD 位于 `C:\Windows\System32\qcom_vk_stock\`（注册项指向 `C:\qcvk\qcvk_icd_arm64x.json`），备份中仅含其 JSON 与哈希；如需恢复二进制，从官方驱动包或 DriverStore 的 `qcvkarm64x*.dll` 复制并校验哈希。

### 场景 E：无法进入桌面

1. 通过 WinRE（`reagentc /info` 确认已启用）或 WinPE U 盘启动。
2. 离线以场景 C 的注册表/场景 B 的 INF 重新注入官方驱动，或在 WinRE 中把 `C:\Windows\System32\DriverStore\FileRepository\qcdx8280-2026.inf_arm64_72d6003ed059a4bc` 保持原样后用 `pnputil` 离线绑定。
3. 若自研驱动导致启动失败，可在 WinRE 中 `dism /image:C:\ /remove-driver /driver:<oemNN.inf>` 移除自研驱动包，重启后系统会回落到已安装的官方 qcdx 驱动。

## 4. 恢复后验证

- `pnputil /enum-devices /instanceid "ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0"`：状态“已启动”，驱动 `oem161.inf`，扩展 `oem85.inf`。
- `Get-CimInstance Win32_VideoController`：`DriverVersion=30.0.4375.5500`，`InfFilename=oem161.inf`。
- `Get-Service QCDX` 运行；事件日志无 `Display`/`QCDX` 错误。
- 分辨率/刷新率正常（1600x2560，最高 120Hz），设备管理器无黄色感叹号。
- Vulkan：`vulkaninfo --summary` 能看到设备；`HKLM\SOFTWARE\Khronos\Vulkan\Drivers` 与预期一致。

## 5. 已知风险与缺口

- 备份时系统**没有系统还原点**（`Get-ComputerRestorePoint` 为空），仅 WinRE 可用；首次改驱动前必须手工建还原点。
- `C:\Windows\System32\qcom_vk_stock\` 与 `C:\qcvk\` 中的大二进制未复制，仅记录哈希；恢复需从原包获取。
- >20MB 的驱动文件（`qcdxwsaum.img` 等）未复制，完整重装依赖厂商安装包或 DriverStore 现有包仍在。
- 备份不包含 BitLocker 恢复密钥 / UEFI 固件设置 / 驱动签名证书私钥等系统级秘密；如需重装系统请另行准备。
- SSH 远程执行需管理员会话；非管理员运行会导致 DriverStore 读取与 reg export 部分失败（脚本会警告并在 `host-info.txt` 记录）。
