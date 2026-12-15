# Adreno 690 (SC8280XP) WDDM KMD 参考实现对比与移植映射

- 日期：2026-12-16
- 目标：Adreno 690 / SC8280XP，Windows 11 ARM64 WDDM KMD
- 参考代码（本机克隆）：
  - `/tmp/kmdref/Adreno740-KMD`，commit `47b9dca`（2026-12-15），A740 / SM8550，WDDM 2.7，`AGPL-3.0-or-later`
  - `/tmp/kmdref/WOA-AT-ELISH/gpu-kmd`，commit `ba8a747`（2026-12-14），A650 / SM8250，WDDM 2.0 render-only，`GPL-3.0-or-later`
  - `/tmp/kmdref/WOA-AT-ELISH/gpu-mesa/mesa-26.2.7`，`src/freedreno/vulkan/tu_knl_wddm.cc`（MIT，1393 行）
- Linux 对照：v6.12 `a6xx_catalog.c`、`a6xx_gpu.c`、`a6xx_hfi.c`、`a6xx_gmu.c`、`arch/arm64/boot/dts/qcom/sc8280xp.dtsi`、`drivers/clk/qcom/gpucc-sc8280xp.c`（本报告中的 Linux 行号均来自这些文件）
- 标注约定：**[事实]** = 已从源码/文件直接核对；**[推断]** = 基于代码结构的判断，需实测；**[待验证]** = 必须先在测试机或固件上确认。

---

## 1. 两份参考 KMD 的模块架构

### 1.1 Adreno740-KMD (A740 / SM8550, WDDM 2.7)

源码总计约 **36,397 行**（`src/` 下 `wc -l` 统计，含头文件；另有 `a740_pm4.h`、`mdp_scanout.h`、`Adreno740.inf`、9 个 host 测试共 4,336 行）。特点是“完整功能驱动”：WDDM 2.7、VidMm、4-ring 抢占、GMU DVFS、DPU 9.0 显示 + DP Alt-Mode，硬件启动/中断/fence 都在 KMD 内。

| 模块 | 关键文件（LOC） | 关键位置 / 说明 |
|---|---|---|
| WDDM DDI / 设备 / 电源 | `src/ddi.c` (2,798)<br>`src/adreno740.h` (463)<br>`src/adreno740_escape.h` (136) | `DriverEntry` 在 `ddi.c:2697`，`DXGKDDI_INTERFACE_VERSION_WDDM2_7` 在 `ddi.c:2708`，DDI 表 `ddi.c:2709-2790`；`AddDevice/StartDevice/StopDevice` 在 `ddi.c:233/247/285`；`QueryAdapterInfo` 在 `ddi.c:733`，caps 中 `VirtualAddressingSupported=1`/`GpuMmuSupported=1` 在 `ddi.c:446-447`；`CreateDevice/CreateContext` 在 `ddi.c:799/833` |
| 内存管理 / VidMm / GpuMmu | `src/ddi.c`（分配部分）<br>`src/msm.c` (5,592)<br>`src/msm_drm_k.h` (348)<br>`src/msm_validate.h` (230)<br>`src/msm_present.h` (111) | `CreateAllocation` `ddi.c:1106`、`BuildPagingBuffer` `ddi.c:1675`、`CreateProcess` `ddi.c:1973`、`SetRootPageTable` `ddi.c:2078`；`msm.c` 提供 DRM/MSM ioctl 兼容层（经 `DxgkDdiEscape` 暴露）：`GemNew` `msm.c:2093`、`VmBind` `msm.c:3911`、`Syncobj` 在 `msm.c:3119`、`Submit` 在 `msm.c:3434`、`Escape` 在 `msm.c:4327`；驱逐/shrinker 在 `msm.c:1259,1601`；GART/aperture 映射 `ddi.c:886-1100`；aperture 1 GiB / commit 4 GiB 定义在 `adreno740.h:60-62` |
| 提交 / ring / 调度 / 抢占 | `src/a740_sched.c` (1,103)<br>`src/a740_sched.h` (466)<br>`src/eng.c` (902)<br>`src/eng_blt_fast.h` (251) | `SubmitCommandVirtual` `ddi.c:2106`、`PreemptCommand` `ddi.c:1663`；sched 提供 4 ring 状态机（`a740_sched.h:14` `A740_NR_RINGS=4`）、抢占记录/SMMU info/PM4 构造（`a740_sched.c:33-115,150-198`）、ARMv8 PTE 编码 `a740_sched.c:400`、`CP_SMMU_TABLE_UPDATE` 构造 `a740_sched.c:432`、3 级页表 walk `a740_sched.c:741`；`eng.c` 是软件/异步 worker：`EngThread` `eng.c:423`、`EngSubmitNodePrioEx` `eng.c:701`、`EngPreemptNode` `eng.c:797` |
| 中断 / fence | `src/hw.c`（ISR/DPC/fence 部分）<br>`src/ddi.c`（DDI 包装） | `HwBindInterruptLock` `hw.c:3117`；`HwIsr` `hw.c:3931`（DIRQL 中清 RBBM_INT_0、处理 fence bit 与 CP_SW 抢占）；`HwDpc` `hw.c:4124`；`HwArmFenceIrqDirql` `hw.c:3370`、`HwArmFenceIrq` `hw.c:3408`；`TgInterruptRoutine/TgDpcRoutine` `ddi.c:328/342`；fence 完成通知 `ddi.c:23-123`；`QueryCurrentFence` `ddi.c:2233`、`ControlInterrupt` `ddi.c:2241` |
| GPU 启动：GPUCC / 电源 | `src/hw.c` (6,291)<br>`src/smc_arm64.S` (20) | MMIO 基址 `hw.c:12-36`；`BootPowerAndGmuLocked` `hw.c:1549`：GCC/GPUCC 映射与 CX/GX GDSC、PLL（`hw.c:1588-1624`），GMU/CX_MISC/RSCC/PDC/SMMU 映射与固件读取（`hw.c:1632-1648`）；`HwStartLocked` `hw.c:2917` |
| GPU 启动：GMU / HFI | `src/hw.c` | 固件 `gmu_gen70200.bin` 读取 `hw.c:1645`；GMU fw 分段加载 `hw.c:1682-1700`；GMU 寄存器初始化 + 释放复位 `hw.c:1750-1775`；HFI 8 条消息 `hw.c:1845-1896`（PERF_TBL、BW_TBL、FEATURE_ACD、ACD、CORE_START、START、DCVS_VOTE） |
| GPU 启动：SQE / ZAP / CP | `src/hw.c` | `ProgramA740AndStartCpLocked` `hw.c:2023`；HWCG/GBIF/LLCC `hw.c:2027-2037`；UCHE GMEM 范围 `hw.c:2042-2043`（`0x01000000..0x012FFFFF`，3 MiB）；CP 寄存器/环/ME_INIT `hw.c:2100-2165`；SCM `CP_SMMU_APERTURE` 与 ZAP PAS13 `hw.c:2167-2243`；SQE `a740_sqe.fw` 读取/校验/拷贝 `hw.c:2932-2960`；ZAP 文件 `a740_zap.mbn` `hw.c:2177-2186` |
| SMMU / 页表 / 地址空间 | `src/hw.c`<br>`src/a740_sched.c`、`src/a740_sched.h` | CB0/CB2 偏移 `hw.c:135-136`（`0x20000`/`0x22000`）；GMU CB2（SID5, ASID2）编程 `hw.c:1711-1741`；3 级页表动态分配 `hw.c:878-1197`；`HwAsCreate` `hw.c:1273`；ASID 管理与 per-process AS 在 `hw.c:1250-1390`、`a740_sched.c:521-584`；39-bit IAS / 36-bit OAS 定义 `a740_sched.h:49-54` |
| 显示（DPU/MDSS/DSI/MPO/Vsync） | `src/disp.c` (9,277)<br>`src/disp_mpo.c` (1,268)<br>`src/disp_mpo.h` (390)<br>`src/disp_rotate.h` (334)<br>`src/disp_flip_sync.h` (260)<br>`mdp_scanout.h` (77) | DPU 9.0 / DSI6G 寄存器定义 `disp.c:248-284`；`DispStart` `disp.c:2544`、`DispStop` `disp.c:2911`、`DispPresentRects` `disp.c:4012`、`DispVsyncEnable` `disp.c:3431`；MDSS SMMU Stage-1/切换/恢复 `disp.c:832-1200`；MPO/旋转/翻页同步分别在 `disp_mpo.c`、`disp_rotate.h`、`disp_flip_sync.h` |
| DisplayPort / PHY / Retimer | `src/dp.c` (2,103)<br>`src/dp.h` (551)<br>`src/dp_hw_core.c` (2,442)<br>`src/dp_hw_core.h` (350) | Alt-Mode IPC `dp.c:1-50`；QMP v6 PHY `dp_hw_core.c:1071`；DP link/TU 计算 `dp_hw_core.c:566`；PS5169 retimer `dp_hw_core.c:773`；DISPLAY_CC/MMIO 访问 `dp_hw_core.c:1228-1375` |
| LLCC | `src/a740_llcc.h` (279)<br>`src/hw.c` | `HwLlcActivateLocked` `hw.c:1978`；LLCC 寄存器/GBIF 常量 `a740_llcc.h:17-69` |
| 日志 / 诊断 | `src/log.c` (372) | 环形日志、导出 |

### 1.2 WOA-AT-ELISH `gpu-kmd` (A650 / SM8250, WDDM 2.0)

源码约 **9,271 行**（含 `build.ps1` 77、`elishrgpu.inf` 76；C/头文件共 9,118 行）。特点是“最小 render-only + 自带上电/GMU/CP 启动”：WDDM 2.0、单 ring、无硬件中断（轮询）、显示仅可选 CPU 拷贝 escape；但 GMU/SQE/ZAP/SMMU/CP 启动链完整且按 a6xx 代际实现。

| 模块 | 关键文件（LOC） | 关键位置 / 说明 |
|---|---|---|
| WDDM DDI / 设备 / 电源 | `elishgpu.c` (4,859)<br>`elish_abi.h` (179) | 单文件承载 DDI：`DriverEntry` `elishgpu.c:4740`、DDI 表 `elishgpu.c:4764-4837`；`StartDevice` `elishgpu.c:2995`；`QueryAdapterInfo` `elishgpu.c:3497`（实现 `3305`）：`UMDRIVERPRIVATE` 返回 `elish_adapter_info`（magic `ELGP`、chip_id `0x06050002`、gmem `0x100000`，`elishgpu.c:3307-3323`）；`DriverCaps` WDDM 2.0、GpuMmu/VirtualAddressing（`elishgpu.c:3350-3373`）；`CreateProcess` `3535`、`SetRootPageTable` `3527` |
| 内存管理 / allocation / paging | `elishgpu.c` | `CreateAllocation` `3666`、`DescribeAllocation` `3764`、`GetStandardAllocationDriverData` `3806`、`Open/CloseAllocation` `3894/3917`；`BuildPagingBuffer` `4033`：`UPDATE_PAGE_TABLE` 写 ARM LPAE PTE `4043-4091`、`MAP_APERTURE_SEGMENT` `4092-4123`、`UNMAP` `4124-4133`；PTE 编码 `1822-1848`；aperture 512 MiB（`elishgpu.c:21`）、根表 1-4 GiB 限制（`elish_abi.h:19-20`）；`HighestAcceptableAddress=0xFFFFFFFFFull`（36-bit OAS，`elishgpu.c:3347`） |
| 提交 / ring | `elishgpu.c`<br>`elish_abi.h` | `SubmitCommand` `3969`、`SubmitCommandVirtual` `3979`（解析私有数据 `elish_submit` IB 列表 `3992-4004`）；`PreemptCommand` `4015`（软件记录）；`elish_abi.h:16-29` 定义 `ESB1` magic、最多 255 个 IB、GPU VA `0x40000000..0x100000000`；用户态 `tu_knl_wddm.cc:1030-1173` 组装 IB 列表 + `D3DKMTSubmitCommand` + `D3DKMTSignalSynchronizationObjectFromGpu2` |
| 中断 / fence | `elishgpu.c` | 无硬件中断路径：`EgInterruptRoutine` `3090-3101` 只计数并返回 FALSE（注释“W1 raises no interrupts”）；`EgDpcRoutine` `3103-3116`；`QueryCurrentFence` `4656`；完成依靠 ring/marker 轮询与软件完成，`Present`/`Escape` 只在需要时推进 |
| GPU 启动：GPUCC / 电源 | `gpu_boot.c` (801)<br>`gpu_boot.h` (16) | GPUCC 基址 `0x03D90000`/size `0x9000`（`gpu_boot.c:42-43`）；`EbGpuPowerUp` `gpu_boot.c:217`（GCC AHB、CX GDSC、CXO/GMU/SMMU/AXI 分支，使用 SM8250 偏移 `0x106C/0x1540` 等 `gpu_boot.c:39-48`）；后台启动线程 `EbBootThread` `gpu_boot.c:651`、`EgBootStart` `gpu_boot.c:744`；DDR vote 线程 `gpu_boot.c:392`（APPS_RSC_DRV2 `0x18220000`） |
| GPU 启动：GMU | `gmu_boot.c` (320)<br>`gmu_fw.c` (67)<br>`gmu_hfi.c` (613)<br>`gmu_regs.h` (99)<br>`gmu_run.c` (645) | `GmuRpmhInit` `gmu_boot.c:68`、`GmuStop` `109`、`GmuRpmhStart` `128`、`GmuFwPlace` `158`、`GmuBoot` `205`；固件解析 `GmuFwWalk` `gmu_fw.c:30`（按 ITCM/DTCM/DDR 写块）；HFI 布局/收发 `gmu_hfi.c:73-200`，启动 `GmuHfiStart` `547`；GMU 运行总流程 `GmuRunOnce` `gmu_run.c:331`（SMMU + 页表 + 固件 + GMU boot + HFI + GX + CP） |
| GPU 启动：SQE / ZAP / CP | `gpu_cp.c` (868)<br>`gpu_cp.h` (8) | `GpuCpRun` `gpu_cp.c:585`；SQE 读取 `a650_sqe.fw` `gpu_cp.c:603-623`；CP 寄存器初始化（a650 values）`gpu_cp.c:656-693`；`CP_ME_INIT` 8 dwords `gpu_cp.c:707-724`；`CP_MEM_WRITE` 魔数 `gpu_cp.c:737+`；ZAP ELF 加载 `GpuZapLoad` `gpu_cp.c:456`（SCM PAS13、SCM set remote state `gpu_cp.c:555`，ZAP 区域 `0x8681A000` / size `0x2000` `gpu_cp.c:408-409`，Windows RAM 冲突时改连续内存 `520-535`） |
| SMMU / 页表 | `gpu_smmu.c` (473)<br>`gpu_smmu.h` (62) | ARM SMMU-500（寄存器 `gpu_smmu.c:15-78`）；从 `SIDR1` 计算 context bank 基址 `95-104`；`GpuSmmuCommit` `211`：写 CBAR/CBA2R/TTBR0/TCR/MAIR、32-bit IAS、stream SMR/S2CR；`GpuSmmuSetup` `277`；fault 报告 `299`；stall-on-fault `440` |
| ABI | `elish_abi.h` (179) | KMD 与 turnip 共享 ABI：`elish_submit`（4096 B）、`elish_adapter_info`、escape 日志/present/scanpos；见 `elish_abi.h:16-140` |
| 显示 | `elishgpu.c`（可选） | 非 DPU 驱动：仅注册 1600x2560 面板模式并做 CPU 拷贝/位块到 framebuffer（`elishgpu.c:367-371` 帧缓冲常量，`1880-1950` `DisplayEnable` 参数，`2103`/`2215` CPU 拷贝）；无 DSI/DSC/DPU 编程 |
| 构建 / INF | `build.ps1` (77)<br>`elishrgpu.inf` (76) | `build.ps1:26` 定义 `DXGKDDI_INTERFACE_VERSION=0x5023`（WDDM 2.0 接口）；INF 将设备枚举为 `ROOT\ELISHGPU`（避免占用 ACPI GPU0 显示，`elishrgpu.inf:1-16`） |
| UMD (`gpu-mesa`) | `mesa-26.2.7/src/freedreno/vulkan/tu_knl_wddm.cc` (1,393) | D3DKMT WDDM KNL：`wddm_device_init` `346`（CreateDevice/CreatePagingQueue/CreateContext/CreateSyncObject）、BO 管理 `664-789`、提交 `1030-1173`、同步对象 `205-341`、`wddm_knl_funcs` `1228`、`tu_knl_wddm_load` `1299`；文件 SPDX 为 MIT |

### 1.3 关键结构差异（决定移植策略）

| 维度 | Adreno740-KMD | WOA-AT-ELISH gpu-kmd | 对 A690 的含义 |
|---|---|---|---|
| WDDM 接口 | 2.7，完整 DDI + VidMm | 2.0，render-only、根枚举 | PoC 先用 2.0 最小集降低变量；WDDM2.7 特性后续增量加 |
| 设备枚举 | 绑定实际 ACPI/显示设备 | `ROOT\ELISHGPU`，不动 GPU0 | 首次上车必须避免替换唯一显示驱动：优先根枚举或保留 BasicDisplay，再切 ACPI |
| GpuMmu | per-process 隔离、split TTBR0/TTBR1、39-bit | 39-bit PTE 格式、共享表、VA 1-4 GB | A690 可先共享 39-bit 表，后续再做 per-process |
| 提交/抢占 | 4 ring + HW preemption + A7XX CP_SMMU_TABLE_UPDATE | 单 ring，软件提交线程 | Phase 2 单 ring；抢占是 A7XX 实现，A690 需按 Linux a6xx 重写，不要直接搬 |
| 中断 | 真实 GIC SPI300 ISR/DPC，DIRQL 处理 RBBM | 无中断，轮询 | A690 需要 A6xx RBBM 中断 + GIC SPI300；A740 可参考框架，但 bit/寄存器语义要核对 |
| GPU 启动 | 全在 KMD：GPUCC/GMU/SQE/ZAP/CP/LLCC | KMD 内 `gpu_boot/gmu_*/gpu_cp/gpu_smmu`，原从 PEP 迁入 | Elish 的启动链路与 A690 同为 a6xx，最适合当行为参考 |
| 显示 | 完整 DPU 9.0 + dual DSI + DP | 仅 CPU 拷贝 framebuffer | A690 显示需按 SC8280XP Linux DPU/DSI/DSC 重写，A740 只参考 WDDM 显示框架 |
| 用户态协议 | MSM ioctl 兼容 + WSL2/GPU-PV | 自定义 `elish_abi.h` + `tu_knl_wddm.cc` | 可沿用 Elish ABI 设计（MIT 重写 UMD 侧），但 ABI 头不能直接复制 GPL 版本 |

---

## 2. 面向 A690 的移植映射

### 2.1 可以直接参考（架构/行为，不复制代码）

1. **WDDM 最小 DDI 集合与调用顺序**：Elish `elishgpu.c:4764-4837` 的 DDI 表、`StartDevice`（`2995`）、`QueryAdapterInfo`（`3305-3510`）、`CreateAllocation`（`3666`）、`BuildPagingBuffer`（`4033`）、`CreateProcess/SetRootPageTable`（`3535/3527`）、`SubmitCommandVirtual`（`3979`）。这套集合已被证明能在 Windows 11 ARM64 + testsigning 下启动并让 `tu_knl_wddm` 工作。
2. **a6xx 代际的 GPU 启动流程顺序**：Elish `gpu_boot.c:217`（GPUCC/CX）→ `gmu_run.c:331`（SMMU 表 + GMU）→ `gmu_boot.c:205`（GMU fw）→ `gmu_hfi.c:547`（HFI）→ `gpu_cp.c:585`（SQE/CP/ZAP）。A690 也是 a6xx，顺序与寄存器分组高度相似。
3. **GPUCC 寄存器偏移与 GDSC 操作**：A690 的 `gpucc-sc8280xp.c:383-399` 为 `cx_gdsc.gdscr=0x106c`、`gds_hw_ctrl=0x1540`、`gx_gdsc.gdscr=0x100c`、`clamp_io_ctrl=0x1508`，与 SM8250 `gpucc-sm8250.c:230-242` 相同；Elish 的 `gpu_boot.c:39-48,217-268` 可直接作为时序参考。**不要**参考 A740 `hw.c:78-93` 的 SM8550 GPUCC 偏移（`0x905C/0x9108/0x913C` 等）。
4. **SMMU-500 编程模型**：Elish `gpu_smmu.c:211-275` 的 CBAR/CBA2R/TCR/TTBR0/SMR/S2CR 顺序、fault 处理（`299`）、stall-on-fault（`440`）可复用；A740 `hw.c:1711-1741` 的 GMU CB2（SID5）和 `hw.c:878-1197` 的 3 级页表算法可参考。
5. **WDDM 中断/fence 架构**：A740 `hw.c:3931-4020`（HwIsr）、`hw.c:4124`（HwDpc）、`hw.c:3408`（arm）、`ddi.c:23-123`（fence 完成通知）提供了成熟模式；A690 只需替换为 A6xx RBBM 中断位和 GIC SPI300。
6. **`tu_knl_wddm.cc` 的 WDDM KNL 模型**：`tu_knl_wddm.cc:346-449`（设备/paging queue/context/sync）、`664-789`（allocation + Lock2 + Map）、`1030-1173`（IB 列表提交 + GPU 信号 fence）是 MIT 代码，可直接修改后作为 A690 UMD 起点；但其 ABI 头 `elish_abi.h` 的许可证需处理（见 §4）。
7. **显示框架部分**：A740 `disp.c:2544/2911`（Start/Stop）、`disp.c:3363/3371`（scanout 锁）、`disp.c:4012`（PresentRects）、`disp.c:832-1200`（MDSS SMMU handover）可参考 WDDM 侧结构，但 DPU 寄存器、DSI/DSC、面板时序必须换为 SC8280XP。

### 2.2 需按 a6xx/a7xx 代际修改

| 项目 | A740 (a7xx/SM8550) | A650/Elish (a6xx/SM8250) | A690 (a6xx GEN4/SC8280XP) 要求 |
|---|---|---|---|
| Chip ID | `0x43050a01`（`adreno740.h:23`） | `0x06050002`（`elishgpu.c:3316`） | `0x06090000`（`a6xx_catalog.c:1022`）；用户态 adapter info 也必须返回此值 |
| GMEM | 3 MiB，范围 `0x01000000..0x012FFFFF`（`hw.c:2042-2043`） | 1 MiB（`elishgpu.c:3317`） | **4 MiB**（`a6xx_catalog.c:1028`），UCHE_GMEM_RANGE 应为 `0x00100000..0x004FFFFF`（Linux `a6xx_gpu.c:960-966`：非 A740 家族范围下限 `SZ_1M`） |
| GPU 最大频率/OPP | 680 MHz（`adreno740.h:27`） | 未实现 DFS | SC8280XP OPP `270/410/500/547/640/655/690 MHz`（`sc8280xp.dtsi:2459-2508`），最高 690 MHz |
| GPUCC 偏移 | SM8550 偏移（`hw.c:78-93`） | SM8250 偏移（`gpu_boot.c:39-48`） | 与 SM8250 相同（`gpucc-sc8280xp.c:383-399`），使用 Elish 偏移 |
| GMU RSCC/PDC 基址 | RSCC `0x03D50000`、PDC `0x0B280000`（`hw.c:16,28`） | RSCC `0x03DE0000`、PDC `0x0B290000`（`gmu_regs.h:9-11`） | RSCC `0x03DE0000`、PDC `0x0B290000`（`sc8280xp.dtsi:2513-2517`）；GMU 窗口 0x34000（A740 为 0x26000，Elish 0x30000） |
| GMU 固件 | `gmu_gen70200.bin`（`hw.c:1645`） | `a650_gmu.bin`（`gpu_boot.c:695`） | `a660_gmu.bin`（`a6xx_catalog.c:1026`）；解析器应先验证 a6xx 格式（Elish `gmu_fw.c:30`），A740 的 gen7 分段解析（`hw.c:1682`）不适用 [待验证] |
| HFI 消息/带宽表 | 8 条消息、159 dword BW_TBL、ACD/FEATURE（`hw.c:1845-1896`） | a6xx 非 legacy 顺序（perf/bw/core_fw_start/start，`gmu_hfi.c:547`） | 使用 Linux `a690_build_bw_table`（`a6xx_hfi.c:419-447`）：1 个 level、DDR addr `0x50004/0x50000/0x500ac`、CNOC addr `0x5003c`；按 `a6xx_hfi.c:649-650` 选择 |
| SQE | `a740_sqe.fw`（`hw.c:2932`） | `a650_sqe.fw`（`gpu_cp.c:603`） | `a660_sqe.fw`（`a6xx_catalog.c:1025`）；文件头 4 字节版本 + payload 的读取方式同 Elish（`gpu_cp.c:603-623`），池大小按 payload 重新计算 |
| ZAP | `a740_zap.mbn`（`hw.c:2177`），区域 `0x9B09A000`（`hw.c:34`） | `a650_zap.elf`（`gpu_cp.c:761`），区域 `0x8681A000`（`gpu_cp.c:408`） | `a690_zap.mdt`（`a6xx_catalog.c:1033`，ELF 容器）；SCM PAS13 + `CP_SET_SECURE_MODE(0)` 流程可参考 A740 `hw.c:2167-2243`/Elish `gpu_cp.c:456-583`；区域 PA 不能照搬，必须查 SC8280XP 预留区或走 Elish 的“RAM 冲突则连续分配”回退（`gpu_cp.c:520-535`）[待验证] |
| CP 初始化常量 | A7XX：CP_APRIV_CNTL `0x6F` + BV `0x0F`（`hw.c:2051`），HANG_INT `0x40CFFFFF`（`hw.c:2045`），UCHE_CMDQ `0x0006690E`（`hw.c:2046`） | A650：APRIV `0x6E`（`gpu_cp.c:686`），HANG_INT `0x401FFFFF`（`gpu_cp.c:684`） | A690：`CP_APRIV_CNTL=0x6E`（Linux `a6xx_gpu.c:1086-1096`，bits 6/5/3/2/1）；HANG_INT `(1<<30)|0x4FFFFF`（`a6xx_gpu.c:1027-1028`）；`CP_CHICKEN_DBG=0x00028801`（`1062-1063`）；`RBBM_GBIF_CLIENT_QOS_CNTL=0`（`1066`）；`UCHE_CMDQ_CONFIG=0x90`（`1072-1073`）；`CP_PROTECT` 用 `a690_protect`（`a6xx_catalog.c:636-673`） |
| HWCG / GMU CGC | `kA740Hwcg` 54 项 + 写 `0x00AE=0x8AA8AA82`（`hw.c:2033-2034`）；GMU CGC `0x00020202`（`hw.c:1931`） | 无 a690 hwcg 表 | A690 用 `a690_hwcg`（`a6xx_catalog.c:453+`，Linux `a6xx_set_hwcg` `a6xx_gpu.c:408-476`），`gmu_cgc_mode=0x00020200`（`a6xx_catalog.c:1037`），`prim_fifo_threshold=0x00800200`（`1038`）；不能套用 A740 的 54 项表 |
| UBWC 配置 | A740 在 KMD 内另行处理 | 未实现（A650 不走 UBWC 渲染） | A690：`highest_bank_bit=16, amsbc=1, rgb565_predicator=1, uavflagprd_inv=2, macrotile_mode=1`（`a6xx_gpu.c:541-552`，A650/A660/A690/A730/A740 同组）；`MSM_PARAM_UBWC_SWIZZLE` 等参数需返回一致值 |
| 中断 | GIC SPI300，DIRQL 清 `RBBM_INT_0_STATUS`，one-shot fence bit（`hw.c:3931-4020`） | 无中断（`elishgpu.c:3090-3101`） | A690 GIC SPI 300（`sc8280xp.dtsi:2448`）；使用 A6xx `RBBM_INT_0_MASK`/`STATUS`/`CLEAR_CMD` 语义；GMU 中断 SPI304/305（`2518-2520`）。可参考 A740 的 one-shot/电平边沿处理与返回 `TRUE` 的约定，但中断位定义需按 A6xx 核对 |
| 抢占 | 4 ring，4192 KiB preempt record，`CP_SMMU_TABLE_UPDATE 0x53`（`a740_sched.h:16-28`、`a740_sched.c:432`） | 仅单 ring，软件 preempt | **A690 不要直接移植 A7XX 抢占**；Phase 2 单 ring，后续按 Linux a6xx 的 preemption/record 布局重写（`a740_sched.h` 的 A7XX 寄存器如 `0x8E50` 不适用） |
| 地址空间 | 39-bit IAS/36-bit OAS，split TTBR0/TTBR1，per-process AS | 39-bit PTE、共享根表、VA 1-4 GiB（`elish_abi.h:19-20`） | A690 `address_space_size = SZ_16G`（`a6xx_catalog.c:1040`）；SMMU 输出宽度从 `SIDR2/IDR2` 读回确认；PoC 可先用 39-bit IAS + 36-bit OAS 的模型，但 VA 窗口和 GMEM 下界（4 MiB）要调整 |
| SMMU stream / context | GPU CB0，GMU CB2 + SID5（`hw.c:135-136,1711`） | GPU bank1，GMU/CP bank 用 SID0 mask `0x401`（`gpu_cp.c:35`、`gpu_smmu.c:267`） | SC8280XP DT：GPU `iommus = <&gpu_smmu 0 0xc00>, <&gpu_smmu 1 0xc00>`，GMU `iommus = <&gpu_smmu 5 0xc00>`（`sc8280xp.dtsi:2449,2539`）。GPU 用 SID0/1（同域或两 context 需按 Linux 实现确认），GMU 用 SID5；mask `0xc00` 语义需对照 arm-smmu-qcom [待验证] |
| 显示硬件 | DPU 9.0 + DSI 6G v2.7.0，3048x2032@120 dual-DSI（`disp.c:248-284`） | 仅 CPU 拷贝，1600x2560（`elishgpu.c:367-371`） | SC8280XP 是双 MDSS（`sc8280xp.dtsi:4091,5377`，`mdss0_mdp@ae01000`、`mdss1_mdp@22001000`）、DPU 版本/DSI/DSC 不同；MateBook E Go 面板为 Himax HX83121A、1600x2560@60/120、双 DSI + DSC 1.1（见 `docs/C_KMD_FEASIBILITY.md` §3.3）。显示不能复用 A740 寄存器表，只能参考 WDDM/VidPn 框架和 MDSS SMMU 交接思路 |

### 2.3 必须从 Linux msm a690 重写的部分

1. **SC8280XP 平台资源与电源**：GPU/GMU/GPUCC/SMMU/PDC 地址（`sc8280xp.dtsi:2439-2607`）、GIC 中断号（GPU SPI300、GMU SPI304/305、SMMU SPI672/673/678-689）、GPUCC 时钟树（`gpucc-sc8280xp.c` 的 PLL/RCG/CBCR）、RPMh/RSC 电压与 OPP。Elish 的 SM8250 DDR vote（APPS_RSC `0x18220000`）不能照搬，SC8280XP 的 RSC/BCM/互连投票需重新移植。
2. **A690 专属初始化表与 ECO/保护寄存器**：`a690_hwcg`（`a6xx_catalog.c:453-507`）、`a690_protect_regs`（`636-671`）、`CP_CHICKEN_DBG=0x00028801`、`UCHE_CMDQ_CONFIG=0x90`、HANG_INT `0x4FFFFF`、UBWC 配置、`gmu_cgc_mode/prim_fifo_threshold`（`a6xx_gpu.c:1027-1073`、`a6xx_catalog.c:1034-1039`）。A740 的 54 项 HWCG、45 项 protect、A7XX 寄存器表都不能替代。
3. **A690 GMU HFI**：a660_gmu.bin 的固件分段装载与 a690 频点/带宽表（`a6xx_hfi.c:419-447`）、GMU/PDC/RSC 初始化、DCVS/PERF 表格式与 a6xx 一致部分需从 Linux `a6xx_hfi.c`/`a6xx_gmu.c` 重新核对；A740 的 ACD/159 dword BW_TBL 是 A7XX 路径，不能用 [推断]。
4. **ZAP `.mdt` + PAS13**：a690_zap.mdt 的 ELF/hash 段布局、SC8280XP 上 PAS13 的初始化/鉴权/复位调用、以及 Windows 下 zap 区域物理内存的取得方式。A740/Elish 的 SCM 调用号可参考，但区域 PA、ACPI/内存保留和失败回退必须按 A690 实测重写。
5. **A690 显示**：SC8280XP DPU（MDSS0/MDSS1）寄存器、DPU SMMU 的 stream/SID 与 splash handover、双 DSI 控制器、DSC 1.1 配置、Himax HX83121A 面板初始化/时序/背光、120 Hz DFPS、VidPn/Present 与 DWM 兼容。A740 `disp.c`/`dp.c` 的 9,000+ 行 DPU 9.0/DP 代码只能作为 WDDM 显示驱动组织方式和算法思路参考。
6. **A690 的抢占/多 ring 与 TTBR0 隔离**（Phase 2 之后）：A740 的 A7XX preemption record/`CP_SMMU_TABLE_UPDATE` 语义不适用于 a6xx；需从 Linux `a6xx_preempt.c`、`a6xx_gpu.c` 重新实现（或 Phase 2 先不做）。
7. **A690 的 GPU 工作频率/热/带宽管理**：A740 的 SM8550 DCVS/LLCC（`hw.c:1978`、`a740_sched.c:838-1078`）与 SC8280XP 不同；A690 需要 Linux OPP/interconnect + GMU HFI DCVS 的适配。
8. **UMD 侧 ABI 的 A690 化**：`elish_abi.h` 中固定参数（VA `0x40000000..0x100000000`、A650 chip_id、1 MiB gmem、512 MiB aperture）需改为 A690 值（chip_id `0x06090000`、gmem 4 MiB、VA 范围按 dxgkrnl/A690 SMMU 设计），并在 `tu_knl_wddm.cc:3305-3323` 对应修改；这些应在 clean-room 下重写。

---

## 3. A690 关键参数与 Linux 真值

### 3.1 `a6xx_catalog.c` 的 A690 条目（`linux v6.12`）

| 字段 | 值 | 行号 |
|---|---|---|
| chip_ids | `0x06090000` | `a6xx_catalog.c:1022` |
| family | `ADRENO_6XX_GEN4` | `1023` |
| SQE 固件 | `a660_sqe.fw` | `1025` |
| GMU 固件 | `a660_gmu.bin` | `1026` |
| GMEM | `SZ_4M` = **4 MiB** | `1028` |
| quirks | `ADRENO_QUIRK_HAS_CACHED_COHERENT \| ADRENO_QUIRK_HAS_HW_APRIV` | `1030-1031` |
| ZAP 固件 | `a690_zap.mdt` | `1033` |
| hwcg | `a690_hwcg`（`a6xx_catalog.c:453` 起） | `1035` |
| protect | `a690_protect`（寄存器表 `636-671`，`DECLARE_ADRENO_PROTECT(a690_protect, 48)` `673`） | `1036` |
| gmu_cgc_mode | `0x00020200` | `1037` |
| prim_fifo_threshold | `0x00800200` | `1038` |
| address_space_size | `SZ_16G` | `1040` |
| 固件路径 | `MODULE_FIRMWARE("qcom/a660_gmu.bin")` / `qcom/a660_sqe.fw` | `1053-1054` |

### 3.2 A690 的其他 Linux 初始化参数

| 参数/寄存器 | A690 值 | 来源行号 |
|---|---|---|
| UBWC | `highest_bank_bit=16, amsbc=1, rgb565_predicator=1, uavflagprd_inv=2, macrotile_mode=1` | `a6xx_gpu.c:541-552` |
| `REG_A6XX_RBBM_INTERFACE_HANG_INT_CNTL` | `(1 << 30) \| 0x4FFFFF` | `a6xx_gpu.c:1027-1028` |
| `REG_A6XX_CP_CHICKEN_DBG` | `0x00028801` | `a6xx_gpu.c:1062-1063` |
| `REG_A6XX_RBBM_GBIF_CLIENT_QOS_CNTL` | `0` | `a6xx_gpu.c:1066` |
| `REG_A6XX_UCHE_CMDQ_CONFIG` | `0x90` | `a6xx_gpu.c:1072-1073` |
| `REG_A6XX_CP_APRIV_CNTL`（`HAS_HW_APRIV`） | `BIT(6)\|BIT(5)\|BIT(3)\|BIT(2)\|BIT(1)` = `0x6E` | `a6xx_gpu.c:1086-1096` |
| GMEM VA 范围 | 下限 `SZ_1M`（A740 家族才用 16M），上限 `0x100000 + 4M - 1` = `0x4FFFFF` | `a6xx_gpu.c:960-966` |
| GMU 带宽表 `a690_build_bw_table` | `bw_level_num=1`；DDR cmds 3 条，wait mask `0x01`，addr `0x50004/0x50000/0x500ac`，data 均 `0x40000000`；CNOC 1 条，addr `0x5003c`，data `0x40000000/0x60000001` | `a6xx_hfi.c:419-447`；分派 `649-650` |
| `a6xx_hwcg` 选择 | `a690_hwcg`（数组始于 `a6xx_catalog.c:453`） | `a6xx_catalog.c:453-507` |
| `a6xx_set_hwcg` 写入的 GMU CGC | `GMU_AO_GMU_CGC_MODE_CNTL = gmu_cgc_mode (0x00020200)`，delay `0x10111`，hyst `0x5555`；RBBM_CLOCK_CNTL 最终写 `0x8AA8AA82` | `a6xx_gpu.c:408-476` |

### 3.3 SC8280XP 平台资源（对比 A740 需改的地址）

| 资源 | SC8280XP / A690 | 来源 | 与 A740 (SM8550) 差异 |
|---|---|---|---|
| GPU 寄存器窗口 | `0x03D00000` len `0x40000`；`cx_mem 0x03D9E000` len `0x1000`；`cx_dbgc 0x03D61000` len `0x800` | `sc8280xp.dtsi:2442-2447` | A740 使用相同 GPU base（`hw.c:14`），但 `cx_mem` 等需核对 |
| GPU 中断 | `GIC_SPI 300`（level high） | `sc8280xp.dtsi:2448` | A740 也是 SPI300，`A740_GIC_INTID_GPU 0x14C`（`hw.c:39`） |
| GPU 流 ID | `<&gpu_smmu 0 0xc00>, <&gpu_smmu 1 0xc00>` | `sc8280xp.dtsi:2449` | A740 GPU 用 CB0；Elish 用 bank1 SID0 mask `0x401`；需按 Linux 确认 mask |
| GPU OPP | 270/410/500/547/640/655/690 MHz | `sc8280xp.dtsi:2459-2508` | A740 680 MHz；Elish 未做 |
| GMU 窗口 | `0x03D6A000` len `0x34000` | `sc8280xp.dtsi:2513-2517` | A740 len `0x26000`，Elish `0x30000` |
| GMU RSCC | `0x03DE0000` len `0x10000` | `sc8280xp.dtsi:2514` | **A740 为 `0x03D50000`（`hw.c:16`）**；Elish 同标注 `0x03DE0000`（`gmu_regs.h:9`） |
| GMU PDC | `0x0B290000` len `0x10000` | `sc8280xp.dtsi:2515` | A740 `0x0B280000`（`hw.c:28`）；Elish `0x0B290000` 同 |
| GMU 中断 | `GIC_SPI 304`（hfi）、`GIC_SPI 305`（gmu） | `sc8280xp.dtsi:2518-2520` | A740 在代码中配置 GMU 中断；A690 需按两个 SPI 分别处理 |
| GMU 流 ID | `<&gpu_smmu 5 0xc00>` | `sc8280xp.dtsi:2539` | 与 A740 CB2/SID5（`hw.c:1711`）一致 |
| GPUCC | `0x03D90000` len `0x9000` | `sc8280xp.dtsi:2557-2559` | 与 Elish 相同基址/大小（`gpu_boot.c:42-43`）；A740 `0x9000` 但偏移不同 |
| GPUCC GDSC | CX `gdscr=0x106C, gds_hw_ctrl=0x1540`；GX `gdscr=0x100C, clamp_io_ctrl=0x1508`；CXO 常开 `0x109C` | `gpucc-sc8280xp.c:383-399,450` | **与 SM8250 一致（`gpucc-sm8250.c:230-242`）；A740 为 `0x905C/0x9108/0x913C`（`hw.c:78-93`）** |
| GPU SMMU | `0x03DA0000` len `0x20000`；全局中断 SPI 672/673 + CB 678-689；stream 映射见上 | `sc8280xp.dtsi:2573-2592` | A740 SMMU len `0x40000`（`hw.c:25`） |

### 3.4 固件与加载注意事项

- **文件名**：`a660_sqe.fw`、`a660_gmu.bin`、`a690_zap.mdt`（Linux `qcom/` 目录）。Windows 下需放在驱动可读路径（参考 A740 `hw.c:2932-2934`、Elish `gpu_boot.c:695` 的 `\SystemRoot\System32\drivers\...` 查找方式）。
- **SQE**：a660_sqe.fw 由 4 字节版本头 + 指令 payload 组成；Elish 以 `length-4` 拷贝到 SQE 池、按页对齐（`gpu_cp.c:603-623`），A740 同样跳过 4 字节头（`hw.c:2934-2959`）。A690 应以 a660_sqe.fw 实际大小决定池大小并写入 `CP_SQE_INSTR_BASE`。
- **GMU**：a660_gmu.bin 预计为 a6xx GMU 固件镜像（ITCM/DTCM/DDR 分段）；Elish `gmu_fw.c:30` 的解析方式是可参考基线。A740 `hw.c:1682-1700` 的 gen7 解析以 `0x00004000..0x00015000` / `0x60000000` 为界，**不可直接用于 a660**。需在测试机先用解析器 dump 镜像头确认 [待验证]。
- **ZAP**：`a690_zap.mdt` 是 `.mdt` ELF 容器（A740 的解析在 `hw.c:2177-2243` 查找 ELF magic `0x7F 'E' 'L' 'F'`、phdr、hash 段、SCM 调用 `0x42000201/0x42000202/0x42000205`；Elish 的 ZAP 在 `gpu_cp.c:456-583` 使用 SCM PAS13、`SCM set remote state`、`CP_SET_SECURE_MODE(0)`）。A690 需要验证：
  1. 固件文件名与 ELF 段布局；
  2. zap 区域物理地址来源及 Windows 下是否处于可用 RAM（Elish 已处理“区域在 RAM 中则用连续内存分配”的情况，`gpu_cp.c:520-535`）；
  3. SCM 调用在测试机上的返回值与权限。
- **固件许可证/分发**：a660_sqe.fw / a660_gmu.bin / a690_zap.mdt 来自高通固件包，受高通许可约束，不应提交进项目仓库或随自研驱动再分发；PoC 从测试机现有驱动包/ROM 读取并在运行时加载，文档中只记录路径与哈希。

---

## 4. 许可证约束与 clean-room 建议

### 4.1 许可证盘点

| 来源 | 许可证（已核对） | 说明 |
|---|---|---|
| `Adreno740-KMD` | **AGPL-3.0-or-later**（`LICENSE` 第 1 行；README 声明） | 强 copyleft，含网络交互条款（AGPL §13） |
| `WOA-AT-ELISH/gpu-kmd` | **GPL-3.0-or-later**（仓库 `LICENSE`；commit `ba8a747` 说明“原创部分 GPL-3.0-or-later；Mesa 改动仍 MIT”） | 强 copyleft |
| `gpu-mesa/mesa-26.2.7/src/freedreno/vulkan/tu_knl_wddm.cc` | **MIT**（文件头 SPDX，`tu_knl_wddm.cc:4`） | 但 `#include "elish_abi.h"` 指向 GPL-3.0 的 KMD 头文件（`elish_abi.h:1-4`），直接复用该头有许可证冲突风险 |
| `MahanYTT/s23-windows-11` | MIT（`docs/C_KMD_FEASIBILITY.md` §3.1 记录） | 可作为独立实现行为对照 |
| `Microsoft/graphics-driver-samples` | MIT（仓库 LICENSE；render-only-sample 为 KMD+UMD 骨架） | 建议作为闭源/自研骨架来源 |
| `Microsoft/Windows-driver-samples`（KMDOD） | **MS-PL**（根目录 LICENSE 已验证） | 显示驱动 DDI 参考；MS-PL 非 copyleft，可与自研代码并存但需保留声明 |
| Linux kernel `a6xx_*` | **GPL-2.0-only**（`a6xx_catalog.c` 文件头 SPDX） | 复制 Linux 代码/生成的头文件也会引入 GPL-2.0 义务；不要直接粘贴代码进非 GPL 兼容 KMD |
| 高通固件（`a660_sqe.fw` 等） | 高通专有许可 | 不等同于开源许可证；不要再分发 |

### 4.2 GPL/AGPL 对复用代码的影响

- **直接复制/改写 GPL-3.0 或 AGPL-3.0 代码到 KMD**：KMD（`Adreno690.sys`）构成衍生作品，分发时必须：
  - 以原许可证（GPL-3.0-or-later 或 AGPL-3.0-or-later）提供完整对应源码；
  - 保留版权、许可证和修改声明；
  - 不能附加限制（包括禁止反编译、限制再分发等）；
  - GPL-3.0/AGPL-3.0 的兼容组合：GPL-3.0 与 AGPL-3.0 可合并，合并作品按 AGPL-3.0 分发（注意两者均有 §13/相应条款；以 FSF 许可证兼容说明为准）。
- **与闭源组件混合**：如果自研 KMD 要与闭源 UMD/vendor 二进制或其他专有代码形成“单一衍生作品”并分发，会与 GPL/AGPL 冲突；驱动包中 GPL 部分与专有部分需要保持独立程序边界，且法律上是否构成单一作品需法务确认。
- **AGPL 的特殊性**：AGPL §13 要求通过网络交互提供源码；对本地内核驱动本身影响有限，但整个项目若同时含 AGPL 代码需按 AGPL 满足全部义务。
- **GPLv3 §6 Installation Information**：若分发到“User Product”且被禁止安装修改版，可能需要提供安装信息；驱动签名/测试签名场景需法务评估（非本报告法律意见）。
- **签名与许可证无关**：testsigning、EV + attestation、WHQL 等 Windows 签名要求不会豁免 GPL/AGPL 的开源义务；开源驱动同样可签名分发。
- **Linux GPL-2.0**：Linux 代码与 GPL-3.0/AGPL-3.0 单向兼容（GPL-2.0-only 不能直接并入 GPL-3.0 作品；`a6xx_catalog.c` 是 `GPL-2.0-only`），因此不能把 Linux `a6xx_*.c` 代码直接拷入 A740/ELISH 衍生作品；只能作为行为/参数参考或独立重写。

### 4.3 clean-room 建议

1. **选择清晰的许可证路线**：
   - 若接受开源：可直接以 Elish（GPL-3.0-or-later）为 base，吸收 A740 的 WDDM/中断/显示架构（合并作品按 AGPL-3.0-or-later 分发），这样最快；但必须公开完整 KMD 源码并遵守 GPL/AGPL。
   - 若目标是闭源/专有：**不要复制 GPL/AGPL 代码**。以 Microsoft `graphics-driver-samples`（MIT）或 `Windows-driver-samples/KMDOD`（MS-PL）为骨架，Elish/A740/Linux 仅作行为研究，采用 clean-room 重写。
2. **双团队/双仓库隔离**：一个“研究组”可阅读 GPL/AGPL 参考并产出不含代码的接口/寄存器/行为规格；一个“实现组”只读规格与公开文档（Linux 行为、寄存器表、DT 绑定、硬件手册）写代码；保留阅读记录与提交历史以证明独立实现。
3. **不复制具体表达**：
   - 不复制函数体、注释、变量名、错误日志文本、PM4 构造代码、寄存器数组逐项顺序；用独立数据结构重新表达；
   - `elish_abi.h` 这类与 UMD 共享的 ABI 头：研究其协议字段后，用自研命名和独立头文件重写（协议事实/接口约束本身不受版权保护，但头文件文本选择/编排可能受保护）；或联系作者获取 MIT 授权；
   - 若使用 Mesa 的 a6xx 寄存器定义，优先使用 Mesa 仓库中的 MIT 生成头/XML（`src/freedreno/registers/`），而不是 Linux GPL 头文件，避免 GPL 污染；Linux `a6xx_catalog.c` 中的常量值可作为事实核对。
4. **参数表的处理**：寄存器地址/位域/常量值属于硬件事实，可作为事实重新录入；但 `a690_hwcg`/`a690_protect` 这类整表应自行从 Linux/Mesa 寄存器定义与硬件文档生成，保留来源说明，不要整段复制 GPL 文件。
5. **合规工具**：引入 `reuse`/`scancode` 做许可证扫描；每个新文件头写 SPDX；维护 `docs/third-party-notices.md`（若走开源路线）或 `docs/clean-room-log.md`（若走闭源路线）。
6. **固件不进入仓库**：只记录文件名、期望哈希和运行时路径，避免再分发高通固件。

---

## 5. 推荐 PoC 起点

### 5.1 base 选择

**推荐基线：`WOA-AT-ELISH/gpu-kmd` 的 a6xx 启动链 + Microsoft render-only 骨架；`Adreno740-KMD` 仅作 WDDM 2.7/中断/显示架构参考；A690 真值全部来自 Linux `msm`（A690 catalog/DT/GPUCC）。**

理由：
- A690 与 A650 同为 a6xx，GPUCC 偏移（`0x106C/0x100C`）、GMU 基址/RSC/PDC（`0x03DE0000`/`0x0B290000`）、SMMU-500、CP 初始化、固件格式都更接近 Elish；A740 是 a7xx（SM8550），GPUCC、GMU、CP、抢占、显示寄存器均不同，直接搬会处处踩坑。
- Elish 已经验证了“KMD 自己完成 GPUCC→GMU→HFI→SQE→ZAP→CP→提交”的完整链，且代码量小（9.1k 行），最容易逐模块读懂和替换。
- Elish 的 WDDM 部分只是最小 render-only（WDDM 2.0）；如果 Phase 1 需要 WDDM 2.0 设备能力，可直接沿用其 DDI 集合；若目标是 WDDM 2.7/显示/多 ring，则在 Phase 1/2 之后再引入 A740 架构。
- 许可证分叉：**若项目接受 GPL-3.0-or-later 开源，可以用 Elish 作为实际代码 base（改动后整体 GPL-3.0-or-later，合并 A740 则 AGPL-3.0-or-later）**；**若项目要保持闭源，则不能直接改 Elish 代码，应以 Microsoft render-only-sample（MIT）为骨架，Elish 只作 clean-room 行为参考**。在未确定最终许可证前，建议先按 clean-room 方式落地，避免后续返工。

### 5.2 首批移植的 5 个模块/文件

| 序号 | 目标文件（建议路径） | 参考来源 | 首批内容 | 验收信号 |
|---|---|---|---|---|
| 1 | `kmd/ddi.c`（+ `kmd/a690.h`） | MS render-only sample（MIT）骨架；Elish `elishgpu.c:4740-4837,2995,3305-3510,3666,4033,3979` 行为参考 | `DriverEntry`/`DxgkInitialize`、`AddDevice/StartDevice/StopDevice`、`QueryAdapterInfo`（DRIVERCAPS、`UMDRIVERPRIVATE` 返回 A690 chip_id `0x06090000` + gmem `4 MiB`）、`CreateAllocation/DestroyAllocation`、`BuildPagingBuffer`、空提交 + 软件 fence、`QueryCurrentFence` | Win11 ARM64 加载成功，设备管理器/DxDiag 识别适配器，无 Code 43/BSOD；D3DKMT 测试完成 1000 次 alloc/submit/fence |
| 2 | `kmd/a690_power.c` | Elish `gpu_boot.c:39-48,217-268,651-744`；SC8280XP DT `sc8280xp.dtsi:2557-2559`；`gpucc-sc8280xp.c:383-399` | 映射 GCC/GPUCC；使能 GCC_GPU_CFG_AHB、GPUCC CX GDSC（`0x106C/0x1540`）、CXO/GMU/HUB/SMMU 时钟分支；GX GDSC（`0x100C`）由 GMU 上电后确认；按 SC8280XP OPP/RPMh 做最小投票 | 测试机执行后 CX/GX GDSC 状态正确、GPU 寄存器可读回 chip/version，不触发 SError/BSOD；失败可回退（不改显示设备） |
| 3 | `kmd/a690_gmu.c`（可拆 `a690_gmu_fw.c`/`a690_hfi.c`） | Elish `gmu_fw.c:30`、`gmu_boot.c:68-320`、`gmu_hfi.c:73-613`、`gmu_run.c:331-520`；Linux `a6xx_hfi.c:419-447,649-650` | 解析/装载 `a660_gmu.bin`；映射 GMU `0x03D6A000`、RSCC `0x03DE0000`、PDC `0x0B290000`；RPMh/PDC 初始化、GMU boot、HFI（perf/bw 表、`CORE_START`/`START`），使用 a690 带宽表 | GMU 固件 `FW_INIT_RESULT` 在超时内到达；HFI 收到 START ACK / FW 版本；GMU 日志有输出；重复启动/停止不挂死 |
| 4 | `kmd/a690_cp.c`（+ `a690_smmu.c` 可合并） | Elish `gpu_smmu.c:95-275,440`、`gpu_cp.c:456-583,585-790`；A740 `hw.c:1711-1741,2023-2243` 的 SCM/ZAP 流程参考 | 配置 SMMU CB（GMU SID5 独立 context；GPU SID0/1）；装载 `a660_sqe.fw`；按 A690 值初始化 CP（`0x6E` APRIV、`0x4FFFFF` HANG、`CP_CHICKEN_DBG 0x00028801`、`UCHE_CMDQ_CONFIG 0x90`、GMEM 4 MiB）；写 `CP_ME_INIT`，加载 `a690_zap.mdt`（PAS13）并退出安全模式；执行首个 `CP_MEM_WRITE`/fence 包 | CP_ME_INIT 后 memptr fence=1；ZAP 加载成功；首条 IB 执行并写回魔数；SMMU fault 为 0；可重复执行 |
| 5 | `kmd/a690_irq.c`（或并入 `hw.c`） | A740 `hw.c:3117,3370-3418,3931-4020,4124-4135`；`ddi.c:23-123,328-350`；Linux A690 DT 中断号 | GIC SPI300 绑定、RBBM_INT_0 MASK/STATUS/CLEAR_CMD、CP_SW/error/fence 位处理、DPC 唤醒等待者、memptrs 轮询与 fence 上报；`DxgkCbNotifyInterrupt/QueueDpc` 对接 | 硬件提交后 fence 能在中断/DPC 路径完成并被 dxgkrnl 观察到；无中断风暴/GIC disable；卸载/停止无残留中断 |

### 5.3 Phase 1 验收标准（最小 WDDM KMD 骨架）

对应 `PLAN.md` Gate 1，并细化为可执行项：

1. **构建与签名**：ARM64 交叉编译出 `Adreno690.sys`（WDK 10.0.26100 ARM64，`DXGKDDI_INTERFACE_VERSION` 按目标 WDDM 版本），生成 `.inf`/`.cat`，在 testsigning + Secure Boot off 的测试机可加载（`sc query`/设备管理器显示驱动已启动）。
2. **设备识别**：`QueryAdapterInfo` 返回正确 caps（`GpuMmuSupported=1`、`VirtualAddressingSupported=1`、`WDDMVersion` 正确）；`UMDRIVERPRIVATE` 返回 A690 chip_id `0x06090000`、GMEM 4 MiB；`DxDiag` 或自研 D3DKMT 测试能看到适配器。
3. **DDI 基本通路**：能完成 `CreateDevice`→`CreateAllocation`（system/aperter 段）→`BuildPagingBuffer`（UPDATE_PAGE_TABLE/MAP_APERTURE）→`SubmitCommand`（空命令）→软件 fence 完成→`DestroyAllocation`→`DestroyDevice` 全流程，重复 ≥1000 次无失败。
4. **无硬件风险**：Phase 1 内核不写 GPU/GMU/GPUCC 寄存器（或仅有只读芯片 ID 查询）；不接管/替换显示输出（保留 BasicDisplay 或根枚举设备），不修改 `qcdxkm8280.sys` 安装状态时可回滚。
5. **稳定性**：连续运行/启停/卸载 ≥30 分钟，无 BSOD、TDR、WHEA；`verifier` 基本检查通过；卸载后无对象/内存泄漏（驱动卸载计数归零）。
6. **可回滚**：有已验证的回滚脚本（禁用/卸载自研驱动、恢复原驱动/系统还原点），一次演练通过。

### 5.4 Phase 2 验收标准（A690 GPU 启动与命令提交）

对应 `PLAN.md` Gate 2，分三步验收：

**2a：GPU 电源与 GMU**
- GPUCC CX/GX GDSC 状态为 ON，GPUCC 时钟分支稳定；GPU 寄存器（RBBM 版本/chip id）可读且值符合 A690。
- `a660_gmu.bin` 装载成功，GMU `FW_INIT_RESULT` 到达期望值；HFI 收到 `CORE_START`/`START` 的 ACK，GMU 日志缓冲非空。
- `a660_gmu.bin` 解析无误（段数量/大小/校验）；无 GMU watchdog/AHB fence error；重复启动/停止 10 次无挂死。

**2b：SQE/ZAP/CP/首个 IB**
- `a660_sqe.fw` 校验通过并写入 SQE 池，`CP_SQE_INSTR_BASE` 读回匹配；`CP_SQE_CNTL=1` 后 SQE 运行。
- `CP_ME_INIT` 完成且 ring 内存中的 fence 计数由 0→1；`a690_zap.mdt` 经 PAS13 鉴权、`CP_SET_SECURE_MODE(0)` 成功（SMMU/CP 无 secure fault）。
- 一条最小 IB（`CP_MEM_WRITE` 写入已知魔数 + `CP_CACHE_FLUSH_TS` 写 fence）在 GPU 上执行：魔数正确回读，fence 值正确递增，SMMU fault 计数为 0。
- GMEM 4 MiB 范围配置正确（`UCHE_GMEM_RANGE_MIN=0x100000`，`MAX=0x4FFFFF`），未出现 GMEM 越界/保护 fault。

**2c：提交/中断/UMD 冒烟**
- 硬件中断 + DPC 路径下，提交 1000 条 IB、交替 fence，全部按序完成；无中断风暴、无 GIC 中断被 Windows 禁用、无 TDR。
- 通过 `DxgkDdiSubmitCommandVirtual`（或等价接口）接受 turnip 的 IB 列表 + 私有数据，`tu_knl_wddm`（改 A690 chip_id/GMEM/VA）能成功 `vkEnumeratePhysicalDevices`→创建 device→分配 BO→提交→等待 fence。
- `vk_smoke`/最小 offscreen 三角形或计算 shader 渲染结果与预期像素/缓冲一致；连续运行 ≥10 分钟无 hang/BSOD。
- 测试机可正常重启/关机/重新加载驱动；卸载自研驱动可恢复 BasicDisplay/原驱动，无遗留 GPU 运行态导致的 SoC 异常。

---

## 6. 待验证清单与风险

| 项 | 现状 | 验证方法 / 影响 |
|---|---|---|
| `a660_gmu.bin` 与 Elish `gmu_fw.c` 的格式兼容性 | [推断] 同为 a6xx 格式 | 在测试机离线解析固件头/段表，核对 ITCM/DTCM/DDR 地址范围；不兼容则按 Linux `a6xx_gmu.c` 重写解析 |
| `a690_zap.mdt` 的 ELF 段布局与 PAS13 区域 | [待验证] | 参考 A740 `hw.c:2184-2237` / Elish `gpu_cp.c:456-583`，在测试机先读 SCM 返回码和区域物理内存；确认 Windows 下预留区/连续内存方案 |
| SC8280XP GMU/RPMh/PDC/RSCC 投票 | [待验证] | 按 `sc8280xp.dtsi:2512-2540` 与 `a6xx_gmu.c` 重写；先在测试机只做必选电源/时钟，避免误写 APPS RSC TCS 影响系统 |
| GPUCC PLL/RCG 参数 | [待验证] | `gpucc-sc8280xp.c` 提供了 PLL 配置与时钟列表；Elish 的 SM8250 简单开 clock 方式能否满足 A690 的 690 MHz 需要实测 |
| SMMU stream/mask（0/1/5 + `0xc00`） | [待验证] | 对照 Linux `arm-smmu-qcom`/`a6xx` 实现；若 mask 语义不同，按 `SMR`/`S2CR` 实测调通 |
| GPU SMMU OAS/IAS 位宽 | [待验证] | 读 `SMMU_SIDR2`/`IDR2` 确认输出地址位宽；先与 Elish 一样用 36-bit OAS、39-bit IAS 的保守配置 |
| A690 中断位定义 | [待验证] | 对比 Linux `a6xx.xml.h`/A6xx 中断掩码，不要直接沿用 A740 `A740_RBBM_INT_FENCE_BITS`（A7XX 定义可能不同） |
| SC8280XP 显示（DPU/DSI/DSC/panel） | 已确认 Linux 上游支持，但 KMD 无参考 | Phase 3 单独工作流；先保留 BasicDisplay，最后再切显示；需要 Linux DPU/DSI/DSC 驱动与面板驱动逐块移植 |
| 固件许可证/再分发 | 已识别风险 | 只从测试机设备驱动包/ROM 运行时读取；不要提交固件二进制到仓库 |
| 许可证路线未定 | 已识别风险 | 在写第一行 KMD 前确定：开源 GPL/AGPL（可用 Elish/A740 代码）或闭源 clean-room（用 MS sample 骨架 + 行为参考） |

---

## 7. 结论

1. **架构参考优先级**：A690 启动/电源/CP/SMMU 以 **WOA-AT-ELISH（A650, a6xx）** 为主参考；WDDM 2.7 内存/中断/显示框架参考 **Adreno740-KMD**；A690 具体数值/寄存器/DT 资源以 **Linux msm A690** 为准。
2. **A690 关键真值**：chip_id `0x06090000`、`a660_sqe.fw` + `a660_gmu.bin` + `a690_zap.mdt`、GMEM **4 MiB**、`HAS_CACHED_COHERENT | HAS_HW_APRIV`、`gmu_cgc_mode=0x00020200`、`prim_fifo_threshold=0x00800200`、`address_space_size=16 GiB`；GPUCC 偏移与 SM8250 相同（`0x106C/0x100C`），GMU RSCC 为 `0x03DE0000`、PDC 为 `0x0B290000`，这些都与 A740 不同。
3. **许可证**：Elish 是 GPL-3.0-or-later，A740 是 AGPL-3.0-or-later，直接复用会要求整个 KMD 以兼容 copyleft 开源；若目标闭源，必须 clean-room，仅使用 MIT/MS-PL 的 Microsoft 示例骨架与独立重写的实现，`elish_abi.h` 也需重写。
4. **PoC 落地顺序**：Phase 1 先做不碰硬件的 WDDM 骨架（5 个模块中的 1 号文件）并验证回滚；Phase 2 依次打通 GPUCC→GMU/HFI→SMMU/CP/SQE/ZAP→首个 IB/中断 fence，最终以 Turnip offscreen `vk_smoke` 通过为 Gate 2。
