# A690 WDDM KMD 项目推进规划（2026-12-16 第一版）

## 1. 目标与边界

**总目标**：在 HUAWEI MateBook E Go 2023（SC8280XP / Adreno 690 / Windows 11 ARM64）上，用自研 WDDM 内核驱动替代高通闭源 `qcdxkm8280.sys`，实现：
1. 自研 KMD 接管 A690：WDDM 设备/内存/提交/中断/同步；
2. A690 GPU 启动：GPUCC 电源、GMU HFI、SQE/ZAP 固件、SMMU、CP ring、GMEM 4MB；
3. 显示输出（DPU + 双 DSI + DSC 1.1，MateBook E Go Himax HX83121A 面板，120Hz）；
4. 配套 Mesa Turnip WDDM 后端（`tu_knl_wddm.cc`），跑通 Vulkan offscreen + 最终桌面加速。

**非目标（当前阶段）**：不修改 vendor KMD / BIOS / UEFI；不在未备份和恢复路径前替换主力机驱动；不承诺生产签名。

## 2. 工作流（Workstreams）

| 编号 | 工作流 | 负责 | 产出 |
|---|---|---|---|
| W1 | 参考实现与 A690 差异研究 | research | `docs/reference-kmd-comparison.md`：A650/A740/A690 架构、代码模块、移植映射、许可证 |
| W2 | WDK/CI 构建与测试签名基础设施 | developer | `docs/build-env.md`、`kmd/` 最小骨架、CI workflow、签名/加载说明 |
| W3 | 测试机设备资产与恢复方案 | ops | `docs/device-inventory.md`、`tools/device/` 备份/恢复脚本、`device-dump/` 清单 |
| W4 | KMD 内核驱动本体 | main + developer | WDDM DDI 骨架 → GPU bring-up → 提交 → 显示 |
| W5 | UMD（Mesa Turnip WDDM KNL） | main + developer | `umd/` 补丁、`vk_smoke` WDDM 用例 |
| W6 | 验证/回归/稳定化 | qa | 测试计划、BSOD/TDR/睡眠唤醒/3DMark 回归报告 |

## 3. 阶段计划

### Phase 0：资料与基础设施（当前，目标 2–4 周）
- [x] 建立项目目录、规划、文档（完成）
- [ ] W1 参考实现对照（A650 elish / A740 Sharky / A740 S23 / MS samples / Linux A690）
- [x] W2 WDK ARM64 最小骨架：CI `kmd-build` 成功，测试签名后在 MateBook 上 `ROOT\A690KMD` 加载/卸载验证通过（WDM 版）
- [x] W3 测试机轻量清点：`docs/device-inventory.md` + `tools/device/ROLLBACK.md`
- [~] W4/W5 技术预研：参考对照已完成入口/模块级梳理；下一步进入 Phase 1 骨架移植（WDDM DDI）
- [x] **Gate 0**：文档、PoC 编译、测试签名加载/卸载均验证通过（项目仓库 https://github.com/yeweimei/a690-wddm-kmd）

### Phase 1：最小 WDDM KMD 骨架（1–2 个月）

- [x] 最小里程碑（2026-12-16）：`ROOT\A690KMD` WDDM 2.0 render-only 适配器启动成功，PnP OK；详见 `docs/phase1-adapter-start.md`

> 起点：当前 `kmd/skeleton/` 的纯 WDM 骨架（已验证可加载）；下一步注册 `DxgkInitialize` 并实现 `DxgkDdiAddDevice/StartDevice` 等最小 DDI，绑定 `ROOT\A690KMD` 测试设备先跑通 Dxgkrnl，再切换 ACPI 设备。
- 绑定 `ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823`（测试机设备 ID）
- `DriverEntry` / `DxgkInitialize` / AddDevice/StartDevice、QueryAdapterInfo、分配/释放 allocation、空提交、fence 上报
- 注册为测试签名驱动，在测试机正常启动，不触碰 GPU 硬件寄存器（或只做只读查询）
- **Gate 1**：Windows 能加载驱动、Dxgkrnl 识别适配器、无 BSOD/TDR；可回滚

### Phase 2：A690 GPU 启动与命令提交（2–4 个月）
- GPUCC/RPMh 电源与时钟、GMU 固件（`a660_gmu.bin`）HFI、SQE（`a660_sqe.fw`）、ZAP（`a690_zap.mdt`）加载
- SMMU 页表、CP ring、IB1 提交、中断/fence、GMEM 4MB 配置
- 先通过内核内测试提交验证；再接 Turnip WDDM KNL 跑 `vk_smoke` offscreen
- **Gate 2**：一条最小 IB 能被 GPU 执行并正确回报 fence；Turnip offscreen 渲染/计算通过

### Phase 3：显示 bring-up（2–4+ 个月，可与 Phase 2 部分并行）
- 移植 Linux msm DPU/DSI/DSC 到 KMD；面板时序/背光/双 DSI DSC 1.1（1600×2560@120Hz）
- WDDM Present/翻转/多平面；验证桌面 DWM 使用自研驱动；保留 BasicDisplay fallback
- **Gate 3**：Windows 桌面由自研 KMD 显示且稳定运行（至少基础桌面 + 应用窗口）

### Phase 4：UMD 栈与稳定化（数月）
- `tu_knl_wddm.cc` 接入、Vulkan/D3D11 (zink/d3d10umd) 验证、性能调优
- 睡眠/唤醒/热插拔/TDR/长时间压力测试；HLK/DSE/HVCI 与正式签名评估
- **Gate 4**：Vulkan 冒烟 + 3DMark/游戏/睡眠恢复稳定；可发布测试版

## 4. 关键风险与应对

| 风险 | 应对 |
|---|---|
| 替换唯一显示驱动导致黑屏/无法启动 | 测试机可重装系统；仍先做最小回滚手段与轻量设备清单；首次安装只做可启动最小骨架 |
| 第三方 KMD 与 vendor KMD 无法共存 | 同一 ACPI 设备仅一个 function driver；先在测试机断开 vendor 驱动加载，保留安装包/INF 一键回退 |
| 错误寄存器操作触发 BSOD/WHEA | 先读参考代码与 Linux msm 寄存器序列；分模块开关；每步可回滚；避免在主力机做高风险实验 |
| 显示移植工作量超大 | 先 Phase 2 完成渲染-only 验证；显示按 Linux 参考分块（DPU/DSI/DSC/panel）移植，必要时使用 BasicDisplay 过渡 |
| 许可证 | 参考代码中 AGPL/GPL 仅作研究对照；自研代码默认独立实现，若复用需按兼容许可证开源/声明 |
| 工作量与时间 | Gate 0/1/2 逐段验收；每阶段产出可测试增量，不一次性追求完整驱动 |

## 5. 当前打开的并行任务
- research：`docs/reference-kmd-comparison.md`
- developer：`docs/build-env.md` + `kmd/` 最小骨架/CI
- ops：`docs/device-inventory.md` + 备份/恢复脚本

## 6. 测试机状态
- SSH：`matebook`（zhangjiyu123@outlook.com@100.82.240.32，key `~/.ssh/nuc12_windows_key`）
- GPU：ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0
- Windows 11 ARM64 10.0.29728；Secure Boot=False；testsigning=Yes
- 当前安装 Turnip：`C:\Program Files\Turnip\vulkan\vulkan_freedreno.dll`（我们的构建），原版备份 `.bak`
