# C 路径调研报告：8cx Gen 3 / Adreno 690 自研内核态 WDDM KMD 可行性

- 日期：2026-12-16
- 目标设备：HUAWEI MateBook E Go 2023（Snapdragon 8cx Gen 3 / SC8280XP / Adreno 690），Windows 11 ARM64 10.0.29728
- 当前状态：用户态 Turnip（Mesa 26.3.1，`vulkan_freedreno.dll`）→ `libgsluser.dll` 31.0.14.0 → `qcdxkm8280.sys`（高通闭源 KMD）
- C 路径定义：自研 WDDM 内核态驱动（`.sys`）替代 `qcdxkm8280.sys` 接管 Adreno 690（含/不含显示）

---

## 1. 结论摘要

**技术上可行，但属于“重造一个 GPU 驱动”级别的大工程；目前没有找到任何针对 A690/SC8280XP 的 Windows WDDM KMD 开源项目，但有 3 个高度相关的 Adreno WDDM KMD 开源实现可以借鉴（A650、A740）以及完整的 Linux `msm`/freedreno A690 支持与 MateBook E Go 的 Linux 移植资料。**

关键判断：

1. **可行性证据充分**：
   - Adreno 650（SM8250，a6xx 同代）已有 9k 行级 WDDM 2.0 KMD 开源实现 + Mesa WDDM 用户态后端，能在 Windows 11 ARM64 上接管显示和渲染；
   - Adreno 740（SM8550，a7xx）已有 36k 行级 WDDM 2.7 完整“显示 + 3D + 预抢占 + GMU DFS”KMD；
   - Linux mainline 自 6.5 起支持 A690（SC8280XP），A690 固件/参数、GPUCC、GMU、SMMU 等资料齐全；
   - MateBook E Go（GK-W7X）在 Linux 上已验证显示（双 DSI + DSC 1.1，Himax HX83121A）和 Freedreno 690 GPU 均可用。
2. **最大缺口**：没有现成的 A690/SC8280XP WDDM KMD；需要把 a6xx KMD 参考代码移植到 A690，并补上 SC8280XP 平台（GPU 上电/GMU/固件/显示 DPU+DSI）适配。显示部分是主要工作量（参考项目里显示相关代码占大头）。
3. **风险高**：替换 `qcdxkm8280.sys` 意味着唯一显示/GPU 驱动被替换，参数错误可能 BSOD/黑屏/无法启动；需要测试机 + WinPE/系统还原。生产分发还需驱动签名（EV 证书 + Microsoft attestation/WHQL）与 HVCI 兼容。
4. **建议**：C 路径适合作为独立研究/备机项目分阶段推进；日常可用性和收益更高的路线仍是之前说的 A 路径（用户态自研 WDDM/ioctl 后端绕过 `libgsluser.dll`）。若启动 C 路径，建议先用 Microsoft `render-only-sample`/`KMDOD` 搭骨架，再以 `elish`（A650，同代、代码量小）为主参考移植到 A690。

---

## 2. 调研方法

- GitHub 仓库/代码检索（`gh api search/repositories`、仓库树读取、README/LOC 统计）；
- 网页检索（WDDM 文档、驱动签名、Linux 内核 A690 支持、MateBook E Go Linux 移植）；
- Linux mainline 源码检查（`a6xx_gpu.c`、`a6xx_catalog.c`）；
- 本机设备信息核对（PNP ID、Secure Boot/testsigning、KMD 与 `libgsluser.dll` 二进制导入/字符串分析）。

> 说明：以下社区项目活跃度/数据为 2026-12-16 查询结果。

---

## 3. 社区/GitHub 相关项目与资料

### 3.1 直接相关的 Adreno WDDM 内核驱动

| 项目 | 目标硬件 | 类型 / 关键点 | 许可证 | 参考价值 |
|---|---|---|---|---|
| [SharkyWoA/Adreno740-KMD](https://github.com/SharkyWoA/Adreno740-KMD) | Adreno 740 / SM8550（小米 Pad 6S Pro） | **WDDM 2.7 内核态显示 + 3D 驱动** `Adreno740.sys`；README：VidMm residency/lazy alloc/eviction、4-ring 预抢占、SMMU TTBR0 隔离、GMU HFI DVFS、DPU 9.0 零拷贝 scanout、4 平面 MPO3、120/144Hz DFPS、DP 输出等；源码约 **36k 行 C**（src 1.4MB+，`disp.c` 424KB、`ddi.c` 116KB、`hw.c` 268KB、`msm.c` 224KB） | **AGPL-3.0-or-later** | 目前最完整、最现代的 Adreno WDDM KMD 参考；a7xx，移植到 a690 需做代际裁剪；可学习 WDDM 2.7 提交/内存/显示/电源架构 |
| [sjkxciuciu/WOA-AT-ELISH](https://github.com/sjkxciuciu/WOA-AT-ELISH) | Adreno 650 / SM8250（小米平板 5 Pro） | **WDDM 2.0 内核驱动** `elishrgpu.sys`（源码注释为 render-only WDDM 2.0 KMD，实际接管显示 120Hz）；`gpu-kmd/` 约 **9.1k 行 C**：`elishgpu.c` 210KB + `gpu_boot/gmu_fw/gmu_boot/gmu_hfi/gmu_run/gpu_cp/gpu_smmu`；配套 `gpu-mesa/`（Mesa 26.2.7 改动，**含 `tu_knl_wddm.cc`**、d3d10umd+zink+turnip 栈） | **GPL-3.0-or-later**（原创部分；Mesa 改动 MIT） | **与 A690 同代（a6xx）**、代码量相对最小，最适合作为 A690 移植主参考；同时给出完整 UMD 栈（Turnip WDDM KNL + D3D11 via zink）思路 |
| [MahanYTT/s23-windows-11](https://github.com/MahanYTT/s23-windows-11) (`drivers/s23gpu`) | Adreno 740 / SM8550（Galaxy S23） | 实验性 WDDM 2.0 显示 + 3D KMD；`ddi.c` 52KB、`disp.c` 65KB、`hw.c` 79KB 等；文档里有大量踩坑记录（WHEA SError、GMU/SMMU/CP、test signing、fence、64-bit clipping 等） | MIT | 另一份 A740 WDDM 2.0 独立实现 + 详细故障/调试笔记，适合对照排错 |

相关 Companion 项目（同一作者/同一套栈，说明 UMD 侧可复用现有 Mesa）：
- [SharkyWoA/Adreno740-UMD-Mesa](https://github.com/SharkyWoA/Adreno740-UMD-Mesa)、[Adreno740-D3D11-DXVK](https://github.com/SharkyWoA/Adreno740-D3D11-DXVK)、[Adreno740-D3D12-VKD3D](https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D)
- [SharkyWoA/SharkyWoA-sheng](https://github.com/SharkyWoA/SharkyWoA-sheng)（整套 Windows 11 ARM64 移植，79★，AGPL-3.0）

### 3.2 Microsoft 官方 WDDM 示例/文档

| 资源 | 说明 |
|---|---|
| [Microsoft/graphics-driver-samples](https://github.com/Microsoft/graphics-driver-samples) | 含 **`render-only-sample`**（Ros，KMD+UMD 骨架）、**`compute-only-sample`**（MCDM/compute-only） |
| [Windows-driver-samples/video/KMDOD](https://github.com/microsoft/Windows-driver-samples/tree/main/video/KMDOD) | Kernel-mode display-only miniport 示例（WDDM 显示驱动 DDI 参考，MS-PL） |
| [WDDM driver and feature caps](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/wddm-driver-and-feature-caps) | Full Graphics / Display-Only / Render-Only 的 DDI 要求 |
| [MCDM overview](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/mcdm) | Compute-only（render-only without display）WDDM 2.0+ 子集 |
| [Attestation signing](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation) / [Code signing requirements](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-reqs) | 生产签名要求（EV 证书 + Partner Center attestation/WHQL） |

补充的非 Adreno 但同架构 WDDM 开源 KMD 参考：
- [Gl1ch5555/Adreno-GPU-win](https://github.com/Gl1ch5555/Adreno-GPU-win)（VirtIO-GPU WDDM 驱动，ARM64 Windows，Rust；上游 [Droid-VM/virtio-drivers-windows-rs](https://github.com/Droid-VM/virtio-drivers-windows-rs)，AGPL-3.0；不是硬件直驱，但展示了 ARM64 WDDM KMD + test-signing 安装流程）
- [erspicu/AprWindowsARMDriverPI5](https://github.com/erspicu/AprWindowsARMDriverPI5)（树莓派 5 BCM2712，V3D VideoCore-VII WDDM render KMD + Mesa v3dv winsys，另一种 ARM64 GPU KMD 参考；license 需核对）

### 3.3 高通/平台硬件资料

- **Linux mainline msm/freedreno 自 Linux 6.5 支持 Adreno 690**（SC8280XP / Snapdragon 8cx Gen 3）：
  - Phoronix: [Linux 6.5 Adding Qualcomm Adreno 690 Open-Source GPU Support](https://www.phoronix.com/news/Linux-6.5-MSM-Adreno-A690)
  - LWN: [drm/msm/adreno: GPU support on SC8280XP](https://lwn.net/Articles/932696/)
- Linux 内核 `drivers/gpu/drm/msm/adreno/a6xx_catalog.c` A690 条目（chip_id `0x06090000`，ADRENO_6XX_GEN4）：
  - 固件：`a660_sqe.fw`、`a660_gmu.bin`、ZAP `a690_zap.mdt`
  - GMEM：`4 MB`；quirks：`HAS_CACHED_COHERENT | HAS_HW_APRIV`
  - 另有 A690 专属保护寄存器/ECO 配置（`a690_hwcg`、`a690_protect`）
- 社区/开发资料：
  - [linux-surface/aarch64-firmware Issue #3](https://github.com/linux-surface/aarch64-firmware/issues/3)：确认 A690 使用 a660 gmu/sqe 固件 + a690 zap
  - [whitelewi1-ctrl/matebook-e-go-linux](https://github.com/whitelewi1-ctrl/matebook-e-go-linux)：MateBook E Go（GK-W7X）Linux 显示栈，面板 **Himax HX83121A，1600x2560@60/120Hz，双 DSI + DSC 1.1**，说明 SC8280XP DSI/DPU/panel 已被上游 Linux 支持
  - [right-0903/linux-gaokun](https://github.com/right-0903/linux-gaokun)：同机型 Linux 移植；feature 表显示 **Display works / GPU works — Freedreno 690 (`vulkan-freedreno`)**；含大量机型适配与调试记录
- 高通参考驱动仓库：[WOA-Project/Qualcomm-Reference-Drivers](https://github.com/WOA-Project/Qualcomm-Reference-Drivers)（`8280_QRD` 等参考平台驱动，可用于对照 8280 驱动组件/INF）

### 3.4 本机二进制侧观察

- 当前 KMD 路径：`C:\Windows\System32\DriverStore\FileRepository\qcdx8280-2026.inf_arm64_.../qcdxkm8280.sys`（3.3MB，KMDF/WDDM 驱动，imports `WDFLDR.SYS` 等）
- 设备 PNP ID：`ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0`
- `libgsluser.dll`（4.6MB）字符串显示其内部 ioctl 层：`ioctl_win_on_arm_cmdstream_issueibcmds / sharedmem_phys_alloc / sharedmem_mmap / device_waitirq / sharedmem_cacheoperation / syncobj_* / perfcounter_*` 等；它是 `qcdxkm8280.sys` 私有接口的用户态薄封装（也说明 A 路径可直接复刻这些 ioctl）。
- 本机当前 `Confirm-SecureBootUEFI = False`、`testsigning = Yes`（已经处于可加载测试签名驱动的状态；正式分发仍不满足生产签名要求）。

---

## 4. 技术可行性分析（A690 / SC8280XP）

### 4.1 需要自研的模块

1. **WDDM KMD 基础框架**
   - `DriverEntry`、WDM/KMDF 设备绑定、PnP/Power 回调、`DxgkInitialize`；
   - WDDM DDI：`DxgkDdiAddDevice/StartDevice/StopDevice`、`CreateDevice`、`CreateAllocation`、`DestroyAllocation`、`BuildPagingBuffer`、`SubmitCommand`、`PatchAllocation`、`Present`/`PresentDisplayOnly`（若接管显示）、`QueryAdapterInfo`、中断/DPC、TDR、fence/同步、预抢占、性能计数器等；
   - VidMm 内存管理：allocation 驻留/驱逐、系统内存与显存（这里是 UMA）、GPU VA（GpuMmu，A690 39-bit VA）、PTE 管理、分页缓冲。
2. **A690 GPU 上电与启动（参考 Linux msm `a6xx` 驱动）**
   - GPUCC/RPMh/regulator 时钟与电源域；
   - GMU 固件加载与 HFI（A690 用 `a660_gmu.bin` 兼容）；
   - SQE 固件（`a660_sqe.fw`）、ZAP 固件（`a690_zap.mdt`）鉴权/加载；
   - SMMU（ARM SMMU）页表与域配置；
   - CP 环形队列/IB1 命令提交、中断与 fence 完成、GMEM（4MB）与 CCR 配置、缓存维护。
3. **显示输出（若替换整颗 GPU 的 KMD，这是必需项）**
   - SC8280XP MDSS/DPU、DSI 双链路、DSC 1.1（MateBook E Go 面板 Himax HX83121A 1600x2560@120Hz）、背光（DSI 0x51）、DP Alt-Mode（可选）；
   - 参考项目显示代码占比很高：Adreno740-KMD 的 `disp.c` 424KB、`dp.c`/`dp_hw_core.c` 190KB，另有 MPO/旋转/DFPS 等。
4. **用户态栈配套**
   - Mesa Turnip 需要 WDDM 后端（`tu_knl_wddm.cc`），把 BO 分配/提交/fence 对接到自研 KMD 的 DDI（elish 项目已验证该路线，可与我们的 GSL 后端并存做 fallback）；
   - 若要 D3D11/12：可复用 d3d10umd+zink / DXVK / vkd3d-proton（参考现成项目）。
5. **签核与安全**
   - 测试阶段：`testsigning on` + 关闭 Secure Boot（本机已是该状态）；
   - 发布阶段：EV 证书 + Microsoft Partner Center attestation signing（或 WHQL/HLK）；驱动需 HVCI/DSE 兼容；不能有可写可执行段等。

### 4.2 关键难点与风险

| 风险 | 说明 | 缓解 |
|---|---|---|
| 显示接管 | 8cx Gen 3 的显示与 GPU 一体；替换 KMD 后原厂显示路径失效，若自研 KMD 显示未就绪会黑屏/只能 BasicDisplay；面板双 DSI+DSC 复杂 | 分阶段：先做 KMD 骨架/渲染；显示代码从 Linux DPU/DSI 与 Adreno740-KMD 参考移植；保留原驱动安装包/恢复镜像 |
| 无法与 vendor KMD 共存 | 同一 ACPI 设备只能绑定一个 function driver；第三方 KMD 不能调用 `qcdxkm8280.sys` 私有接口（内核侧无 D3DKMT 用户态 API） | 只能替换；或走 A 路径（用户态 ioctl 后端） |
| 电源/固件 | Windows ACPI 表可能没有 Linux DTS 那样的 GPU 电源/时钟描述；厂商 KMD 自己管理 RPMh/secure PIL 等 | 先 dump ACPI/驱动行为，参考 Linux `a6xx` + `gpucc-sc8280xp`；必要时逆向 vendor KMD 初始化序列 |
| 稳定性 | WDDM 对 fence/TDR/预抢占要求严格；错误会 BugCheck（如 0x119 INVALID_FENCE_ID_REPORTED）或 WHEA SError | 参考 S23/Adreno740 调试笔记；先用 Microsoft sample + 简单测试 KMD 验证框架，再逐步加硬件 |
| 许可证 | Adreno740-KMD 为 AGPL-3.0-or-later；elish KMD 为 GPL-3.0-or-later；复用代码需按相应许可证开源/声明；Mesa UMD 可保持 MIT | 提前选定许可证策略；自研或按 GPL/AGPL 发布 KMD |
| 签名与分发 | 测试签名要求用户关闭 Secure Boot；生产签名需 EV 证书与微软审核；HVCI 兼容 | 研究阶段用 testsigning；对外发布前走 attestation/WHQL |
| 工作量 | 对标实现：A650 KMD ~9k 行（最小显示+渲染栈）、A740 KMD ~36k 行（显示/多平面/DP/预抢占等）；A690 需额外移植调试 | 估算：单人兼职数月至一年以上；小团队数月~一年；先做 PoC 评估 |

---

## 5. 方案对比（建议保留 A 路径作为主线）

| 方案 | 层次 | 优点 | 代价/风险 |
|---|---|---|---|
| 当前 GSL 用户态 | 用户态 → `libgsluser.dll` → qcdxkm8280 | 已稳定可用，验证通过 | 依赖高通用户态库与 ABI，无法用内核对象/抢占/零拷贝共享 |
| **A. 自研用户态 WDDM/ioctl 后端** | 用户态 → D3DKMT/DeviceIoControl → qcdxkm8280.sys | 绕过 `libgsluser.dll`，拿到更底层内核接口/内存/同步能力；风险可控、可回滚；不替换 KMD、不黑屏 | 需逆向 `ioctl_win_on_arm_*` 私有结构与 ABI，错误 ioctl 可能 BSOD，需探针分步验证 |
| **B. 自研 render-only WDDM KMD** | 内核态 → 硬件 | 完全自主提交/内存/调度；可无显示时配合 BasicDisplay？ | 仍需替换设备唯一驱动；无显示接管则桌面可能落回 BasicDisplay；A690 硬件 bring-up 工作量大 |
| **C. 自研完整 WDDM KMD（显示+3D）** | 内核态 → 硬件 | 真正替代 `qcdxkm8280.sys`，摆脱 vendor 栈，可控性最高 | 工程量最大（显示+GPU+电源+固件+签名+稳定性）；风险最高 |

> 关于 render-only：Microsoft 文档确认存在 Render-Only / Compute-Only (MCDM) 驱动类别（可无显示 DDI），但在这台笔记本上 Adreno 690 是唯一 GPU/显示源；如果只装 render-only KMD，系统显示通常退回 Microsoft Basic Display Adapter（无 GPU 加速桌面），而 GPU 设备所有权仍要求替换 vendor KMD，不能与 vendor KMD 并行绑定同一设备。

---

## 6. 建议的分阶段路线（如果决定启动 C 路径）

**Phase 0：环境与资料（2–4 周）**
- 准备独立测试机/双系统或至少 WinPE+驱动回滚方案（避免在主力 MateBook 上直接卸载 vendor KMD）；
- 搭建 WDK 10.0.26100 ARM64 构建环境（参考 elish `build.ps1` 的 NuGet WDK/SDK 方式）；
- 编译并运行 Microsoft `KMDOD`/`render-only-sample` 骨架，熟悉 WDDM DDI 与测试签名加载；
- 精读 `elish` gpu-kmd（A650，同代）与 `SharkyWoA/Adreno740-KMD` 的 `ddi.c/hw.c/msm.c` + `disp.c`，列出 A690 差异清单；
- 整理 A690 固件（`a660_sqe.fw`、`a660_gmu.bin`、`a690_zap.mdt`）与 Linux A690 驱动配置（`a6xx_catalog.c`/`a6xx_gpu.c`）。

**Phase 1：最小 WDDM KMD 骨架（1–2 个月）**
- 目标：绑定 `ACPI\VEN_QCOM&DEV_0636`，注册 WDDM 适配器，能创建/销毁 allocation、响应 QueryAdapterInfo、完成一次空提交并上报 fence；先不碰复杂硬件；
- 在测试机验证不触发 BSOD/TDR；建立日志与恢复脚本。

**Phase 2：A690 GPU 启动与提交（2–4 个月）**
- 移植/实现 GPUCC/RPMh 上电、GMU HFI、SQE/ZAP 加载、SMMU、CP ring、IB1 提交、中断/fence；
- 先用自研内部测试路径（内核态读写 GPU 内存/提交测试 IB）验证；再接 Turnip WDDM KNL（参考 elish `tu_knl_wddm.cc`）跑现有 `vk_smoke` 的 offscreen 分支。

**Phase 3：显示 bring-up（2–4+ 个月，视要求而定）**
- 移植 Linux `msm` DPU/DSI/DSC 配置与 MateBook E Go 面板时序；
- 实现 WDDM 显示路径/翻转/背光；若只做渲染研究可暂时不接管显示（系统用 BasicDisplay）。
- 实现 D3D11/12 支持（d3d10umd+zink / DXVK / vkd3d-proton）与 PnP/电源/挂起恢复。

**Phase 4：稳定化与签核（数月）**
- 长时间 3DMark/游戏/睡眠唤醒/热插拔/驱动卸载测试；HLK/DSE/HVCI 检查；正式签名与发布流程。

**预估**：按 9k~36k 行参考实现与 A690 平台适配，个人业余投入预计 **6–12 个月以上**；小团队专注投入也需数月到一年。建议先设定 Phase 0/1 的 PoC 验收点再决定是否继续。

---

## 7. 近期可执行的下一步（低风险）

1. **先完成 A 路径探针**（用户态，不替换驱动）：
   - 写 `wddm_probe.exe`：通过 `D3DKMT` 打开 Adapter、查询 KMD 版本/内存/引擎；再只读探测 `libgsluser.dll` 用到的 `ioctl_win_on_arm_*` 结构（参考 strongtz WDDM 后端 + libgsluser 字符串）；
   - 目标：确认能否用自研用户态代码完成内存分配/提交，不需要先写内核驱动。
2. **并行做 C 路径桌面研究**：把 `elish`/`Adreno740-KMD`/`S23 s23gpu` 的架构整理成对照表；在 CI 上编译 Microsoft `KMDOD`/`render-only-sample`，先验证测试签名加载流程。
3. **恢复与安全**：在尝试替换 KMD 前，备份原驱动包、创建系统还原点/WinPE U 盘；主力机不要直接卸载 `qcdxkm8280.sys`。

---

## 8. 参考资料链接汇总

- SharkyWoA/Adreno740-KMD: https://github.com/SharkyWoA/Adreno740-KMD
- SharkyWoA 系列 UMD:
  - https://github.com/SharkyWoA/Adreno740-UMD-Mesa
  - https://github.com/SharkyWoA/Adreno740-D3D11-DXVK
  - https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D
  - https://github.com/SharkyWoA/SharkyWoA-sheng
- sjkxciuciu/WOA-AT-ELISH: https://github.com/sjkxciuciu/WOA-AT-ELISH
- MahanYTT/s23-windows-11: https://github.com/MahanYTT/s23-windows-11
- Gl1ch5555/Adreno-GPU-win: https://github.com/Gl1ch5555/Adreno-GPU-win
- erspicu/AprWindowsARMDriverPI5: https://github.com/erspicu/AprWindowsARMDriverPI5
- Microsoft/graphics-driver-samples: https://github.com/Microsoft/graphics-driver-samples
- Microsoft/Windows-driver-samples KMDOD: https://github.com/microsoft/Windows-driver-samples/tree/main/video/KMDOD
- WDDM caps: https://learn.microsoft.com/en-us/windows-hardware/drivers/display/wddm-driver-and-feature-caps
- MCDM: https://learn.microsoft.com/en-us/windows-hardware/drivers/display/mcdm
- Attestation signing: https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation
- Phoronix A690 Linux 6.5: https://www.phoronix.com/news/Linux-6.5-MSM-Adreno-A690
- LWN A690 SC8280XP: https://lwn.net/Articles/932696/
- linux-surface aarch64-firmware #3: https://github.com/linux-surface/aarch64-firmware/issues/3
- MateBook E Go Linux:
  - https://github.com/whitelewi1-ctrl/matebook-e-go-linux
  - https://github.com/right-0903/linux-gaokun
- WOA-Project/Qualcomm-Reference-Drivers: https://github.com/WOA-Project/Qualcomm-Reference-Drivers
