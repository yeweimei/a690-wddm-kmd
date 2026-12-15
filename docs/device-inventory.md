# MateBook 测试机设备清单（Adreno 690 / SC8280XP）

> 采集时间：2026-12-16 01:10–01:15（Asia/Shanghai），经只读 SSH 会话采集。
> 采集后测试机在 Tailscale 上离线（`desktop-5sit3el` 最后在线 01:12 左右），以下为离线前读到的实际数据；未复制任何驱动文件/未做完整备份。
> 复采方式：`tools/device/collect-inventory.ps1`（只读、仅 stdout）。回滚见 `tools/device/ROLLBACK.md`。

## 1. 主机与安全状态

| 项目 | 值 |
|---|---|
| 主机名 | `DESKTOP-5SIT3EL` |
| 登录用户 | `desktop-5sit3el\huawei`（管理员会话） |
| OS | Microsoft Windows 11 专业版 Insider Preview 10.0.29728，Build 29728，ARM 64 |
| 设备 | HUAWEI MateBook E Go 2023（SC8280XP / Snapdragon 8cx Gen 3 / Adreno 690） |
| Secure Boot | **False**（关闭） |
| `testsigning` | **Yes** |
| `hypervisorlaunchtype` | Auto（未启用 `nointegritychecks`） |
| Windows RE | Enabled（`\\?\GLOBALROOT\device\harddisk0\partition6\Recovery\WindowsRE`，版本 10.0.29728.1002） |
| 系统还原点 | **无**（`Get-ComputerRestorePoint` 为空） |
| C: 空间 | 已用 241.54 GB / 可用 215.09 GB |

## 2. GPU PnP 与驱动绑定

- **PnP ID**：`ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0`
- 设备名：`Qualcomm(R) Adreno(TM) 8cx Gen 3`（Adreno 690）
- 状态：OK / `CM_PROB_NONE`，已启动；服务 `QCDX`
- HardwareID：
  - `ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823`
  - `ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280`
  - `ACPI\VEN_QCOM&DEV_0636&CLS_0003&SUBCLS_0000&PI_00`
  - `ACPI\VEN_QCOM&DEV_0636&CLS_0003&SUBCLS_0000`、`ACPI\QCOM0636`、`*QCOM0636`
- CompatibleID：`ACPI\VEN_QCOM&DEV_0636&REV_1823`、`ACPI\VEN_QCOM&DEV_0636` 等
- ACPI 路径：`\_SB.GPU0` / `ACPI(_SB_)#ACPI(GPU0)`；父设备 `ACPI_HAL\PNP0C08\0`
- 驱动：
  - 版本 **30.0.4375.5500**，日期 2026-09-28，Provider `QCOM`
  - INF：`oem161.inf`，Section `QCDX_Inst_Base`；扩展 INF：`oem85.inf`（`QCDX_Inst_Ext_8280.NT`）
  - 注册键：`{4d36e968-e325-11ce-bfc1-08002be10318}\0001`（FeatureScore 209）
  - 绑定 DriverStore 包：`qcdx8280-2026.inf_arm64_72d6003ed059a4bc`
- 显示模式：1600×2560 @ 60 Hz（当前），最大 120 Hz；`AdapterString=Adreno 690`，`BiosString=Version 63.23`
- 类键中的 Vulkan/OpenCL 路径：
  - `VulkanDriverName`：`C:\WINDOWS\system32\qcom_vk_stock\qcvk_icd_arm64x.json`
  - `OpenCLDriverName`：`C:\WINDOWS\system32\qcom_ocl2026\OpenCL_adreno.dll`
  - `AcpiBaseFile`：`qcdxkmbase8280.bin`
  - `AcpiExtFile`：`C:\WINDOWS\System32\DriverStore\FileRepository\qcdxext_qrd8280.inf_arm64_f0650b625834e609\qcdxkmext8280_QRD.bin`
- QCDX 服务：`ImagePath=\SystemRoot\System32\DriverStore\FileRepository\qcdx8280-2026.inf_arm64_72d6003ed059a4bc\qcdxkm8280.sys`，Start=3（demand），Type=1
- PnP 总线关系（子设备）：
  - `SWD\DRIVERENUM\QDCMLibrary&3&98d97ee&3`（软件组件）
  - `DISPLAY\QCOM_AVStream_8280\3&98d97ee&3&UID32768`
  - `DISPLAY\CSO0312\3&98d97ee&3&UID0`（面板）

## 3. 设备资源（ACPI / PnP）

`pnputil /enum-devices /instanceid "...\0" /resources`：

**IRQ（6 个）**

| IRQ（十六进制） | 十进制 |
|---|---|
| 0x73 | 115 |
| 0x375 | 885 |
| 0x36E | 878 |
| 0x14C | 332 |
| 0x14D | 333 |
| 0xCE | 206 |

**内存窗口（10 个）**

| 起始 | 结束 |
|---|---|
| `0x000000000AE00000` | `0x000000000AFFFFFF` |
| `0x00000000088E0000` | `0x0000000008913FFF` |
| `0x0000000003D00000` | `0x0000000003D3F00F` |
| `0x0000000003D60000` | `0x0000000003D9EFFF` |
| `0x000000000B290000` | `0x000000000B29FFFF` |
| `0x000000000B490000` | `0x000000000B49FFFF` |
| `0x0000000003D90000` | `0x0000000003D98FFF` |
| `0x0000000003DE0000` | `0x0000000003DEFFFF` |
| `0x000000000C200000` | `0x000000000C20FFFE` |
| `0x000000000AA00000` | `0x000000000ABFFFFF` |

**ACPI 元数据（Registry：`Enum\ACPI\VEN_QCOM...\0`）**

- `Device Parameters`：`FirmwareIdentified=1`，`AOCID={4364985C-D175-11F1-B9C4-010101010000}`，`VideoID={B613C90C-F831-11F1-B9E2-806E6F6E6963}`
- `_DISPLAY_ACPI_INFO` 列出的 ACPI 方法/对象：`\_SB.GPU0._HID/_SUB/_UID/_CLS/_DEP/_CRS/RESI/_ROM/PGRT/DEVT/PBRT/MHW/MHW0/MHW1/BLCP/ROE1..ROE6/CWQ/`（原表 `_DOD/_STA/_HRV/CHDV/LIDB/_LID/NTFY/DRST` 等）
- `Interrupt Management\Affinity Policy`：`TargetGroup=0`，`TargetSet=0xff`
- 含 `LogConf\BootConfig` / `AllocConfig`、`Control\AllocConfig` 资源位图（与上面 IRQ/内存一致）

## 4. DriverStore 驱动包

`C:\Windows\System32\DriverStore\FileRepository\` 下共 4 个相关包：

| 包目录 | 文件数 | 说明 | 时间戳 |
|---|---|---|---|
| `qcdx8280-2026.inf_arm64_72d6003ed059a4bc` | 41 | **当前激活**（oem161.inf，驱动 30.0.4375.5500） | 2026-12-14 |
| `qcdx8280.inf_arm64_3d497103f5c21c45` | 30 | 旧版 8280 包（`qcdx8280.inf`，无 2026 UMD 更新） | 2025-07-24/29 |
| `qcdx8280.inf_arm64_79db81c02c440c47` | 31 | 更旧版（2022 UMD/SYS） | 2022-11-10/11 |
| `qcdxext_qrd8280.inf_arm64_f0650b625834e609` | 4 | 扩展包，提供 `qcdxkmext8280_QRD.bin`（由激活类键 `AcpiExtFile` 引用） | 2025-08-12 |

另：`C:\Windows\System32\qcom_vk_stock\`（官方 Vulkan stock ICD 目录）、`C:\Program Files\Turnip\`（Turnip/DXVK/VKD3D 三方栈）。

### 4.1 激活包 `qcdx8280-2026.inf_arm64_72d6003ed059a4bc` 文件清单

路径前缀：`C:\Windows\System32\DriverStore\FileRepository\qcdx8280-2026.inf_arm64_72d6003ed059a4bc\`

| 文件 | 大小（字节） | 文件版本 | 类别/备注 |
|---|---:|---|---|
| `qcdx8280-2026.inf` | 75,872 | — | 激活 INF |
| `qcdx8280-2026.cat` | 2,676,357 | — | 签名目录 |
| `qcdx8280-2026.PNF` | 70,796 | — | PnP 预编译 |
| `qcdxkm8280.sys` | 3,356,048 | 30.0.0.31036 | **KMD** |
| `qcdxkmbase8280.bin` | 127,109 | — | ACPI base firmware |
| `qcdxkmbase8280_54.bin` | 126,409 | — | ACPI base（变体） |
| `qcdxkmbase8280_75.bin` | 127,284 | — | ACPI base（变体） |
| `qcdxkmsuc8280.mbn` | 14,424 | — | SUC 固件 |
| `qcdxwsaum.img` | 153,538,560 | — | WSA UM 镜像（大文件） |
| `qcvss8280.mbn` | 2,036,788 | — | VSS 固件 |
| `libgsluser.dll` | 4,630,224 | 31.0.14.0 | 用户态 GSL |
| `libgsluser_ocl26.dll` | 7,672,128 | 31.0.178.0 | 用户态 GSL（OpenCL 2.6） |
| `adreno_utils.dll` | 160,984 | 31.0.14.0 | |
| `adreno_utils_ocl26.dll` | 682,304 | 31.0.178.0 | |
| `qcdx11arm64xum.dll` | 16,826,528 | 31.0.178.0 | D3D11 UMD（ARM64X） |
| `qcdx11arm32um8280.dll` | 2,184,728 | 30.0.0.17346 | D3D11 UMD（ARM32） |
| `qcdx11chpeum.dll` | 9,836,424 | 31.0.178.0 | D3D11 UMD（CHPE） |
| `qcdx11x86um.dll` | 7,738,104 | 31.0.178.0 | D3D11 UMD（x86） |
| `qcdx12arm64xum8280.dll` | 11,623,336 | 30.0.0.17346 | D3D12 UMD（ARM64X） |
| `qcdx12arm32um8280.dll` | 5,958,744 | 30.0.0.17346 | D3D12 UMD（ARM32） |
| `qcdx12chpeum8280.dll` | 5,119,216 | 30.0.0.17346 | D3D12 UMD（CHPE） |
| `qcdx12x86um8280.dll` | 6,195,848 | 30.0.0.17346 | D3D12 UMD（x86） |
| `qcdxsdarm64x.dll` | 6,259,960 | 31.0.178.0 | GPU 统计/诊断 |
| `qcdxsdchpe.dll` | 3,889,352 | 31.0.178.0 | |
| `qcdxsdarm32.dll` | 978,664 | 30.0.0.17346 | |
| `qcdxsdx86.dll` | 1,743,064 | 31.0.178.0 | |
| `qchdcpumd8280.dll` | 74,616 | 1.0.0.1588 | Content Protection |
| `qcvkarm64xum.dll` | 12,941,528 | 31.0.14.0 | 官方 Vulkan UMD |
| `qcvkarm64xcompiler.dll` | 3,122,904 | DX.17.55.00 | 官方 Vulkan 编译器 |
| `qcvk_icd_arm64x.json` | 144 | — | 官方 Vulkan ICD JSON |
| `qcegparm64x.dll` | 4,164,520 | 31.0.178.0 | |
| `qcegparm64x_vkstock.dll` | 2,464,040 | 31.0.47.0 | |
| `qcegpchpe.dll` | 2,572,200 | 31.0.178.0 | |
| `qcegpx86.dll` | 2,024,512 | 31.0.178.0 | |
| `qcdxarm64xcompiler8280.DLL` | 28,501,528 | DX.17.24.03 | D3D 编译器 |
| `qcdxarm32compiler8280.DLL` | 10,272,096 | DX.17.24.03 | |
| `qcdxchpecompiler8280.dll` | 16,440,408 | DX.17.24.03 | |
| `qcdxx86compiler8280.DLL` | 12,527,112 | DX.17.24.03 | |
| `qcgpuarm64xcompilercore.DLL` | 52,134,472 | E031.52.09.01 | GPU 编译器核心 |
| `qcgpuarm64xcompilercore_vkstock.dll` | 36,979,720 | DX.17.55.00 | |
| `qcgpuarm64compilercore.so` | 66,562,968 | — | |
| `qcgpuchpecompilercore.dll` | 31,534,032 | E031.52.09.01 | |
| `qcgpux86compilercore.DLL` | 25,111,080 | E031.52.09.01 | |
| `qcclarm64xcompiler.dll` | 51,521,856 | E031.52.09.01 | OpenCL 编译器 |
| `libqcdx12arm64wslum.so` | 49,141,728 | — | WSL UMD |
| `libqcdxarm64wslcompiler.so` | 60,461,072 | — | WSL 编译器 |
| `OpenCL.dll` | 547,136 | 31.0.178.0 | OpenCL |
| `OpenCL_adreno.dll` | 819,520 | 31.0.178.0 | |
| `CB.dll` | 31,150,400 | 31.0.178.0 | |
| `qcvidenc*` / `qcvidencmft*`（10 个） | 90,232–1,031,568 | 1.0.0.7654 / 1.0.0.9178 | 视频编码 MFT/UMD |
| `vulkan-1.dll` | 2,446,688 | Vulkan Loader Dev Build | 包内 loader |
| `vulkaninfo.exe` | 4,229,984 | 1.3.283 Dev Build | 包内工具 |
| `VulkanRT-License.txt` | 4,008 | — | |

> 下载/拷出大文件（如 `qcdxwsaum.img` 153 MB、编译器核心等）未执行；清单仅记录路径/大小。

### 4.2 其他包要点

| 包 | 关键文件（大小 / 版本） |
|---|---|
| `qcdx8280.inf_arm64_3d497103f5c21c45` | `qcdxkm8280.sys` 3,356,048 / 30.0.0.31036；`qcdx11arm64xum8280.dll` 7,595,144；`qcdx12arm64xum8280.dll` 11,623,336；`qcdx8280.inf` 67,976 |
| `qcdx8280.inf_arm64_79db81c02c440c47` | `qcdxkm8280.sys` 3,329,656；`qcdx11arm64xum8280.dll` 7,420,312；`qcdx8280.inf` 67,772（2022 年） |
| `qcdxext_qrd8280.inf_arm64_f0650b625834e609` | `qcdxkmext8280_QRD.bin` 192,192；`qcdxext_qrd8280.inf` 4,344；`.cat` 11,255 |

## 5. 关键版本汇总（libgsluser / qcdxkm 等）

| 组件 | 文件 | 版本 | 大小 | 位置 |
|---|---|---|---|---|
| KMD | `qcdxkm8280.sys` | **30.0.0.31036** | 3,356,048 | 激活包 |
| 用户态 GSL | `libgsluser.dll` | **31.0.14.0** | 4,630,224 | 激活包；`System32\qcom_vk_stock` 同尺寸副本 |
| 用户态 GSL (OCL26) | `libgsluser_ocl26.dll` | **31.0.178.0** | 7,672,128 | 激活包 |
| D3D11 UMD | `qcdx11arm64xum.dll` | 31.0.178.0 | 16,826,528 | 激活包 |
| D3D12 UMD | `qcdx12arm64xum8280.dll` | 30.0.0.17346 | 11,623,336 | 激活包 |
| 官方 Vulkan UMD | `qcvkarm64xum.dll` | 31.0.14.0 | 12,941,528 | 激活包 + `System32\qcom_vk_stock` |
| 设备驱动版本（PnP） | — | 30.0.4375.5500 | — | `oem161.inf` |

## 6. 固件/基础设施文件清单与路径

| 文件 | 大小（字节） | 路径 |
|---|---:|---|
| `qcdxkmbase8280.bin` | 127,109 | `...\qcdx8280-2026.inf_arm64_72d6003ed059a4bc\qcdxkmbase8280.bin` |
| `qcdxkmbase8280_54.bin` | 126,409 | 同目录 |
| `qcdxkmbase8280_75.bin` | 127,284 | 同目录 |
| `qcdxkmsuc8280.mbn` | 14,424 | 同目录 |
| `qcvss8280.mbn` | 2,036,788 | 同目录 |
| `qcdxwsaum.img` | 153,538,560 | 同目录（大文件，未复制） |
| `qcdxkmext8280_QRD.bin` | 192,192 | `...\qcdxext_qrd8280.inf_arm64_f0650b625834e609\qcdxkmext8280_QRD.bin` |
| `qcdxkm8280.sys` | 3,356,048 | `...\qcdx8280-2026.inf_arm64_72d6003ed059a4bc\qcdxkm8280.sys` |

（同款 base bin 在旧包 `qcdx8280.inf_arm64_3d497103f5c21c45`、`qcdx8280.inf_arm64_79db81c02c440c47` 中各有一份，大小相同。）

## 7. 当前 Vulkan / Turnip ICD 状态

### 7.1 注册表（`HKLM\SOFTWARE\Khronos\Vulkan`）

- `Drivers`：
  - `C:\qcvk\qcvk_icd_arm64x.json` = 0
  - `C:\Program Files\Turnip\vulkan\turnip_icd.json` = 0
- `ImplicitLayers`：
  - `C:\Program Files (x86)\Steam\SteamOverlayVulkanLayer64.json` = 0
  - `C:\Program Files (x86)\Steam\SteamFossilizeVulkanLayer64.json` = 0
- `ExplicitLayers`：未配置

### 7.2 Turnip（`C:\Program Files\Turnip\vulkan`）

- `vulkan_freedreno.dll` — 13,524,992 字节，2026-12-16 00:43:42（当前自建构建）
- `vulkan_freedreno.dll.bak` — 13,588,480 字节，2026-12-14 14:04:52（原版备份）
- `turnip_icd.json`（173 字节）：
  ```json
  {
      "file_format_version": "1.0.1",
      "ICD": {
          "library_path": ".\\vulkan_freedreno.dll",
          "api_version": "1.4.363",
          "library_arch": "64"
      }
  }
  ```
- 另有 `run-with-turnip.cmd`、`run-with-turnip-turbo.cmd`；`dxvk/`、`opengl/`、`vkd3d/` 目录存在。
- `C:\Windows\system32\vulkaninfo.exe` 存在（loader/tool 可用）。

### 7.3 官方 / stock ICD

- 显示类键 `VulkanDriverName` → `C:\Windows\system32\qcom_vk_stock\qcvk_icd_arm64x.json`
- `C:\Windows\System32\qcom_vk_stock\` 内容：
  - `qcvk_icd_arm64x.json` 144 字节（`library_path: .\qcvkarm64xum.dll`，`api_version: 1.3.260`）
  - `qcvkarm64xum.dll` 12,941,528；`qcvkarm64xcompiler.dll` 3,122,904；`libgsluser.dll` 4,630,224；`adreno_utils.dll` 160,984；`qcegparm64x.dll` 2,464,040；`qcgpuarm64xcompilercore.DLL` 36,979,720
- `C:\qcvk\` 目录在采集时未能列出内容（`Get-ChildItem` 无输出，目录可能不存在或为空），但注册表 `Drivers` 仍引用 `C:\qcvk\qcvk_icd_arm64x.json` — **待设备重新上线时确认**。

## 8. 风险与缺口

1. **MateBook 在采集后离线**：备份采集在执行到文件遍历阶段时 SSH 超时，随后 Tailscale 显示 `desktop-5sit3el` 离线；未完成本地文件副本/哈希落盘。本清单基于离线前只读探测结果（完整可信），但如需当前快照请在设备上线后重新运行 `collect-inventory.ps1`。离线原因未确认（可能休眠/网络/上次脚本中断；脚本本身只做只读查询与文件遍历）。
2. 未做完整性备份（按最新指示）：无驱动包副本/哈希清单；回滚依赖 DriverStore 现有官方包仍在（当前 `qcdx8280-2026.inf_arm64_72d6003ed059a4bc` 仍在）或官方安装包。
3. 无系统还原点，仅 WinRE Enabled；测试机数据不重要，最坏情况重装。
4. `C:\qcvk\qcvk_icd_arm64x.json` 被注册表引用但目录内容未见 — 需上线后核实（若缺失，官方 stock Vulkan 可能走 `qcom_vk_stock`，Turnip 不受影响）。
5. 采集期间未见 `vulkaninfo` 实际运行输出（仅确认工具存在）。
