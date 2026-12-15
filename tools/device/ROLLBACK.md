# MateBook 测试机最小回滚说明

本测试机为纯测试机（数据不重要，最坏情况可重装 Windows 11 ARM64）。
未做完整驱动包备份；此文档只列最小回滚路径。

## 当前基线

- GPU：`ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0`
- 官方驱动：`oem161.inf` / `qcdx8280-2026.inf_arm64_72d6003ed059a4bc`，版本 `30.0.4375.5500`
- 安全状态：`SecureBoot=False`，`testsigning=Yes`
- 系统还原点：无；WinRE：Enabled

## 1. 自研 KMD 替换后要切回官方驱动

```powershell
$id = 'ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0'
$inf = 'C:\Windows\System32\DriverStore\FileRepository\qcdx8280-2026.inf_arm64_72d6003ed059a4bc\qcdx8280-2026.inf'

pnputil /enum-devices /instanceid "$id"
pnputil /add-driver "$inf" /install
# 若设备仍绑定自研驱动：
pnputil /update-driver /instanceid "$id" "$inf"
# 或设备管理器 → 显示适配器 → 更新驱动程序 → 从列表选择 Qualcomm(R) Adreno(TM) 8cx Gen 3
# 完成后重启
```

## 2. 无法进入桌面

- WinRE（已 Enabled）或 WinPE 启动，移除自研驱动包后重启，系统回落到已安装的官方 `qcdx` 驱动：
  ```powershell
  dism /image:C:\ /remove-driver /driver:<oemNN.inf>
  ```
- 仍不行：用官方驱动安装包重装，或直接重装系统（测试机允许）。

## 3. Vulkan / Turnip 回退

- 恢复备份的原版 Turnip DLL：
  ```powershell
  Copy-Item 'C:\Program Files\Turnip\vulkan\vulkan_freedreno.dll.bak' 'C:\Program Files\Turnip\vulkan\vulkan_freedreno.dll' -Force
  ```
- 或移除 Turnip ICD 注册项：
  ```powershell
  reg delete "HKLM\SOFTWARE\Khronos\Vulkan\Drivers" /v "C:\Program Files\Turnip\vulkan\turnip_icd.json" /f
  ```
- 官方/stock ICD 位于 `C:\Windows\System32\qcom_vk_stock\`，显示类键 `VulkanDriverName` 指向 `C:\Windows\system32\qcom_vk_stock\qcvk_icd_arm64x.json`。

## 4. 回滚后验证

```powershell
pnputil /enum-devices /instanceid "ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0"
Get-CimInstance Win32_VideoController | Select Name,DriverVersion,InfFilename
vulkaninfo --summary
```

期望：设备“已启动”、驱动 `oem161.inf`、版本 `30.0.4375.5500`；无黄色感叹号；分辨率正常（1600×2560）。
