# 显示（DPU/DSI）移植研究 · 2026-12-17

> 目标：让自研 a690kmd 在 MateBook E Go 2023（SC8280XP / Adreno 690 / Himax HX83121A 面板）上把画面点亮。
> 本文是**事实清单 + 移植任务分解**，先研究后写代码。Linux 源码在本地 `/home/jiyu/linux-src`（sparse clone，26 MB）。

## 1. 硬件事实（从 dts + Linux 驱动确认）

### 1.1 SC8280XP 显示子系统基址（arch/arm64/boot/dts/qcom/sc8280xp.dtsi）
| 模块 | 地址 | 备注 |
|---|---|---|
| `mdss0` display-subsystem | 0x0AE00000 | `compatible = "qcom,sc8280xp-mdss"` |
| `mdss0_mdp` display-controller (DPU) | 0x0AE01000 | `compatible = "qcom,sc8280xp-dpu"` |
| `mdss0_dsi0` DSI 控制器 | 0x0AE94000 | `compatible = "qcom,sc8280xp-dsi-ctrl", "qcom,sa8775p-dsi-ctrl", "qcom,mdss-dsi-ctrl"` |
| `mdss0_dsi0_phy` | 0x0AE94400（reg 三段：phy/lane/pll） | `compatible = "qcom,sc8280xp-dsi-phy-5nm", "qcom,sa8775p-dsi-phy-5nm"` |
| `mdss0_dsi1` DSI 控制器 | 0x0AE96000 | 同 dsi0 |
| `mdss0_dsi1_phy` | 0x0AE96400 | 同 dsi0_phy |
| `mdss1_dp0_phy / dp1_phy` | 0x08909a00 / 0x0890ca00 | eDP/DP（MateBook 不用） |

DTS 里接口连接：`mdp.intf1_out → dsi0_in`、`mdp.intf2_out → dsi1_in`（双 DSI 输出）。
MateBook E Go 2023 的主屏就是 **双 DSI + DSC 1.1，1600×2560@120Hz**。

### 1.2 Linux DPU 驱动结构（drivers/gpu/drm/msm/disp/dpu1/）
- 入口/主体：`dpu_kms.c`（dpu_kms_init / dpu_mdss_init）、`dpu_core_perf.c`、`dpu_crtc.c`、`dpu_encoder.c`（及 `dpu_encoder_phys*.c`）。
- 硬件目录：`catalog/dpu_8_0_sc8280xp.h`（SC8280XP 的 DPU 能力描述）。
- 子块驱动（移植时按块做）：
  - `dpu_hw_top.c`（MDP 顶层）
  - `dpu_hw_vbif.c`（VBIF/QOS 总线配置）
  - `dpu_hw_ctl.c`（PATH/flush/active CTL）
  - `dpu_hw_lm.c`（layer mixer）
  - `dpu_hw_sspp.c`（source-surface pipe，VIG/DMA）
  - `dpu_hw_pingpong.c`（PP buffer 配置）
  - `dpu_hw_dspp.c`（display post-processing）
  - `dpu_hw_cdm.c`（chroma down sample）
  - `dpu_hw_dsc.c` + `dpu_hw_dsc_1_2.c`（DSC 1.1/1.2）
  - `dpu_hw_wb.c` / `dpu_hw_cwb.c`（writeback）
  - `dpu_hw_merge3d.c`、`dpu_hw_intf.c`（接口时序）
- 每个 SoC 的差别都封装在 catalog 里：reg offset、feature mask、block 列表（ctl/sspp/intf 等）。

### 1.3 DSI 控制器 + PHY（drivers/gpu/drm/msm/dsi/）
- `dsi.c`、`dsi_host.c`、`dsi_cfg.c`、`dsi_manager.c`：host 侧 packet 组装/命令队列/时序。
- `phy/dsi_phy.c`（of_match 路由）+ 各代 PHY 文件：
  - `phy/dsi_phy_7nm.c`（含 **5nm 配置**：`dsi_phy_5nm_8350_cfgs`、`dsi_phy_5nm_8450_cfgs`、`dsi_phy_5nm_8775p_cfgs`、`dsi_phy_5nm_sar2130p_cfgs`）
  - `phy/dsi_phy_10nm.c`、`dsi_phy_14nm.c`、`dsi_phy_20nm.c`、`dsi_phy_28nm.c`、`dsi_phy_28nm_8960.c`
- SC8280XP 用的是 `qcom,sa8775p-dsi-phy-5nm` → `dsi_phy_5nm_8775p_cfgs`（在 dsi_phy_7nm.c 里）。

### 1.4 面板（Himax HX83121A）
- 主线内核**没有** Himax HX83121A 面板驱动（已 grep 全树）。也没有 MateBook E Go 2023 专用 dts。
- 需要时序来源：① 机器 ACPI DSDT 里 panel 描述（如果含）；② 其他 WOA 项目；③ 逆向/厂商资料。
- 所有 SC8280XP 笔记本 dts（X13s / arcata / crd）都是 eDP，**没有可参考的 DSI 面板 dts**。

## 2. 移植任务分解（按可验证的小步）
| 阶段 | 内容 | 验证 |
|---|---|---|
| A | MDSS/DPU 顶层上电：MDP top、VBIF、时钟/电源（结合已有 GPUCC 工作）、中断映射 | 读 DPU 版本寄存器能读出非零值（不 BSOD） |
| B | DPU 硬件块初始化（CTL/LM/SSPP/PP/DSPP/INTF），按 catalog/dpu_8_0_sc8280xp.h | 能从 DPU 读出块版本/状态 |
| C | DSI 控制器 + 5nm PHY 上电：lane 分配、时钟、host packet 机制 | 能发 DCS 命令到面板 |
| D | 面板时序 + DSC 1.1 配置 + 背光 | 面板亮、出图 |
| E | KMD 的显示 DDI 实做：VidPN/CommitVidPn/SetVidPnSourceAddress（真正 flip）、GetScanLine、allocation/primary surface | DWM 能显示桌面 |

## 3. 参考代码阅读顺序（下一步）
1. `disp/dpu1/dpu_kms.c`（init 顺序、clk/power/irq）
2. `disp/dpu1/dpu_hw_top.c`、`dpu_hw_vbif.c`（MDP 顶层 + 总线）
3. `disp/dpu1/dpu_hw_ctl.c`、`dpu_hw_lm.c`、`dpu_hw_sspp.c`、`dpu_hw_pingpong.c`、`dpu_hw_intf.c`
4. `dsi/dsi_host.c`、`dsi/dsi_cfg.c`、`dsi/dsi_manager.c`、`dsi/phy/dsi_phy.c` + `dsi_phy_7nm.c`（5nm）
5. `dpu_hw_dsc.c` + `dpu_hw_dsc_1_2.c`（DSC 配置）
6. 面板时序来源另找（HX83121A）。

## 4. 备注/边界
- 参考代码（Linux msm、elish）用于**行为对照**，不直接复制 GPL/AGPL 代码；自研 KMD 的 C 代码按 WDK 风格独立实现。
- SC8280XP 的 DSI PHY 在 dts 写 5nm，对应驱动在 dsi_phy_7nm.c（配置在 7nm 文件里的 5nm 变体）。
- MateBook E Go 2023 面板时序（Himax HX83121A）仍需找数据来源，这是阶段 C/D 的前置。

## 5. dpu_kms_hw_init 的顺序（对照我们要在 KMD 里复刻的步骤）
来自 `disp/dpu1/dpu_kms.c::dpu_kms_hw_init`：
1. `pm_runtime_resume_and_get`（上电）
2. `readl_relaxed(mmio + 0x0)` 读 **DPU hardware revision**（MDP version）
3. `of_device_get_match_data` → catalog（`catalog/dpu_8_0_sc8280xp.h`）
4. `_dpu_kms_mmu_init`（SMMU）+ `qcom_ubwc_config_get_data`
5. `dpu_rm_init`（资源管理）
6. `dpu_hw_mdptop_init`（MDP 顶层）
7. `dpu_hw_vbif_init`（VBIF/QOS）
8. `dpu_core_perf_init`
9. `dpu_hw_intr_init`
10. `_dpu_kms_drm_obj_init`（CRTC/plane/encoder/connector）
11. `dpu_vbif_init_memtypes`

## 6. 电源/时钟/中断/IOMMU（dts 确认）
- MDSS 电源域：`dispcc0 MDSS_GDSC`（display clock controller 的 GDSC）
- MDP 电源域：`rpmhpd SC8280XP_MMCX`
- 复位：`dispcc0 DISP_CC_MDSS_CORE_BCR`
- 时钟：GCC_DISP_AHB_CLK、dispcc0 MDSS_AHB_CLK、MDSS_MDP_CLK、MDSS_VSYNC_CLK(19.2MHz)、bus HF/SF AXI
- 中断：mdss0 GIC_SPI 83；DPU 用 mdss0 的 interrupt-controller（`#interrupt-cells=1`）
- IOMMU：**显示走 `apps_smmu` sid `0x402`**（注意：不是 GPU SMMU 0x03DA0000）
- Interconnect：`mmss_noc MDP0/MDP1 → EBI1`
- MDP 寄存器窗：`0x0AE01000 len 0x8f000`（mdp）、`0x0AEB0000 len 0x3000`（vbif）

## 7. A 阶段实测（2026-12-17）：只读 DPU 探测
- KMD 加了 `A690ProbeDpu()`（`Parameters\ProbeDpu=1`，one-shot 先清零标志）：映射 `0x0AE01000`（MDP，PAGE_SIZE）
  与 `0x0AE00000`（MDSS），用 `READ_REGISTER_ULONG` 读 dword（避免之前的向量化非对齐读 bug）。
- 在 ROOT 测试设备（`ROOT\A690KMD`，不动原厂 QCDX）上跑成功：
  - `dpu probe mdp_rev 0000000080000000 0000000000000000` → DPU hw rev = 0x80000000（DPU 8.0，对应 dpu_8_0_sc8280xp）
  - `dpu probe mdss dwords 0000000080000000 0000000000000000`
  - `dpu probe done 1`
  - ProbeDpu 标志被消耗（0）
- 说明：**DPU 寄存器窗口可读、版本对得上**。ROOT 测试设备用完已删除（display 只剩原厂 Adreno + Virtual Display）。
- 下一步（B 阶段）：MDSS 时钟/电源（dispcc0 MDSS_GDSC、rpmhpd MMCX、DISP_CC_MDSS_CORE_BCR 等）、
  DPU 子块初始化（CTL/LM/SSPP/PP/INTF/DSC）——这是要真正写寄存器的阶段，先做只读校验再逐步开写。
