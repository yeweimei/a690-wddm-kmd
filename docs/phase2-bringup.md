# Phase 2：GPU bring-up 记录

## 2026-12-16：只读寄存器探测（step 0）

- 代码：`kmd/skeleton/a690kmd.c` 的 `A690ProbeGpu()`，由 `Services\a690kmd\Parameters\ProbeGpu=1` 启用，在 `StartDevice` 中执行。
- 动作：`MmMapIoSpaceEx(0x03D00000, 0x40000)` 后读取 a6xx 寄存器（dword 索引 × 4：`RBBM_STATUS=0x0210`、`RBBM_INT_0_STATUS=0x0201`、`VBIF_VERSION=0x3000`、`RBBM_STATUS1=0x0211`），然后解除映射。
- 结果：映射成功、无异常/蓝屏；4 个寄存器读回值均为 `0`。
- 解读：GPU 寄存器窗口可映射，但原厂驱动（`qcdxkm8280.sys`）掌握 GPU 电源/时钟，GX 电源域处于关闭或时钟门控状态，因此读到 0。要在自研 KMD 里读到真实 GPU ID/状态并进一步启动 GMU/CP，必须先接管 GPU 电源与时钟（GPUCC/CX GDSC 等）。

## 下一步（Phase 2 roadmap）

1. 移植 SC8280XP 的 GPUCC 上电/时钟序列（参考 Linux `gpucc-sc8280xp.c`、`gcc-sc8280xp` 与 elish `gpu_boot.c` 的时序），做成可开关的独立函数。
2. 需要解决与原厂驱动的共存/接管顺序：同一 ACPI 设备的电源/时钟由 vendor KMD/PEP 管理；自研 KMD 上电前必须先解除 vendor 绑定（禁用 QCDX 或改绑 ACPI GPU 设备），并保留回滚手段（测试机可重装、原厂 DriverStore 包仍在）。
3. GPUCC/CX 就绪后，再次探测 RBBM/VBIF 寄存器确认非 0；随后 GMU 固件（`a660_gmu.bin`）→ HFI → SQE/ZAP → CP ring → SMMU。

## 测试机状态备注

- 测试机 `ROOT\DISPLAY\0000` 保持 `Status=OK / CM_PROB_NONE`；原厂 Adreno 驱动未改动。
- 注意：`ProbeGpu=1` 目前留在设备注册表 `HKLM\SYSTEM\CurrentControlSet\Services\a690kmd\Parameters` 下，后续若不需要可在部署脚本中删除。

## 2026-12-16：GPUCC/CX 上电（step 1）

- 代码：`A690GpuPowerUp()`，`ProbeGpu=2` 时在寄存器探测前执行（commit `04a683a`）。参考 Linux `gpucc-sc8280xp.c` + `clk/qcom/gdsc.c`，并对照 elish `gpu_boot.c` 的 SM8250 流程换成 SC8280XP 寄存器：
  - GCC GPU 页 `0x171000`：`CFG_AHB` (0x004)、`MEMNOC_GFX` (0x010)、`SNOC_DVM_GFX` (0x020)、`DDRSS_GPU_AXI` (0x15c)。
  - GPUCC `0x03D90000/0x9000`：`CX_GDSCR=0x106C`、`CX_GDS_HW_CTRL=0x1540`、`CXO_CBCR=0x109C`、`CX_GMU_CBCR=0x1098`、`AHB_CBCR=0x1078`、`HUB_AON_CBCR=0x1178`、`SMMU_VOTE_CBCR=0x5000`、`GX_GDSCR=0x100C`、`GX_CLAMP_IO_CTRL=0x1508`。
- 实测结果（MateBook，CI run `49677161442`，日志 `C:\Windows\Temp\a690kmd.log`）：
  - `cfg_ahb` 进入即 `0x9`（已开启）；`ddrss_gpu_axi=0x00300001` 开启；`memnoc/snoc` 仍带 `CLK_OFF`（投票类时钟，无 GPU 投票时保持 halt，属正常）。
  - CX GDSC 之前 `gdscr=0x00222801`（SW_COLLAPSE=1，关）、`gds_hw_ctrl=0x5FF4`（未上电）；执行 init + 释放 collapse 后 `gds_hw_ctrl=0x80001FE0`（bit31 PWR_ON=1），`gdscr=0xF8282800`（含 RETAIN_FF）。
  - 时钟：`cxo_cbcr` 从 `0x80000000` → `0x00000001`，`smmu_vote=1`，`cx_gmu_cbcr=0x6221`，`hub_aon=1`。
  - GX GDSC 仍 `0x00222801`（SW_COLLAPSE=1，关）——按 Linux，GX 域由 GMU 固件控制上电，符合预期。因此 GPU 寄存器（RBBM/VBIF）仍读 0。
  - 设备 PnP 仍 `Status=OK / CM_PROB_NONE`，原厂驱动未受影响。
- 固件已就位：从 linux-firmware 下载并放到 `C:\Windows\System32\drivers\a690-gpu\`：`a660_gmu.bin`（55252B, sha256 8acab7b4…）、`a660_sqe.fw`（43292B, sha256 d222f3fe…）。后续需要 ZAP shader 文件（linux-firmware 里没有 a690 zap，需要从设备固件/厂商包提取或另行获取）。

## 下一步（step 2）

1. 移植 GMU 启动：`a660_gmu.bin` 解析（`gmu_fw.c`）→ GMU 寄存器上电/复位 → HFI（共享内存 + 消息）→ 启动 GMU → HFI 发 CORE_START/GX 上电。
2. 之后 SQE（`a660_sqe.fw`）+ ZAP → CP ring → 最小 IB 提交 + fence。
3. 注意与原厂 QCDX 的 GPUCC 状态冲突：目前 CX 上电是背着 vendor 驱动做的，后续 GMU/CP 阶段应先在测试机解绑/禁用原厂 ACPI GPU 设备再做，保留回滚。

## 2026-12-16：GMU 启动首次真机测试（step 2，结果：测试机崩溃离线）

- 代码：developer 子代理提交 `94a4a1e`（`a690_smmu.c/.h`、`a690_gmu.c/.h`，ProbeGpu=3 时在 `A690GpuPowerUp()` 后调用 `A690GmuStart()`）。CI run `49681693793` 编译成功。
- 部署后设置 `ProbeGpu=3` 并重启 `ROOT\DISPLAY\0000`，随后 SSH/Tailscale 全部失联（`desktop-5sit3el offline`），未拿到驱动日志输出。推断：GMU/SMMU bring-up 触发蓝屏或硬挂起。
- 教训：`ProbeGpu` 直接在 `StartDevice` 中执行一次性的硬件 bring-up；若 bring-up 崩溃，注册表里 `ProbeGpu=3` 在重启后仍然生效 → 每次启动都崩（boot loop），无法远程恢复。
- 修复（已提交代码）：`ProbeGpu>=3` 改为 one-shot —— 读取到值后**先**将其写回 0（nonvolatile）再碰硬件，崩溃也不会在下次启动重入。
- 待办：测试机恢复后需先确认崩溃点（BSOD 代码/dump/日志），再按 SMMU→GMU 分层打开子步骤逐步验证（建议先 SMMU-only 开关，再 GMU boot），而不是一次全开。

## 2026-12-16 后半：分阶段实测 ProbeGpu=3（SMMU 阶段）与时钟修复

- 之前"机器崩溃"实为 **Modern Standby 睡眠**（System 日志：exiting Modern Standby / input keyboard；无 BugCheck、无 minidump，LastBoot 仍是前一天）。SSH 部署脚本在睡眠中中断，新驱动未安装。后续所有部署/测试脚本先用 `SetThreadExecutionState(ES_CONTINUOUS|ES_SYSTEM_REQUIRED)` 保持唤醒。
- 分阶段开关上线：`ProbeGpu=3` SMMU-only、`4` +GMU boot、`5+` full HFI；且 `>=3` 时先 one-shot 消费标志再碰硬件。实测 `ProbeGpu=3` 正常返回、无崩溃、PnP OK。
- 时钟修复（commit `4e405c0` 起）：
  - GCC GPU GPLL0 源分支（GCC+0x52000，bit15/16）：bit15 原先为 0，开启后写入 `0xE1957F`。
  - 关键：`A690BranchOn` 原先把 CBCR bit31（CLK_OFF 状态位）也写 0，导致时钟实际没启；改成只置 enable bit0（同 Linux `clk_enable_regmap`）后，GCC `memnoc`/`snoc` CLK_OFF 清零。
  - GPUCC 日志显示 `ahb/cxo/crmu/cb/hub_int/hub_aon/cx_snoc/smmu_vote` 中多数读回 bit0=1，但 `ahb(0x1078)/crc_ahb(0x107c)/cx_snoc_dvm(0x108c)` 读回 0x0（仍未完全确认）。
- GPU 寄存器已可正常访问：`VBIF_VERSION=0x00020001`；GPU 有负载时 `RBBM_STATUS=0x5C00BD00`（此前读 0 是 GPU idle 时 busy 位为 0，不代表不可访问）。
- **当前阻塞**：GPU SMMU（`0x03DA0000`，独立 PnP 设备 `ACPI\VEN_QCOM&DEV_0609&SUBSYS_QRD08280&REV_0001`，驱动 `qcsmmu8280.sys`）所有寄存器始终读回 `0xFFFFFFFF`：
  - CX GDSC 已上电（gds_hw_ctrl bit31=1）、GCC/GPUCC 相关时钟 CLK_OFF 已清；
  - 让 GPU 保持忙（vulkaninfo 循环）时仍为 FFFFFFFF；重启 SMMU 设备（提示需重启）后仍如此。
  - qcsmmu 驱动字符串含 `HaltSMMU` / `UnHaltSMMU` / `smmu halt ack`，推测它把 SMMU 置于 halt/低功耗态或需要其自己的电源/halt 序列才能访问。
- 下一步：研究 qcsmmu 的 halt/电源序列（反汇编或对照下游 Linux qcom SMMU 的 halt 寄存器），或者让自研驱动接管 SMMU 设备本身；再回到 GMU 启动。

## 2026-12-16 13:0x：重启后复测 + GPUCC RCG 尝试

- 重启（13:04:24）后器件全部 OK；`ProbeGpu=3` 复测 SMMU 仍 `0xFFFFFFFF`。
- 新增 `A690RcgEnable()`（clk_rcg2_shared_enable：CMD ROOT_EN → wait ROOT_OFF clear → CMD_UPDATE → clear），对 hub RCG（GPUCC+0x117C）和 GMU RCG（GPUCC+0x1120）尝试：
  - hub RCG：读 `cmd=0x0, cfg=0x1`（ROOT_OFF 已 0，RCG 已开，但 `cfg.SRC_SEL=0` → 源是 BI_TCXO 19.2MHz，div=1）；enable 序列后不变。
  - GMU RCG：读 `cmd=0x80000000, cfg=0x1`（ROOT_OFF=1，关）；写 ROOT_EN(bits1) 后 `cmd` 仍 `0x80000000` → 没起来。
  - `GPU_CC_AHB_CBCR(0x1078)` / `CRC_AHB(0x107C)` / `CX_SNOC_DVM(0x108C)` 写 enable 后读回仍 `0x0`；其它 GPUCC CBCR（CXO/CX_GMU/HUB_CX_INT/HUB_AON/SMMU_VOTE/CB）读回 `1`/`0x6221`（开启）。
- 结论：RCG 假设暂未解决问题。SMMU 仍是 FFFFFFFF；`gpu_cc_ahb_clk` 读回 0 且写不进，疑似与 GPUCC 当前被 vendor QCDX 接管/状态机、或 CBCR 写需特定时序/条件有关。下一步：测试解绑原厂 GPU/Acpi 设备（或暂时禁用 vendor 的 GPU 驱动后）再读 SMMU，或进一步分析 qcsmmu/QCDX 对 SMMU/GPUCC 的控制。

## 2026-12-16 13:1x：禁用原厂 GPU 设备后复测 + qcsmmu 反汇编启动

- 禁用原厂 GPU 设备（`ACPI\VEN_QCOM&DEV_0636...`，CM_PROB_DISABLED）后触发 `ProbeGpu=3`：SMMU 仍 `0xFFFFFFFF`；随后已重新启用原厂设备（全部 OK）。
- 禁用原厂驱动后 RCG 配置变为正常值：hub RCG `cmd=0x0, cfg=0x505`（src=GPLL0, div=5）、GMU RCG `cmd=0x0, cfg=0x602`（src=GPLL0_DIV, div=2）——RCG 使能且源正确，但 SMMU 仍读 FFFFFFFF，说明问题不在这些时钟。
- 已准备好反汇编工具（/tmp/rev venv: capstone 5.0.7 + pefile），对 `qcsmmu8280.sys` 找到 `HaltSMMU failed` / `UnHaltSMMU failed` / `halt_ack failed` 字符串的代码引用：
  - HaltSMMU 主流程在 VA `0x14001c080` 附近（调用 0x140013910/0x140013990/0x140012e30 等辅助函数）
  - UnHaltSMMU 在 `0x140013164`
  - 下一步：解析这些函数实际写的 SMMU/GPUCC 寄存器偏移或固件调用，判断 SMMU 是否被 halt/XPU 保护，以及能否由自研驱动接管。

## 2026-12-16 13:2x：GPU SMMU 访问问题的关键定性

- 两个 `QCOM0609` 设备资源已核实：`\0` = Apps SMMU `0x15000000`（1MB），`\1` = GPU SMMU `0x03DA0000`（128KB）。qcsmmu 的 Halt/UnHalt 辅助函数访问 `base + 0x180*0x1000 + 0x5000/0x5008/0x5018/0x5020/0x5028`，更像 Apps SMMU 的 halt 寄存器（落在 1MB 窗口内），不一定适用于 GPU SMMU。
- **尝试禁用 GPU SMMU 设备被系统拒绝：`Cannot disable critical system device`**（说明它属于 Windows DMA/IOMMU 关键路径，不能简单停掉接管）。
- `qcsmmu8280.sys` 的导入/字符串包含：`PoFxStartDevicePowerManagement`、`PoFxReportDevicePoweredOn`、`PoFxCompleteDevicePowerNotRequired`、`IoGetIommuInterface`、`EnableTestInterface`、`\S2CB`、`\SCLCK`、`\DynamicCBAssignment`、`\MMU_ERRATA` 等。
- 推断：GPU SMMU 由 qcsmmu 以 **PoFx 运行时电源管理 + IOMMU 接口**方式管理，空闲时设备处于低功耗，HLOS 直接读其 MMIO 得到 `0xFFFFFFFF` 是合理的；这与"GPU SMMU 的寄存器被我们读不到"的现象一致，且不是简单的 GPUCC/CX 时钟问题。
- 结论：要让 GMU 通过 GPU SMMU 访问内存，**不能直接裸编程 SMMU 寄存器**，需要走 qcsmmu 提供的 IOMMU/映射接口（或先解决其 PoFx 供电状态）。下一步：逆向 qcsmmu 的接口（PnP/KMDF interface、IoGetIommuInterface 的 GUID/回调），确认自研 KMD 能否像 QCDX 一样请求 SMMU 域和映射。

## 后续策略候选
1. 研究 qcsmmu 的对外接口（IoGetIommuInterface / KMDF device interface），用接口为 GMU 建立 SMMU 映射。
2. 若接口不可行，评估在测试机上用自研 KMD 替换 qcsmmu 对 GPU SMMU 的管理（设备是关键设备，不能直接 disable，需要考虑由我们的驱动接管 QCOM0609\1 的 INF 绑定）。

## 2026-12-16 15:xx：qcsmmu 接口线索

- qcsmmu 的 INF（`qcsmmu8280.inf`）为每个实例写了一个 GUID 到注册表：
  - `Services\qcsmmu\Parameters\0\Guid = {36079AE4-78E8-452D-AF50-0CFF78B2F1CA}`
  - `Services\qcsmmu\Parameters\1\Guid = {9833C712-3292-4FFB-B0F4-2BD20E1F7F66}`
- 其中 `{36079AE4-...}` 也出现在 QCDX 二进制（VA `0x1401f8350`）里；`{9833C712-...}` 只在 qcsmmu 里。
- 两个二进制的 .rdata 都有一簇 GUID（候选接口表）：qcsmmu 在 `0x14005b060..0x14005b140` 一带，QCDX 在 `0x1401f8350` 一带。
- 尚未确认的是：这些 GUID 中哪个是 QCDX 用来查询 qcsmmu 的 PnP 接口 GUID，以及接口函数表结构（create domain / map / attach 等）。需要继续逆向 QCDX 对该 GUID 的引用位置来定位接口调用。
- 注意：QCDX 引用的是实例 0 的 GUID，说明它可能通过实例 0（Apps SMMU）对应的接口来访问，而不是实例 1（GPU SMMU）的 GUID——这一点需要结合 QCDX 代码确认。

## 下一步
1. 在 QCDX 里定位对 `{36079AE4-...}` 的引用，确认它是 PnP 接口查询（IRP_MN_QUERY_INTERFACE / IoGetDeviceInterfaces）的 GUID。
2. 若是，则自研 KMD 可以用同一 GUID 向 qcsmmu 查询接口，拿到 SMMU 域/映射函数表，从而不裸写 SMMU 寄存器。

## 2026-12-16 17:xx：Ghidra 反编译 QCDX/qcsmmu 找到 SMMU 接口机制

- 搭好 Ghidra 12.2 + JDK25（`~/ghidra_12.2_PUBLIC`，工程 `/tmp/ghidra_proj`：Qcsmmu / Qcdx）。
- QCDX `VedInitSMMUInterface`（`FUN_1403a0a60`）按芯片 ID（`param+0x61f0`）选 SMMU 接口 GUID：
  - 我们的机型走 `{36079AE4-78E8-452D-AF50-0CFF78B2F1CA}`（QCDX VA 0x1401f8350）；
  - 其他变体：`{665E0F8E-ADD3-49D1-91BC-5540C5F57FBA}`、`{C461B828-B8AD-4113-939A-8934272F9102}`；
  - 另一个接口 GUID `{B7DDB2A6-7C10-4129-81CC-4BC52B48ED95}` 也来自同一张 GUID 表（qcsmmu 的 `.rdata` 0x14005b090/0x14005b0f0）。
- `VedInitSMMUInterface` 随后调用 `RegisterInterfaceCb` / `ActivateInterfaceCb`（来自某个平台接口注册机制），拿到一个 **0x588 字节的 SMMU info 结构**（含函数指针表），并调用其回调（如 `puVar11[7]` 取 context/cb 数、`puVar11[0x2f]` 取 ARID/CB 信息、`puVar11[0x31]` 等）——说明 QCDX 是通过 qcsmmu 提供的 **SMMU 接口**做域/CB 管理的。
- qcsmmu 端的反编译：读注册表 `Parameters\N\Guid` 把实例绑定到 GUID，并按 GUID 选寄存器初始化表；`9833C712-...`（Parameters\1）是 GPU SMMU 实例的标识 GUID。
- 下一步：找到 `RegisterInterfaceCb`/`ActivateInterfaceCb` 的提供方（QCDX 从哪个平台接口/设备获得这些回调），以及 SMMU info 0x588 结构（函数表）的布局；之后自研 KMD 才能用同样方式获取 GPU SMMU 接口。
- Ghidra 反编译还显示 qcsmmu 有 `VedSmmuV3.c` 对应的 SMMU 接口实现（VedInitSMMUInterface / SMMU info struct）。

## 2026-12-16 17:4x：SMMU 接口 GUID 全表与接口注册机制追踪

- QCDX 的 `VedInitSMMUInterface` 实际选择的 GUID（按芯片）：
  - 本机 SC8280XP：`{36079AE4-78E8-452D-AF50-0CFF78B2F1CA}`
  - 其它变体：`{665E0F8E-ADD3-49D1-91BC-5540C5F57FBA}`、`{C461B828-B8AD-4113-939A-8934272F9102}`
  - 另一配套接口 GUID：`{B7DDB2A6-7C10-4129-81CC-4BC52B48ED95}`
  - QCDX 另外的 GUID 表项：`{197A4A6E-0391-4322-96EA-C2760F881D3A}`、`{7995E9CE-EAF0-4A5C-A368-A42A41A8981C}`、`{D7BF1BA3-AD13-4F8E-AF98-0DCB3CA204CC}`、`{8B5EF5D1-C30D-44FF-84A5-EA71DCE78F13}`
- 接口获取方式（QCDX 反编译）：调用 adapter 里的 `RegisterInterfaceCb` / `ActivateInterfaceCb` 指针函数（+0x7ab0 / +0x7ac8 / +0x7af0），拿到 0x588 字节 SMMU info 表；这些字段的赋值点还没定位（扫描 `ldr [x, #0x7ab0]` 多，未找到 store 点，可能是 memcpy/表拷贝）。
- 查过 qcpil.sys / qcglink8280.sys / qcscm.sys / qcsubsys8280.sys 的字符串，没有 `RegisterInterfaceCb` 等名字 → 这套接口框架不在这几个驱动里，可能是 QCDX 内部封装或另有宿主驱动（继续找）。
- 测试机上还有 `qciommu` 驱动（Qualcomm IOMMU）——可能是 SMMU/接口管理的另一个候选，下一步可查。

## 2026-12-16 17:3x：找到 SMMU 设备接口的真实提供方：qciommu

- `qciommu.sys`（服务 `qciommu`，绑定 `ACPI\QCOM068F\0` / `\1`，设备名 Qualcomm(R) IOMMU Device，KMDF+DMF 驱动）才是注册 SMMU 设备接口的驱动：
  - `QCOM068F\0` 注册设备接口 `{36079AE4-78E8-452D-AF50-0CFF78B2F1CA}`（= qcsmmu/qciommu Parameters\0\Guid）
  - `QCOM068F\1` 注册设备接口 `{9833C712-3292-4FFB-B0F4-2BD20E1F7F66}`（Parameters\1\Guid）
  - 这两个接口在 `HKLM\SYSTEM\CurrentControlSet\Control\DeviceClasses` 下可见（`##?#ACPI#QCOM068F#0#{36079ae4...}` 等）。
- `qciommu` 设备本身无 MMIO 资源（ACPI 资源为空），是逻辑 IOMMU 设备；它用 DMF（Dmf_DeviceInterfaceTarget / Dmf_IoctlHandler / Dmf_RequestTarget）和 `IoGetIommuInterface`。
- 扩展 INF `qciommuext8280.inf` 给每实例配置了 `Parameters\N\Guid`、`ARMV`（ARMv8L）、`MMUV`（ARM SMMU500=0）、`CTXI`（客户端/上下文映射，列有 VIDEO/MDP/ROT/VFE/JPEG/LPASS_Q6/IPA/CRYPTO/FASTRPC/QDSS）、`S1AG` 等；`qcsmmu` 的 INF 也写同样的 `Parameters\N\Guid`。
- `qciommu` 的 QCOM068F\0 设备接口 GUID {36079AE4} 和 QCDX 的 `VedInitSMMUInterface` 使用的 GUID 一致——所以 QCDX 的“SMMU Interface”来自 `qciommu` 设备接口（经 RegisterInterfaceCb/ActivateInterfaceCb 那个接口框架）。
- 反编译 qciommu 的两个 GUID 引用函数（FUN_14000a1c0、FUN_140009740，路径 Device.cpp）：按 GUID 判断实例后调用 `FUN_140022798(lVar3, cbnum, ...)` 做上下文 bank 相关使能，属于电源/设备状态回调。

### 下一步（可执行）
1. 在自研 KMD 里实现：`IoGetDeviceInterfaces(&GUID_SMMU_IF, NULL, 0, &list)` → 取 symbolic link → `IoGetDeviceObjectPointer` → 发 `IRP_MN_QUERY_INTERFACE`（InterfaceType=同 GUID）→ 拿到 qciommu 的接口结构；
2. 先只读出并记录接口函数表里的指针/版本/大小，再逐步调用它做 GMU 的 SMMU 映射。
3. 另一个方向：直接打开 `ACPI\QCOM068F\0` 设备对象（无 MMIO，纯接口），避免触碰 qcsmmu 的 SMMU 寄存器。

## 2026-12-16 17:5x：KMD 探针实测 SMMU 设备接口 + QCDX 的 IOCTL 机制

- 新增 `SmmuIfProbe` 一次性开关（`A690SmmuIfProbe()`，commit e1c4151/d74f1f5）：`IoGetDeviceInterfaces({36079AE4-...})` → `IoGetDeviceObjectPointer` → `IRP_MN_QUERY_INTERFACE`（size 0x40..0x1000，version 1）。实测（MateBook，设备 PnP 仍 OK）：
  - `IoGetDeviceInterfaces` 成功，返回 1 个 link：`\??\ACPI#QCOM068F#0#{36079ae4-78e8-452d-af50-0cff78b2f1ca}`；
  - `IoGetDeviceObjectPointer` 成功；`IRP_MN_QUERY_INTERFACE` 对每个 size 都返回 `STATUS_SUCCESS`，但接口结构全为 0（Context / InterfaceReference / InterfaceDereference / 后续数据均为 0）。
  - 结论：qciommu **不通过 PnP QUERY_INTERFACE 提供该接口**。
- Ghidra 反编译 QCDX 的接口发现函数（`FUN_1400e8ef0`，调用者 `FUN_1400f2d98`）发现真实机制：
  - 先 `IoGetDeviceInterfaces(GUID) → IoGetDeviceObjectPointer(link)` 打开设备对象；
  - 然后 **`IoBuildDeviceIoControlRequest(0x4000, deviceObject, inputBuffer=0x48 字节, 0, 0, ...)`** 发 IOCTL；
  - 这个 0x48 字节输入缓冲是 **9 个函数指针**（QCDX 的回调表：local_a0/local_98/.../local_88 共 9 项），即向该设备注册 9 个 callback；
  - 说明 SMMU/其他“接口”是通过这套 **IOCTL（0x4000）+ 回调表注册/激活** 协议获取的，对应字符串里的 RegisterInterfaceCb/ActivateInterfaceCb/QueryInterfaceCb。
- 下一步：反编译 qciommu 的 IOCTL 分发（Dmf_IoctlHandler；查 IOCTL 0x4000 的处理），还原 0x48 回调表的语义（哪些回调、参数、如何返回 SMMU 接口/域），再在 KMD 里照此实现。

## 2026-12-16 18:xx：qciommu IOCTL 分发与 QCDX 0x4000 IOCTL 的归属

- qciommu 的 IOCTL 分发函数：`FUN_140085be0`（按 IoControlCode 比较）——支持的 IOCTL：
  - `0x226010` → FUN_1400859a8、`0x226014` → FUN_140085630、`0x226018` → FUN_140085ab8
  - `0x22a000` → FUN_140085500、`0x22a004` → （guard 表调用）、`0x22a008` → FUN_140085890
- QCDX `FUN_1400e8ef0` 里那个 `IOCTL 0x4000 + 0x48 字节回调表` 的目标其实不是 SMMU：它的描述符表（`0x140223af0`）两项分别是 GUID `{0d4a3f63-...}` → `\Device\paneldriver` 和 `{ced8991e-...}` → `\Device\bridgedriver`（显示面板/桥设备）。所以 0x4000 是显示相关接口注册，不适用于 SMMU。
- 仍需定位：`VedInitSMMUInterface` 里 `RegisterInterfaceCb`/`ActivateInterfaceCb` 函数指针（adapter+0x7ab0 / +0x7ac8 / +0x7af0）的来源——静态扫描只见 load，没有 store（可能是整体表拷贝或经别的结构指针写入）；也可能这套回调与 qciommu 的某条 IOCTL 无关，而是另一条接口获取路径。

## 2026-12-16 18:1x：QCDX 接口回调表的来源线索

- `FUN_1403809a0`（`VidLib__AddEngine`，vedEngineApi.c）里：
  ```
  FUN_140002260(puVar7 + 0x3a8, param_1, 0x210);          // memcpy 0x210 字节
  FUN_140002260(local_2b0 + 0x79f0, auStack_268, 0x210);  // 拷到 adapter+0x79f0
  ```
  → adapter+0x79f0 处是一个 **0x210 字节的“接口 ops 块”**（从 engine 配置结构拷贝而来）。
  由此：`+0x7ab0` = 块内偏移 0xC0（RegisterInterfaceCb）、`+0x7ac8` = 0xD8（ActivateInterfaceCb）、`+0x7af0` = 0x100、`+0x7af8` = 0x108。
- `VedStartEngine`（FUN_14037c630）里的用法确认：`RegisterInterfaceCb(adapter->0x79f0, &GUID_PIL, 0, adapter, out)` → `ActivateInterfaceCb(handle, *out, 1, 5000)`，SMMU 那条是同一模式（GUID 换成 {36079AE4}）。
- 待查：这个 0x210 块最初是从哪里填的（caller 的 engine 配置结构）→ 找出 `RegisterInterfaceCb` 的真实实现 → 才可能复用同一机制。
- 另：QCDX 里 0x226014/0x22a000 的字节命中经检查只是 ARM64 指令编码巧合（非 IOCTL 常量引用）。

## 2026-12-16 18:1x：ops 块是谁填的

- `FUN_140331e70`（引擎初始化）在栈上构造一个配置结构：`FUN_1403013c0(local_388)` 初始化，然后填 `local_a8[0..3] = {FUN_140347730, FUN_140371be0, FUN_140373ea0, FUN_1403809a0}`、`local_88=FUN_14034acc0`、`local_80=FUN_140376700`、`local_78=FUN_1403814c0`、`local_70=FUN_140381e20`，再按引擎类型从 `local_a8[engine]` 取函数调用（`local_a8[3]=FUN_1403809a0=VidLib__AddEngine`）。
- 说明 `VidLib__AddEngine` 的 `param_1` 就是这个由 QCDX 自己填的配置结构（含这些函数指针）——所以 `adapter+0x79f0` 的 ops 块（0x210 字节）里的 `RegisterInterfaceCb/ActivateInterfaceCb` 指针，很可能就是这几个 `FUN_140…` 之一，即 **QCDX 自己的函数**。
- 下一步：确定 ops 块 +0xC0 / +0xD8 具体对应哪个 `FUN_140…`，反编译它看内部怎么拿到 SMMU 接口（可能是 QCDX 内部再去调 Io* API 或某驱动）。

## 2026-12-16 18:2x：QCDX 接口框架实现链

- ops 块初始化 `FUN_1403013c0`（param_1=ops 块）：`+0xC0 = FUN_1402fe910`（RegisterInterfaceCb）、`+0xD8 = FUN_1402febd0`（ActivateInterfaceCb）。
- `FUN_1402fe910`（RegisterInterfaceCb）: `FUN_140005820(handle, &ctx..., ...)` 取子上下文后调用 `FUN_14031a1a8(*(ctx+0x240), *(ctx+0x2a8), GUID, 0, callbackCtx, &out)`；后者 `ExAllocatePool2(0x90)` 分配一个 interface 上下文（存 GUID、driver handle、参数、KEVENT，返回给调用方作为 hInterface）。
- `FUN_1402febd0`（ActivateInterfaceCb）→ `FUN_14031a718(hInterface, flag, timeoutMs, param4)`：
  - 未激活时 `IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange=2, flags=1, GUID, DriverObject, callback=FUN_140009c40, context=hInterface, &hNotif)`，然后 `KeWaitForSingleObject` 等接口到达；
  - 已激活时直接调用 `FUN_14031b300(hInterface, param4)`。
- `FUN_14031b300`：`IoGetDeviceInterfaces(GUID)` → 解析 symbolic link → `IoGetDeviceObjectPointer(link, access=0xC0000000, &FileObject, &DeviceObject)`（存到 interface ctx +4/+6）；随后构造 0x28 参数块并调用全局函数表 `DAT_140228e18+0x538` 指向的函数 `(DAT_140228e48, *(ctx+8), params, &ctx+0x10)`——这是下一步要查的“真正接通接口”的调用。
- 这条链路说明：`ActivateInterfaceCb` 后半段还通过某个全局 API 表来注册/激活设备接口（具体是什么表/什么函数待查）。

### 下一步
- 查 `DAT_140228e18` 指向的全局表（以及 +0x538 的函数）、`FUN_140009c40`（PnP 通知回调），确定最终如何把“设备对象”变成可用的 SMMU interface 函数表。

## 2026-12-16 18:3x：QCDX 接口激活后续（B300 后半段）与全局 ops 表来源

- `FUN_14031b300` 后半段（拿到 DeviceObject 之后）：
  - 构造 0x28 字节参数块（含 0x38、0x100000001、ctx+8 等）调用 `DAT_140228e18+0x538` 指向的函数 `(DAT_140228e48, ctx+8, params, &ctx+0x10)`；
  - 之后循环调用 `DAT_140228e18+0x540` 函数 `(DAT_140228e48, ctx+0x10, &local_e0)`（最多 10 次，`KeDelayExecutionThread` 间隔），
    `local_e0` 内放 symbolic link、access=0xC0000000、size 0x88、0x40 等；
  - 成功后调用 ctx 中的回调（`ctx+0x12`）并 `KeSetEvent(ctx+0x16)`；失败则调 `DAT_140228e18+0x680` 清理。
- `DAT_140228e18+0x538` 实际指向 `0x140229350`（`DAT_140229350` 低 32 位 + `DAT_140229354` 高位组成）。
  这两个值由 `FUN_14008a680` 从一个运行时读到的 blob 填充：`FUN_14008a4f0()` → `FUN_1403d9818/FUN_1403d96f8`（疑似 ACPI/固件表读取）→ 在 buffer 中找 0x53 + 4 字节签名字（`DAT_14017aa20`）→ `MmMapIoSpaceEx` 映射物理地址 → 取 `puVar2[0x17]/[0x18]` 等。
- 结论/待查：QCDX 的“接口激活”最后是调用由一张固件/ACPI blob 提供的函数表（0x140228e18 这一大片 BSS 全局由 blob 填充），继续追 blob 的来源（`FUN_1403d96f8` 是哪个 ACPI 方法/接口）。

## 2026-12-16 21:1x：SosiProbe 成功 + 崩溃根因（ARM64 设备内存对齐）修正

### 崩溃与修复（重要教训）
- 部署 SosiProbe 后连续两次 BugCheck `0x7e`，参数 1 `0x80000002`（STATUS_DATATYPE_MISALIGNMENT），异常地址在 a690kmd.sys 同一 RVA `0x42f4`（两次 KASLR 基址不同，但偏移相同）。
- Small kernel dump 解析（PAGEDU64 头：0x38 BugCheckCode，0x40.. 参数；模块记录 0x40 字节、名字在 +0x18、base +0x30、end +0x38）→ 反汇编 a690kmd.sys RVA 0x42f4：
  `ldur q17, [x19, #0x7c]` —— `RtlCopyMemory(nm, p + 0x7c, 32)` 被编译器内联成 16 字节向量加载，
  而 p 是 `MmMapIoSpaceEx` 映射的**设备内存**，0x7c 非 16 字节对齐 → ARM64 对齐异常。
- 修复（commit `ed0e88f`）：改按 4 字节对齐的 `volatile UINT32` 读，再逐字拷进名字缓冲。
- 教训：
  - 从 `MmMapIoSpaceEx`/设备内存读数据**只能用自然对齐的标量/32 位访问**，别用 `RtlCopyMemory`（编译器会生成 ldp/ldur q 的 16 字节访问）；被优化过的 memcpy 尤其危险。
  - 崩溃/重启会丢失未刷盘的日志与注册表写入（one-shot 标志看起来“没被消费”），但不影响 one-shot 安全性。
  - 部署时必须先 `pnputil /delete-driver oemXX.inf /uninstall`，否则 devcon/pnputil 会用 DriverStore 里旧的 sys；并且 CI 每次构建都会生成新测试证书（`-TestSign`），新 `a690kmd-test.cer` 必须放到安装目录并 addstore，否则 0x800B0109 签名校验失败。

### SosiProbe 结果（QCDX DSDT "SOSI" 结构，0xb8 字节已 dump）
- 流程全部跑通：`ZwQuerySystemInformation(0x4c=SystemFirmwareTableInformation, {sig='ACPI', action=1, id='DSDT', len}, ...)` 读到 DSDT（0x21A65=137829 字节）→ 搜到 "SOSI"（偏移 0x151）→ qword@+5 = 物理地址 `0x809071E0` → `MmMapIoSpaceEx(pa, 0xb8)` 成功。
- 结构内容（u32 index: value）：
  ```
  [0]=0xF (version)  [1]=0x1C1  [2]=0x10001  [3..0xA]=0
  [0xB]=0x14A  [0xC]=2  [0xD]=0xB  [0xE]=0x10000  [0xF]=0
  [0x10]=2  [0x11]=0x1002F  [0x12]=0x20000  [0x13]=0x10030  [0x14]=0x20002
  [0x15]=0x10031  [0x16]=0x20002  [0x17]=3  [0x18]=0x53E7845F  [0x19]=5
  [0x1A]=0xF0  [0x1B]=0x71  [0x1C]=6  [0x1D]=0x14  [0x1E]=0x428
  [0x1F..0x21] = "SCP_MAKENA" (name 字符串)
  [0x22..0x26]=0  [0x27]=1  [0x28]=0xB0  [0x29]=0xF  [0x2A]=0xB4  [0x2B..0x2D]=0
  ```
- `FUN_14008a680` 把其中若干字段缓存到 `DAT_140229334` 起的一组全局；`0x17/0x18` 合成的 `0x53E7845F00000003` 不是函数指针。

### 修正：DAT_140228e18 是“指针变量”
- 反汇编 `FUN_14031b300`：`ldr x8,[x27,#0xe18]; ldr x20,[x8,#0x538]; ... blr x20` → **x8 = *(0x140228e18)**，再取 `[x8+0x538]`。
  所以 `DAT_140228e18+0x538 = 0x140229350` 的对应关系不成立（0x140229350 只是 SOSI 缓存的一个 u32 字段）。
- 该全局指针运行时的值/由谁初始化尚未知（镜像 .data 里该 qword 是 `0x014200a500007098` 形态，无直接 store 引用）。
- 附：DSDT 里同一 `\_SB_` 作用域的命名对象还有 TCMA=0x8089E000、TCML=0x2000、SJTG、RMTB/RMTX/RFMB/RFMS/RFAB/RFAS、PRP0..PRP6 等。

### 下一步
- 继续追 `DAT_140228e18` 指针的初始化来源（或确认它是否为 QCDX 从 dxgkrnl 拿到的 callback 表）。
- 继续 qciommu 6 个 IOCTL（0x226010/14/18、0x22a000/04/08）的语义与参数布局，考虑在 KMD 里给 qciommu 设备对象发这些 IOCTL 实测。

## 2026-12-16 21:4x：qciommu IOCTL 实测（全 NOT_SUPPORTED）+ IoGetIommuInterface（成功）

### IoctlProbe：直接给 qciommu 设备对象发 6 个 IOCTL
- 用 `IoGetDeviceInterfaces({36079ae4})` → `IoGetDeviceObjectPointer` 得到设备对象后，
  `IoBuildDeviceIoControlRequest(code, dev, buf, 0x1000, buf, 0x1000, FALSE, &ev, &iosb)`（METHOD_BUFFERED，全零输入），
  依次发 `0x226010/0x226014/0x226018/0x22a000/0x22a004/0x22a008`。
- 结果：**6 个全部返回 `0xC00000BB`（STATUS_NOT_SUPPORTED）**，Information=0，输出缓冲全零。
  → 该设备对象（IoGetDeviceObjectPointer 打开的接口设备）的 IRP_MJ_DEVICE_CONTROL 不分发这些码；
  可能不是同一个分发队列（如 DMF 队列要求特定会话/句柄，或走 IRP_MJ_INTERNAL_DEVICE_CONTROL / 其它设备对象）。
- qciommu 是 DMF 框架（`Dmf_DeviceInterfaceTarget`、`Dmf_IoctlHandler`、`Dmf_RingBuffer` 等字符串），
  6 个 handler 都经 DAT_14006faf8 的 DMF 帮助表取 Irp 输入/输出缓冲，最终 worker（如 FUN_140085098 → FUN_1400656b8）
  依赖 DMF module 上下文/客户端表（按 param_2 指针匹配客户端）。

### IoGetIommuInterface（ntoskrnl 标准 IOMMU 接口）
- qciommu.sys / qcsmmu8280.sys 都从 ntoskrnl **import `IoGetIommuInterface`**；qcdxkm8280.sys 没 import（QCDX 走它自己的接口机制）。
- 它是 wdm.h 的公开 API（WIN10_RS4+）：`NTSTATUS IoGetIommuInterface(ULONG Version, PDMA_IOMMU_INTERFACE InterfaceOut)`，
  `DMA_IOMMU_INTERFACE` = Version + (CreateDomain, DeleteDomain, AttachDevice, DetachDevice, FlushDomain,
  FlushDomainByVaList, QueryInputMappings, MapLogicalRange, UnmapLogicalRange, MapIdentityRange, UnmapIdentityRange,
  SetDeviceFaultReporting, ConfigureDomain) 共 13 个指针（结构约 0x70 字节）。
- 我们 KMD 里用 `MmGetSystemRoutineAddress(L"IoGetIommuInterface")` 解析到 `0xFFFFF80091F30720`，
  调用 `(1, &iface)` → **STATUS_SUCCESS**，Version=1，13 个指针全部非零（值分布在 0xFFFFF80091CE7xxx–91F08xxx）。
- **CreateDomain(TRUE, &dom) → STATUS_SUCCESS**（dom=0xFFFFF9C126CF5290），DeleteDomain 成功；
  CreateDomain(FALSE) 也成功、Delete 成功。
- 原型（wdm.h）：
  - `CreateDomain(BOOLEAN OsManagedPageTable, PIOMMU_DMA_DOMAIN *DomainOut)`：TRUE=HAL 管页表（可用 Map/Unmap），FALSE=调用者管（可用 Configure/Flush）
  - `AttachDevice(Domain, PDEVICE_OBJECT PhysicalDeviceObject, ULONG InputMappingIdBase, ULONG MappingCount)`
  - `MapLogicalRange(Domain, Permissions, PMDL Mdl, ULONGLONG LogicalAddress)`
  - V2 还有 CreateDevice(DeviceObject, config, &DmaDeviceOut)、CreateDomainEx 等。
- 备注：要 attach 需要目标设备的 PDO（GPU 的 ACPI PDO / SID/InputMappingId），我们目前只有 ROOT 测试设备的 PDO。

### 下一步
- 弄清 `IoGetIommuInterface` 的域是否覆盖 GPU SMMU（SID5）：搜 qcsmmu 中 IoGetIommuInterface 调用点上下文；或查 ACPI IORT 里 GPU 的 InputMappingId。
- 试 AttachDevice(domain, GPU 的 PDO, InputMappingIdBase=SID, MappingCount=1) + MapLogicalRange 实测（注意别动原厂 GPU 驱动的正常映射）。

## 2026-12-16 21:5x：ACPI IORT 解析（GPU SID → SMMU 映射）

- 测试机 `GetSystemFirmwareTable('ACPI','IORT')` → 6300 字节，23 nodes（OEM QCOMEDK2）。
- IORT 头 36B + {node_count(4)@0x24=23, node_offset(4)@0x28=0x30, reserved}；node 头 16B：
  `type(1) length(2) revision(1) identifier(4) mapping_count(4) mapping_offset(4)`；
  ID mapping 每条 20B：`input_base, id_count, output_base, output_reference, flags`
  （id_count 语义按 Linux iort.c：区间长度 = id_count+1，0 表示单个 ID）。
- 节点类型（Linux actbl2.h）：0=ITS,1=Named component,2=PCI RC,3=SMMU(v1/v2),4=SMMUv3。
- Named components：`\_SB.GPU0`(0x740, 66 mappings)、`\_SB.JPGE`、`\_SB.ARPC`(58)、`\_SB.IPA`、
  `\_SB.USBA`、`\_SB.QDSS`、`\_SB.ADSP.ADCM`、`\_SB.SDC2`、`\_SB.UFS0`、`\_SB.URS0/1`、`\_SB.GPU0.AVS0`(36)。
- SMMU 节点：
  - `0x4fc`：base **0x03DA0000**，span 0x20000，model=3 (MMU-500) —— GPU SMMU
  - `0x30`：base **0x15000000**，span 0x100000，model=3 (MMU-500) —— Apps SMMU
- GPU0 的 66 条 ID 映射：前 20 条 → `0x4fc`（GPU SMMU），其余 46 条 → `0x30`（Apps SMMU）。
  例子（input → output_base，id_count=0 即单 ID）：
  - `0x3030000→0x0`、`0x3030004→0x1`、`0x3030008→0x4`、`0x303000c→0x5`、`0x3030005→0x401`、
    `0x3030001→0x400`、`0x3030002→0x800`、`0x3030003→0xc00`、`0x30a0000→0x2`、`0x30a0001→0x402` …
  - output_base 呈 0x400 步进（低 2 位/高位像是 SMMU 内部 stream 选择编码）。
  - 备注：摘要里说的 "GMU SID5" 可能对应 `0x303000c→out 0x5` 这一条（仍需确认）。
- qcsmmu 里的 `IoGetIommuInterface` 用法只是自检：`CreateDomain(FALSE,&d)` 后立即 `DeleteDomain(d)`，不参与实际映射。
- 待验证：OS IOMMU 接口（IoGetIommuInterface）的域是否覆盖 GPU SMMU —— 要 `AttachDevice(domain, PDO, InputMappingIdBase, MappingCount)` 实测；
  AttachDevice 需要目标设备的 PDO（GPU 的 ACPI PDO），我们目前只有 ROOT 测试设备的 PDO。

## 2026-12-16 22:1x：B 路线实测 —— IoGetIommuInterface + GPU PDO AttachDevice

- GPU 设备（ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0）在注册表 DeviceClasses 下登记了 9 个设备接口：
  064092b3-…、1024e4c9-…、1ca05180-…、**5b45201d-f2f2-4f3b-85bb-30ff1f953599**、7cffb67c-…、937ee9b6-…、
  a13a7a93-…、adfd9567-…、dbe4373d-…。
- `IoGetDeviceInterfaces({5b45201d-...})` → link `\??\ACPI#VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823#0#{5b45201d-...}`
  → `IoGetDeviceObjectPointer` 成功 → `IoGetDeviceAttachmentBaseRef` 拿到 PDO（!= dev）。
- `CreateDomain(TRUE, &dom)` 成功。
- `AttachDevice(dom, pdo, InputMappingIdBase, 1)` 结果：
  - `0x303000C`（IORT input→out 5，GMU）→ **`0xC0350019` ERROR_HV_OBJECT_IN_USE**
  - `0x3030000`（IORT input→out 0）→ **`0xC0350019`**
  - `0`、`5` → **`0xC0350010`**（winerror.h 里该位置是空号，推断=无效 input mapping id）
  → IORT 的 input ID 是被识别的；但 GPU 设备**已挂在某个域上**，不能再 attach。
- `QueryInputMappings`（iface[7]）→ `0xC0000002` STATUS_NOT_IMPLEMENTED（该 OS 版本未实现）。
- 注：`\Device` 目录枚举 + IoGetDeviceProperty(HardwareID) 不可靠（249 个只 15 个成功、无 ACPI 设备）；
  改用设备接口 GUID 是可靠办法。
- 注册表：`HQ\...\Control\GraphicsDrivers` 无 IOMMUFlags（默认没有强制 GPU isolation）；有 `Control\DmaSecurity` 键。
- 结论/待解：GPU 设备已被 OS 的默认 DMA/IOMMU 域占着（或其它 owner）。要抢过来要么拿到并 detach 原域
  （DetachDevice 需要原 domain handle，未知）；要么走 WDDM 官方 GPU isolation 路线（IOMMUFlags + 绑定真实 GPU 设备）；
  要么退回 ELISH 式直接写 SMMU。

## 2026-12-16 22:3x–22:4x：IOMMU EX (V2) 接口路径实测

- 日志助手加了 `ZwFlushBuffersFile`，崩溃后日志可保留；IommuExProbe 改为 stage 参数
  （`IommuExProbe=N`：1=只调 IoGetIommuInterfaceEx 并打印指针，2=+CreateDomainEx，3=+CreateDevice，4=+Detach/AttachEx）。
- `IoGetIommuInterfaceEx(Version=2, Flags=0, buf) → STATUS_SUCCESS`，`Version=2`，`Size=0xC0`（V2）。
  `DMA_IOMMU_INTERFACE_EX` 的 union 从 +0x10 开始：q[2]=CreateDomainEx、q[3]=DeleteDomain、q[4]=AttachDeviceEx、
  q[5]=DetachDeviceEx、q[22]=CreateDevice、q[23]=DeleteDevice。
- `CreateDomainEx(DomainType=0 Translate, 0, NULL, NULL, &dom) → SUCCESS`；DeleteDomain OK。
- `CreateDevice(PDO, &cfg, &dmaDev)` 两次：
  1. `cfg.NextConfiguration` 全零（Flink=NULL）→ **BugCheck 0x0A**（arg1=0x10 访问地址、arg2=0xF、arg4=0xfffff803566e95f4，
     在 IOMMU 接口代码区）；日志在 `iommuifex gpu pdo` 后中断（createdev 那行没有）→ 崩在 CreateDevice 内部。
     推测：framework 把 Flink(NULL) 当链表下一个节点，读 next->ConfigType（偏移 0x10）→ fault at 0x10。
  2. 改成 `InitializeListHead(&cfg.NextConfiguration)`（自环）→ 不再崩溃，返回 **`0xC0350019` ERROR_HV_OBJECT_IN_USE**。
- `DmaRemappingCompatible`：qcsmmu / qciommu / a690kmd 的服务键都没有设（qcdx 的服务名不是 qcdxkm8280，没找到键）。
- 结论：V1 AttachDevice 与 V2 CreateDevice 都因 **OBJECT_IN_USE** 失败 —— GPU 设备已被现有 IOMMU 机制占用/挂着
  （默认 DMA 域或别的 owner），我们拿不到它的 `IOMMU_DMA_DEVICE` token 就无法 DetachDeviceEx。
- 附带：`QueryInputMappings` 在此 OS 版本返回 STATUS_NOT_IMPLEMENTED。

## 2026-12-16 23:5x – 12-17 00:1x：B 路线——把真实 GPU 设备切到自研 KMD（WDDM3.0）

- 版本：`DXGKDDI_INTERFACE_VERSION` 0x5023 (WDDM2.0) → **0xF003 (WDDM3.0)**（常量在 SDK 的 d3dukmdt.h：
  WDDM2_9=0xE003, WDDM3_0=0xF003）；`init.Version = DXGKDDI_INTERFACE_VERSION_WDDM3_0`；
  `DXGK_DRIVERCAPS.WDDMVersion = DXGKDDI_WDDMv3_0`；加了 `IoMmuSecureModeSupported=1`、`DxgkDdiBeginExclusiveAccess/EndExclusiveAccess`。
- QueryAdapterInfo 新增并已实测被 dxgkrnl 询问：
  - 0x1D(29) WDDMDEVICECAPS → WDDMVersion 0x3000（在 StartDevice 之前被问）
  - 0x22(34) PHYSICAL_MEMORY_CAPS → HighestVisibleAddress=0xFFFFFFFFF (36-bit)
  - 0x23(35) IOMMU_CAPS → 0x5 = IommuIsolationSupported|DmaRemappingSupported
  - 0x15(21) FRAMEBUFFERSAVESIZE → 4 MiB；0x16(22) HARDWARERESERVEDRANGES → 空；0x1B(27) GPUVERSION → Bios "0000"/Arch "A690"
- INF 增加 ACPI\VEN_QCOM&DEV_0636 的安装段（`A690Gpu_Inst`）+ Hardware/Service 键 `DmaRemappingCompatible=1`；
  `pnputil /add-driver /install` 认为“up-to-date”不换，用 **`devcon update .\a690kmd.inf "ACPI\VEN_QCOM&DEV_0636"`** 强制换（成功）。
- 切换过程：GPU 设备现 driver=oem128/159 (a690kmd, 0.0.0.1)；vendor 原 driver（oem161 = qcdx8280-2026.inf,
  30.0.4375.5500）仍在 DriverStore：`qcdx8280-2026.inf_arm64_72d6003ed059a4bc`，可回滚。
- 迭代修掉了造成 `CM_PROB_FAILED_POST_START` 的 QAI unsupported：WDDMDEVICECAPS→0x3000、FRAMEBUFFERSAVESIZE、
  HARDWARERESERVEDRANGES、GPUVERSION（0x80 输出）等；之后设备曾报 OK。
- 但重启后仍 **CM_PROB_FAILED_POST_START**，日志走完 QAI 0x30 (PAGINGPROCESSGPUVASIZE) 后停止（无 QueryChildRelations、
  无 CreateAllocation）；屏幕黑（自研 KMD 无显示输出，预期）。怀疑：IOMMU caps 促使 dxgkrnl 建/挂域时撞上
  之前见过的 OBJECT_IN_USE，或 WDDM3.0 还缺某个必需项。
- 下一步候选：临时把 IOMMU caps 归零验证是否 IOMMU attach 导致 post-start 失败；给更多 DDI 加日志。

## 2026-12-17 09:4x–10:0x：GPU post-start 失败根因 = PostDeviceIsRenderOnly

- 恢复 IOMMU caps（revert 103ff06）后在 ROOT 测试设备（WDDM3.0）验证：整套 QAI
  （WDDMDEVICECAPS=0x3000、PHYSICAL_MEMORY_CAPS、IOMMU_CAPS=5、FRAMEBUFFERSAVESIZE、HARDWARERESERVEDRANGES、
  GPUVERSION、PAGINGPROCESSGPUVASIZE=1024MB）都通过，ROOT\DISPLAY\0000 / 0001 OK、无失败事件。
  → caps 应答本身没问题，WDDM3.0 在根设备上是好的。
- 真实 GPU 设备的失败原因在 `Microsoft-Windows-DxgKrnl-Admin` 事件 549：
  - VendorId 0x4D4F4351 (QCOM)，Status 3223191556 = **0xC01E0004 STATUS_GRAPHICS_INVALID_DRIVER_MODEL**
    ("driver stack doesn't match the expected driver model")，
    FailureReason = 20 = **StartAdapter_PostDeviceIsRenderOnly**。
  - 相同驱动在 ROOT 设备上不报此错 → 差别在于 GPU 是**主显示适配器**（接面板），dxgkrnl 不接受 render-only
    （StartDevice 返回 NumberOfVideoPresentSources=0、NumberOfChildren=0）作为它的 driver model。
- 结论：B 路线（把 GPU 切给自研 KMD）要继续，就必须让适配器至少具备"显示能力"的口径
  （sources>=1、children>=1、display DDIs / VidPN），即进入 Phase 3 显示 bring-up 的范畴；
  纯 render-only 的骨架只能用于 ROOT 测试设备。

## 2026-12-17 09:5x–10:0x：补最小显示能力（display DDI）

- 依据 `WDDM Driver and Feature Caps`：Full Graphics 要求 display 全套 DDI。参考 elish（行为参考，不抄代码）补了：
  - `StartDevice`: `*sources = 1; *children = 1`（原先 0/0 = render-only，被 dxgkrnl 拒）。
  - `QueryChildRelations`: 1 个 `TypeVideoOutput` child（ChildUid 0, HpdAwarenessAlwaysConnected）；
    `QueryChildStatus`: StatusConnection→Connected=TRUE、StatusRotation→0；`QueryDeviceDescriptor` 仍 NO_DESCRIPTOR。
  - VidPN DDI 一组：`IsSupportedVidPn`、`RecommendFunctionalVidPn`（NO_RECOMMENDED_FUNCTIONAL_VIDPN）、
    `EnumVidPnCofuncModality`（给 path 的 source/target 分配 mode set：1920x1200@60 A8R8G8B8 / signal）、
    `SetVidPnSourceAddress`、`SetVidPnSourceVisibility`、`CommitVidPn`、`UpdateActiveVidPnPresentPath`、
    `RecommendMonitorModes`（add 同一 mode）、`RecommendVidPnTopology`（NO_RECOMMENDED_VIDPN_TOPOLOGY）、
    `GetScanLine`、`QueryVidPnHWCapability`、`SetPointerPosition`、`SetPointerShape`。
  - QAI 新增：`DISPLAY_DRIVERCAPS_EXTENSION(16)`→0、`DISPLAYID_DESCRIPTOR(20)`→Length=0/pDescriptor=NULL。
  - `DxgkDdiQueryInterface`：对 `GUID_DXGK_MIPI_DSI_INTERFACE`（14f9db8b-...）返回 stub
    `DXGK_MIPI_DSI_INTERFACE`（DsiCaps/Transmission/Reset 空实现）；其余 GUID 仍 NOT_SUPPORTED。
- 实测（ROOT 设备）：
  - render-only 的 `PostDeviceIsRenderOnly` 失败**消失**，进入下一阶段：`StartAdapter_DpiFdoCreateRelatedObjectsFailed`
    （Status 仍 `STATUS_NOT_SUPPORTED`）。
  - 日志时序：QueryChildRelations → … → QueryInterface(7D1788D3 未认 & **DSI granted**) → QueryDeviceDescriptor x2 →
    QAI displayid → RecommendMonitorModes（create/add st=0 成功）→ **之后没有任何 KMD DDI 被调用** → 失败。
  - 给 display DDI 都加了日志；加了 QueryInterface GUID 日志；elish 的 QueryInterface 也是全部 NOT_SUPPORTED（不是主因）。
- 未解决：`DpiFdoCreateRelatedObjects` 里哪个调用得到 NOT_SUPPORTED。候选：QueryInterface 里其它 GUID
  （7D1788D3-92DB-4E8B-…、94BB3993-…）、child descriptor 细节（InterfaceTechnology 未设等）、或 dxgkrnl 内部对象创建。

## 2026-12-17 10:0x–10:1x：DpiFdoCreateRelatedObjectsFailed 排查（仍未解）

- 该失败（549, reason=11, status=STATUS_NOT_SUPPORTED）发生在 `RecommendMonitorModes` 成功返回之后；
  之后没有任何 KMD DDI 被调用（已给 display-related DDI 全加日志）。
- 已试过/已排除：
  - QueryInterface 对 DSI 已 grant（`QueryInterface DSI granted`），elish 对 QueryInterface 也是全部 NOT_SUPPORTED；
  - QueryChildRelations 的 child output caps 已按 elish 填：InterfaceTechnology=D3DKMDT_VOT_INTERNAL、
    MonitorOrientationAwareness=D3DKMDT_MOA_NONE、SupportsSdtvModes=FALSE → 失败不变；
  - QAI 全部被问到的类型都已应答（16/20 等）；RecommendMonitorModes create/add 都返回 0。
- `StartAdapter_*` reason 枚举顺序（从 dxgkrnl 字符串）：…10 DpiFdoConnectInterruptFailed / 11 DpiFdoCreateRelatedObjectsFailed /
  12 DpiFeatureStartDeviceFailed / 13 DpiGetDevicePropertyStringFailed / 14 FdoIsNotAPostDevice / 15 DpiFdoEnumChildDevicesFailed /
  … 20 PostDeviceIsRenderOnly /…（之前失败在 20；现在有 child 后改为失败在 11）。
- 两个未被识别的 QueryInterface GUID（dxgkrnl 内）：`7d1788d3-92db-4e8b-8e85-6cc56d87f1cc`、`94bb3993-c6c3-4da7-8949-a1138232e759`（未在 WDK 头里找到定义）。
- 下一步：逆向 dxgkrnl 里 DpiFdoCreateRelatedObjects 的实现（需要判定它依赖哪个 DDI/接口返回 NOT_SUPPORTED），
  或继续对照 elish 的 display 实现（它还没被问到的 VidPN DDI 之后才走到）。

## 2026-12-17 10:4x–11:0x：Ghidra 逆向 dxgkrnl —— DpiFdoCreateRelatedObjects 调用树（突破）

工具链：Ghidra 12.2 headless + 公共 PDB（`dxgkrnl.pdb`，签名 `537A440957D8BF494E59D47D5ADD96D51`）。
**关键**：把 PDB 放到 `/tmp/dxgkrnl.pdb`（与二进制同目录同名）后，Ghidra 的 PdbUniversalAnalyzer 自动应用符号——
除了 457 个公共符号，还应用了大量 C++ 修饰符号（Dpi*/Dmm*/MONITOR_MGR/ADAPTER_DISPLAY 等），足以导航。

### 定位到的真实函数地址（VA，ImageBase=0x140000000）
- `DpiFdoStartAdapter` = 0x1402cf118（主流程，失败时按 SVar46 记 reason）
- `DpiFdoCreateRelatedObjects` = 0x1402c4130（reason 11 对应的函数）
- `DpiFdoEnumChildDevices` = 0x1402c7e88（reason 15，调 QueryChildRelations / CreateChildDescriptor / AcpiExposeInfo）
- `DpiFdoInvalidateChildRelations` = 0x1403f28d0
- `DpiQueryIntegratedDescriptorWrapper` = 0x14006fcd0
- `DpiFdoQueryAdapterInfoIntegratedDisplay` = 0x1402cd8b0（QAI type=0x11=17 INTEGRATED_DISPLAY_DESCRIPTOR）
- `DpiFdoQueryAdapterInfoIntegratedDisplay2` = 0x1402cdb70（QAI type=0x17=23 INTEGRATED_DISPLAY_DESCRIPTOR2 + type=0x14=20 DISPLAYID）
- `DpiGdoCreateGdiObjects` = 0x1402e7e30；`DpiGdoSetupGdiParameters` = 0x1402e8848（纯注册表 \Control\Video\）
- `DmmInitializeAdapter` = 0x1402f0400（失败返回 DAT_1402f0790=0xC01E0335）
- `DpiDxgkDdiDisplayDetectControl` = 0x1402e3810；`DpiFdoHandleDisplayDetectControl` = 0x14006ef78
- `DpiPdoIsChildConnected` = 0x1402e6c98（内部调 DpiDxgkDdiQueryChildStatus = 我们的 QueryChildStatus）

### DpiFdoStartAdapter 中 reason 11 的确切位置
反编译确认：
```
auVar52 = DpiFdoCreateRelatedObjects(param_1, NumVidPnTargets, ...);
if (auVar52._0_4_ < 0) { WdLogSingleEntry1(2, ret); WdLogGlobalForLineNumber=0x4127; SVar46 = 0xb; }
```
即 reason 11 = `DpiFdoCreateRelatedObjects` 返回负数。

### DpiFdoCreateRelatedObjects 内部结构（4 个可能失败点）
1. 若 `(FDO+0xfc9 >>2 &1)`（集成面板 bit）→ `DpiQueryIntegratedDescriptorWrapper`
   → 仅在 child 声明了 integrated descriptor size 时才调 `DpiFdoQueryAdapterInfoIntegratedDisplay(2)`
   → 会调 KMD QueryAdapterInfo(type 17/23/20)。**我们 WDDM3.0 版本号 >0x960，走 Display2（type 23+20）。**
2. `DpiFdoInvalidateChildRelations(fdo, 6, ...)` —— **其返回值直接透传到 reason 11**
   → `DpiDxgkDdiDisplayDetectControl`：若 KMD 注册了 DisplayDetectControl DDI(bit3=1) 调我们的 DDI；
     否则(bit3=0)走 `DpiFdoHandleDisplayDetectControl`
   → type=0x2000000 分支循环 `DpiPdoIsChildConnected` → `DpiDxgkDdiQueryChildStatus`（我们的 QueryChildStatus）
3. 若 display-capable(FDO+0xfc8 bit0)：`DmmInitializeAdapter`（内部，可能调 VIDPN RecommendFunctionalVidPn）
4. `DpiGdoCreateGdiObjects` → 纯内核对象创建(\Device\Video0, \DosDevices\DISPLAY1, 设备接口) + `DpiGdoSetupGdiParameters`(纯注册表)

### 决定性否定发现
- **整个 dxgkrnl.sys 中没有任何 `0xC00000BB`(STATUS_NOT_SUPPORTED) 立即数**（Ghidra 全局 FindImmGlobal = 0 站点）。
  → NOT_SUPPORTED 不是 dxgkrnl 硬编码 return，而是从被调函数/KMD DDI 透传，或存在 DAT_xxx 全局里。
- 各候选返回点 DAT 常量实测值：
  - `DAT_1402f0790`(DmmInitializeAdapter 失败) = 0xC01E0335（非 NOT_SUPPORTED）
  - `DAT_14006f400`(HandleDisplayDetectControl 无效类型) = 0xC000000D INVALID_PARAMETER
  - `DAT_14006f408/0x40c` = 0x401E043C / 0x401E042F（STATUS_GRAPHICS 信息码，正数）
  - `DAT_14006f410` = 0xC000009A INSUFFICIENT_RESOURCES
  - `DAT_1402cdb60` = 0xC000009A；`DAT_1402d0de0` = 0xC0000059；`DAT_1402d0e14` = 0xC01E0320
- `DpiGdoSetupGdiParameters` 只做注册表操作，不调 KMD DDI。
- `DpiFdoHandleDisplayDetectControl` 的 0x2000000 分支：仅当 QueryChildStatus 返回负数才走失败路径。
  我们 QueryChildStatus 恒返回 SUCCESS → 不产生负数。

### 当前最强假设（待验证）
reason 11 的 NOT_SUPPORTED 来自 `DpiFdoInvalidateChildRelations` 透传的 DisplayDetectControl 路径，
但我们的 QueryChildStatus 恒 SUCCESS，所以**要么**失败在更靠前的集成面板分支（QAI 17/23，若我们的日志没覆盖到），
**要么** `DpiFdoCreateRelatedObjects` 之外的并行失败。注意：`DpiFdoEnumChildDevices`(reason 15) 已成功，
说明 QueryChildRelations/QueryDeviceDescriptor/CreateChildDescriptor 都过了。

### 下一步（决定性实验）
- 方案 A：注册 `DisplayDetectControl` DDI，让 `DpiDxgkDdiDisplayDetectControl` bit3=1 直接调我们的 DDI 并返回 SUCCESS，
  切断 `DpiFdoHandleDisplayDetectControl` 复杂内部路径。
- 方案 B：确认集成面板 bit(FDO+0xfc9 bit2)是否置位；若置位，应答 QAI 17/23(INTEGRATED_DISPLAY_DESCRIPTOR/2)，
  当前我们 KMD 未处理 type 17/23（会 NOT_SUPPORTED）。
- 方案 C：给 QueryAdapterInfo 未识别类型的默认分支也加一条日志，确认是否真没被问到 type 17/23。

## 2026-12-17 11:1x–11:3x：真机复测 + ETW trace（结果：仍 reason 11 NOT_SUPPORTED）

### 兜底方案（已部署，留用）
- 注册计划任务 `A690Watchdog`（AtStartup, SYSTEM, delay 30s, 跑
  `C:\Users\HUAWEI\a690kmd-skeleton\a690_watchdog.ps1`）。
- 协议：烧驱动前设 `HKLM\SOFTWARE\A690Test\PendingRevert=1`。watchdog 启动后：
  60s 后若 `ACPI\VEN_QCOM&DEV_0636` 服务=a690kmd 且 ProblemCode!=0 → 立刻 devcon 回滚原厂 INF 并重启；
  否则再等 240s，若仍为 a690kmd（无人工清除标志）→ 无条件回滚+重启；若已不是 a690kmd → 清标志退出。
  （新脚本不再使用 `a690_keep` 豁免，符合用户要求）
- 另外 Tailscale(Automatic) 一直在运行 → 即便黑屏仍能 SSH。
- 回滚 INF：`C:\Windows\System32\DriverStore\FileRepository\qcdx8280-2026.inf_arm64_72d6003ed059a4bc\qcdx8280-2026.inf`
- 实测：devcon update 到 a690kmd → STATUS=Error PROB=43；devcon update 回原厂 → Status=OK SVC=QCDX PROB=0。

### 真机复测结论
- 清除 9 个残留 `ROOT\DISPLAY\0000-0008` 后，绑真实 ACPI GPU：**仍然** Device Error PROB=43，
  event 549: Status 0xC00000BB, reason StartAdapter_DpiFdoCreateRelatedObjectsFailed（reason 11）。
  → 残留设备不是根因。
- 驱动包（10:08 的 a690kmd.sys，commit 1a264bc 构建）无变化；KMD 日志停在 RecommendMonitorModes（add st 0），之后无 DDI。

### ETW（Microsoft-Windows-DxgKrnl provider {802EC45A-...}）观察
- 用 `logman create trace a690dxg -p Microsoft-Windows-DxgKrnl 0xffffffffffffffff 0xff -o ... -ets` 抓到 13.6MB etl（tracerpt -> XML 158MB）。
- 有 DdiStartDevice 事件：先 (NumVidPnSources=32, ChildCount=0) 再 (1,1) 成功。
- DdiQueryChildRelations: ChildRelationSize=56 (=2×28), ChildCount=2 → **正常**：
  反编译 DpiFdoEnumChildDevices 里 buffer size = (NumChildren+1)*0x1c（多一个 sentinel slot）。
  两个 descriptor slot 的第 1 个 = 我们填的（0x1=TypeVideoOutput, 0x80000000=VOT_INTERNAL, 1=MOA_NONE, Hpd=1, AcpiUid=0, ChildUid=0），第 2 个全 0。
- DdiQueryDeviceDescriptor: 我们的返回 Status 0xC01D0001 (STATUS_MONITOR_NO_DESCRIPTOR) ✓
- **DdiQueryInterface 事件：dxgkrnl 在 StartDevice 前后两次查询 `{94bb3993-c6c3-4da7-8949-a1138232e759}`，我们返回 0xC00000BB（Status=...）**。
  （另一个未知 GUID 7d1788d3-… 也查过）— 目前看是可选能力探测（早于 StartDevice），未必是 reason 11 的根因。
- DdiDisplayDetectControl 事件只在别的 adapter（vendor）上下文出现；我们 adapter 期间没有（=bit3=0 走内部 Handle 路径，没调 KMD DDI）。
- DpiFdoStartAdapterFailed 事件: GraphicsVendorId=0x4D4F4351, Status=0xC00000BB, FailureReason=11。
- 无法拿到 WdLog(WPP) 行号（manifest trace 不含）；WPP 需要另找 control GUID。

### 仍待定位
- `DpiFdoCreateRelatedObjects` 内部 4 个候选里，按现有证据只剩 `DpiGdoCreateGdiObjects` 返回 NOT_SUPPORTED
  （其子调用：DpiAppendNumberToString / WdmlibIoCreateDeviceSecure / IoCreateSymbolicLink /
  IoRegisterDeviceInterface(GUID_DEVINTERFACE_DISPLAY_ADAPTER) / DpiGdoSetupGdiParameters(注册表) / IoSetDeviceInterfaceState）。
- 下一步候选：
  (a) 找到 dxgkrnl WPP trace GUID 拿 WdLog 行号（WdLogGlobalForLineNumber 会精确指向出错的分支）；
  (b) 在 KMD 侧制造差异实验（比如先注册 DisplayDetectControl DDI、或补答 94bb3993 接口）看是否改变；
  (c) 找一台有 display-capable 的开源 KMD（如 elish 的 DisplayEnable=1 是否真跑过 ACPI GPU0）参考。

## 2026-12-17 11:3x–11:5x：根因锁定 —— 缺 DxgkDdiUpdateMonitorLinkInfo（WDDM2.1+ 必需）

### 关键方法：从 WdLog ETW 拿行级调用链
- dxgkrnl 的 WdLog*（import 自 WATCHDOG.SYS）输出到 ETW provider
  `Microsoft-Windows-Watchdog-Events` {70e74dd8-39db-5f6f-6fd1-f5581b29e834}
  （EventID 101/102/103/104/106/107 等，按 Level 分）。
  `logman create trace ... -p Microsoft-Windows-Watchdog-Events 0xff... 0xff` 复现失败即可抓到。
- 事件字段：Return Address（=调用返回点 VA）、LogEntry、Level、Param1..5。
  用 `NtQuerySystemInformation(11)`（NtQuerySystemInformation 类=SystemModuleInformation）拿内核模块基址
  （本次 dxgkrnl base=0xFFFFF8033FB60000 size=0x4DF000）→ 把 Return Address 转成 RVA → 对 Ghidra 导出的
  函数表（DumpFuncs.java）做区间查找，直接落到源码级分支。
  （我们验证过：ReturnAddress 就是 blr 之后那条指令，其后紧跟 `mov w9,#line; str w9,[WdLogGlobalForLineNumber]`）

### 完整失败链（11:33:07.5469 的 WdLog 时间序）
```
DpiFdoStartAdapter (line 0x4127)
 → DpiFdoCreateRelatedObjects
   → DpiFdoInvalidateChildRelations (line 0x2e8e)
     → DpiDxgkDdiDisplayDetectControl → DpiFdoHandleDisplayDetectControl (line 0x4c6b)
       → DxgkQueryConnectionChanges (line 0x4f07)
         → DpiPdoHandleChildConnectionChange -_MonitorCreatePhysicalMonitor
           → MONITOR_MGR::_CreatePhysicalMonitor (line 0x87c)
             → DXGMONITOR::_InitializeMonitorWithDriver
               → DXGMONITOR::_UpdateLinkInfo (line 0x1033)
                 → vtable[0x38] KernelDriver::GetIntegratedDisplayLinkInfo  (非集成屏 → 负值)
                 → vtable[0x68] KernelDriver::UpdateMonitorLinkInfo
                    → ADAPTER_DISPLAY::DdiUpdateMonitorLinkInfo → KMD DDI DxgkDdiUpdateMonitorLinkInfo
                       ❌ 我们没注册 → NULL → STATUS_NOT_SUPPORTED (0xC00000BB)
```
- `_UpdateLinkInfo` 里：GetIntegratedDisplayLinkInfo 失败 (w21<0) → 调 UpdateMonitorLinkInfo 得 0xC00000BB
  → 因等于 DAT_140344240(0xC00000BB) 跳过「invalid NTSTATUS」日志 → 到 3441c0 → GetDriverVersion()>=0x960
  → 记 line 0x1033 → 返回 0xC00000BB → 逐层上抛 → reason 11。
- 注：此前所有猜测（child caps、QAI displayid、QueryInterface DSI、残留设备等）都不是根因。

### 修复（commit 1e9f3fb + 9c6631d）
- 在 a690kmd.c 加 `A690UpdateMonitorLinkInfo`：`p->MonitorLinkInfo.Capabilities.Value=0; DitheringSupport.Value=0;`
  保留 OS 填的 UsageHints，返回 STATUS_SUCCESS；注册 `init.DxgkDdiUpdateMonitorLinkInfo`。
- 另：devcon update 用相同 DriverVer 不会刷新 DriverStore 已存包（旧 sys 一直没换）；
  把 a690kmd.inf DriverVer 升到 12/17/2026,0.0.0.2（commit 9c6631d）才真正装上。
- CI 每次 -TestSign 生成新测试证书 → 必须把新的 a690kmd-test.cer 导入
  LocalMachine\Root + TrustedPublisher，否则 devcon 报 0x800b0109（catalog 验证失败）。

## 2026-12-17 11:47 之后：UpdateMonitorLinkInfo 修复生效 → 进入 UMD 阶段（DWM 崩）

- 装上新 KMD（DriverVer 0.0.0.2）后：
  - KMD 日志出现 `UpdateMonitorLinkInfo target` → 新 DDI 被调用；DxgKrnl-Admin 11:44:45 之后**不再出现 549**。
    → reason 11 / DpiFdoCreateRelatedObjectsFailed 确认已解决。
  - 启动继续往下：一堆 QueryInterface（GPU_PARTITION / brightness / DP / diagnostics…）、
    `IsSupportedVidPn` ×N、`EnumVidPnCofuncModality` pivot 1..5、`CreateDevice`，
    之后 KMD 日志进入 QAI type 24/25（NODEPERFDATA/ADAPTERPERFDATA）+ type 0（UMDRIVERPRIVATE, 0x730）的重复查询循环。
- 但屏幕黑 + 机器失联（Tailscale offline），系统其实没崩：
  - System 事件：11:47:10 起 `Win32k/263` 每 5 秒一次，持续到 13:07:54（1972 次）。
  - Application 日志：11:57:59 起 `dwm.exe` 在 `qcdx11arm64xum.dll`（原厂 UMD）里 0xc0000005 @0x156d0
    反复崩溃（约每 5s 一次，共 902 次，直到 13:08）。
  - 没有内核 bugcheck：事件 1001 里的 0x1C8 全是 `MANUALLY_INITIATED_POWER_BUTTON_HOLD`（用户长按电源）。
  - Watchdog 没触发（没有重启过 → 启动任务自然不跑）；这次失联的根因是"启动成功但 DWM 崩死循环"，不是崩溃重启。
- 恢复：用户在安全模式用发布名（oemNN.inf）删除 a690kmd 驱动包后重启，回到 QCDX 正常。
  - 注：`pnputil /delete-driver a690kmd.inf` 报"不是安装的 oem inf" → 必须用 `pnputil /enum-drivers` 里的发布名 oemNN.inf。
  - 当前：GPU=QCDX OK；a690kmd.inf 包仍在 DriverStore（未删掉，但未加载）；A690Watchdog 任务仍 Ready。
- 现状/下一步：
  - 仓库 `umd/` 是空的，`a690umd.dll` 不存在（INF 的 UserModeDriverName 指向它）。
    dxgkrnl 这个阶段加载/崩溃的是原厂 UMD `qcdx11arm64xum.dll`。
  - 下一步方向：a) 弄清启动成功后为何用的是 qcdx UMD（INF 的 UserModeDriverName=a690umd.dll 缺失时的回退？）
    b) 决定是补一个最小 UMD（a690umd.dll）还是设法让显示栈不与原厂 UMD 混用；
    c) 用 WdLog ETW + DWM crash 记录继续查。
  - 安全教训：这次黑屏（dwm 崩）不会触发内核 bugcheck，也不会重启 → 启动型 watchdog 救不了；
    下次真机实验需要一条"无需重启也能自动回滚"的机制（例如定时检查 + 不依赖重启的 revert）。

## 2026-12-17 14:2x–14:4x：最小 UMD 加载成功（UserModeDriverName 是位置列表）

- 新建 `umd/minimal/a690umd.c` + `a690umd.rc`：最小 D3D10/11 UMD 骨架
  （导出 OpenAdapter10 / OpenAdapter10_2；GetSupportedVersions / GetCaps；CreateDevice 把
  device funcs 表全填成 stub（返回0）+ pfnDestroyDevice；日志写 C:\Windows\Temp\a690umd.log）。
- build.ps1 增加 UMD 编译（cl.exe，MKSDK include：msvc include + wdk um/shared + sdk um/shared/ucrt），
  rc.exe 需要显式 /I；link /DLL /MACHINE:ARM64 /NODEFAULTLIB /ENTRY:DllMain + kernel32/user32（SDK um\arm64）。
- INF：`A690Gpu_AddReg` 补 UserModeDriverName（先前只有 ROOT 段写了 → 真机沿用 QCDX UMD 列表）；
  文件列表加 a690umd.dll；DriverVer 0.0.0.3→0.0.0.4。
- 关键发现（决定性的）：`UserModeDriverName` 是**按位置**的 MULTI_SZ：
  [0]=D3D9, [1]=D3D10, [2]=D3D11（MS 文档 “Enabling Support for the Direct3D Version 11 DDI”）；
  只写 1 个条目时 D3D11 槽为空 → D3D11CreateDevice 返回 0x887A0004 (DXGI_ERROR_UNSUPPORTED)，
  DWM 退回 d3d10warp.dll（dxdiag: DDI Version unknown, Feature Levels 空, D3D Status Not Available）。
  改写成 3 个条目（同一 a690umd.dll ×3）+ InstalledDisplayDrivers 后：
  - DWM 加载了 a690umd.dll（dwm 模块列表可见 …\a690kmd.inf_arm64_...\a690umd.dll）
  - a690umd.log: OpenAdapter10_2 → GetSupportedVersions → GetCaps → CalcPrivateDeviceSize → CreateDevice OK；
    pfnDestroyDevice / CloseAdapter 循环多次。
  - 但随后 d2d1.dll 崩溃（Explorer/TextInputHost/StartMenu/SearchHost 等，0xc0000005 @0xfcfbc，18 条），
    因为 stub 全返回 0/S_OK 但没真正创建资源 → D2D 拿到无效句柄而崩。
  → 已回滚 QCDX（Status OK, PROB 0），屏幕恢复。
- 下一步：stub 的“创建类”DDI 应返回失败（E_NOTIMPL/FAIL）让 D2D/DWM 优雅回退；或直接上
  Mesa d3d10umd+zink→turnip（WDDM KNL）的真 UMD。
- 经验：`UserModeDriverName` 必须 3 槽位填满（D3D9/D3D10/D3D11）；`InstalledDisplayDrivers` 也要设；
  devcon update 需要新 DriverVer 才会换 DriverStore 包；CI 新 cert 要导入 Root+TrustedPublisher。

## 2026-12-17 15:0x–15:4x：Mesa 26.2.7 d3d10umd UMD 构建成功 + 上机（仍黑屏）

### 构建（本地 Linux 交叉编译）
- 工具链：llvm-mingw 20261215 (clang 23.1.8, aarch64-w64-windows-gnu) + meson 1.12.1 venv (/tmp/mesavenv) + ninja。
- 源码：Mesa 26.2.7 tarball（26.3.1 已移除 d3d10umd）。
- 第一次构建的补丁：
  1) include/winddk 缺 WDK/SDK 头 → 拷入 d3d10umddi.h/d3dkmddi.h/d3dkmdt.h/d3dkmthk.h/d3dukmdt.h/d3dumddi.h/dxgiddi.h/dxmini.h/wmidata.h + d3d1xTokenizedProgramFormat.hpp + dxgitype.h/dxgiformat.h/dxgi.h
  2) Debug.cpp 的 __asm("int3") 在 aarch64 编不过 → 改 __debugbreak()（加 _M_ARM64/__aarch64__ 分支）
  3) 链接缺 ureg_*：meson.build 的 with_gfx_compute 判定加入 with_gallium_st_d3d10umd（否则 TGSI 源不编）
- 产出：build-umd-a690/src/gallium/targets/d3d10umd/a690umd.dll（11.8MB ARM64，导出 OpenAdapter10/OpenAdapter10_2 + 47 个 D3DKMT*）。
- meson 选项：-Dplatforms=windows -Dgallium-drivers=zink,softpipe -Dgallium-d3d10umd=true -Dgallium-d3d10-dll-name=a690umd -Dvulkan-drivers= -Dllvm=disabled -Dopengl=false ...（zink+softpipe；没带 vulkan driver）

### 上机
- DriverStore 写保护：DriverStore\FileRepository\a690kmd.inf_... 只有 SYSTEM/Everyone(RX) ACL →
  Copy-Item Access Denied；takeown /F <dir> /R /A + icacls <dir> /grant "Administrators:(OI)(CI)F" 后可写。
- 换上 Mesa a690umd.dll（11859456B）→ 杀 dwm 重启 → DWM (pid 16496) 的模块列表里出现了 Mesa a690umd.dll（+ d3d10warp）。
- 结果：没有 d2d1 崩溃（stub UMD 时会崩），但**屏幕黑屏**；KMD 日志 15:33:46 后没再增长（无新 D3DKMT 活动）。
- 已回滚 QCDX。
- 观察：DWM 里同时有 d3d10warp（可能回退 WARP）→ 我们的 Mesa UMD（zink 没有 vulkan 后端 + softpipe 兜底）→ 设备创建不成功之类的原因。
- 下一步（正道）：补 turnip 的 WDDM KNL 后端（tu_knl_wddm，参照 elish 的 D3DKMT 思路），以及 KMD 侧 D3DKMT 对应 DDI 的真实现
  （alloc/submit/fence），还有 KMD 的 GPU bring-up（GMU/SQE/CP）。
