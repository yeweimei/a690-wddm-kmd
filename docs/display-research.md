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

## 8. B 阶段只读实测（2026-12-17 22:3x）：活动显示状态寄存器快照

探测方式：`Parameters\ProbeDpu=2` → `A690ProbeDpuDump()`，在 ROOT\A690KMD 测试设备上跑（mdss0）。

### 8.0 三条教训（先看）
- **mdss0 是 QCDX 驱动的活动显示子系统**（`0x0AE00000`）。sc8280xp DTS 里还有第二个 mdss1（`0x22000000`，dispcc1 `0x22100000`）；本机上它处于**电源门控**状态，**读它的寄存器会让 SoC 挂死并硬重启**（22:32 实测）。未给它上电前绝不要碰 mdss1（探测代码里的 mdss1 项已删除）。
- DPU 寄存器在**屏幕关闭（DPMS blank / 息屏）时读回全 0（复位值）**；只有屏亮时才能 snap 到 QCDX 的活配置。测前先动一下鼠标唤醒屏幕。
- DSI 6G（v2.5.1，`0x20050001`）的寄存器地址 = `dsi.xml` 偏移 **+4**（`DSI_6G_REG_SHIFT=4`；offset 0 是 `6G_HW_VERSION`）。

### 8.1 时钟/电源（dispcc0 @0xAF00000 + GCC）
| 寄存器（偏移） | 值 | 解读 |
|---|---|---|
| dispcc0 GDSCR (0x3000) | 0xf822f800 | bit31 PWR_ON=1 → MDSS_GDSC 上电 |
| dispcc0 CORE_BCR (0x2000) | 0 | reset 已解 |
| dispcc0 MDP_CBCR (0x200c) | 0x221 | bit0=1、CLK_OFF=0 → MDP clock 开 |
| dispcc0 MDP_LUT_CBCR (0x202c) | 0x220 | LUT clock 未开 |
| dispcc0 VSYNC_CBCR (0x203c) / AHB_CBCR (0x20bc) | 1 / 1 | 开 |
| dispcc0 PLL0_MODE (0x0) | 0x80001805 | bit31 LOCK_DET=1（PLL0 锁定）；L=78 (0x4e)，alpha=0x2000 |
| dispcc0 PLL1_MODE (0x1000) | 0x4 | 未锁定 |
| dispcc0 MDP_RCG_CFG (0x20f8) | 0x105 | src_sel=1 |
| GCC DISP_AHB (gcc 0x27004) | 0x9 | |
| GCC DISP_HF_AXI (0x27010) / SF_AXI (0x27018) | 0x221 / 0x221 | 开 |
| GCC DISP_XO (0x27028) | 0x1 | |

### 8.2 DPU 活动配置（CTL0 路径）
- top: `INTR_EN=0x0c000000`（INTF1 underrun/vsync 中断，bit26/27）；`DISP_INTF_SEL=0`（DPU 8.0 起该寄存器为 NOP）
- ctl0: `CTL_TOP=0xf0000000`（group_id 0xf，video mode），`CTL_DSC_ACTIVE=0x3`（DSC0+DSC1），
  `CTL_INTF_ACTIVE=0x6`（INTF1+INTF2），`CTL_INTF_MASTER=0x2`（INTF1 = master）
- lm0: `OP_MODE=0x2`, `OUT_SIZE=0x0a000320`（800×2560）
- lm1: `OP_MODE=0x80000002`（bit31 SPLIT_LEFT_RIGHT=1 → right mixer）, `OUT_SIZE=0x0a000320`
- pp0..5: tear/fbc/dsc_mode 全 0（DPU 8.0 的 DSC/INTF 绑定走 per-CTL 的 active 位）
- intf1: `TIMING_EN=1`, `CONFIG=0x80800000`, `CONFIG2=0x1111`（wide bus + data hctl + DCE data compress），
  `PANEL_FORMAT=0x2100`
- intf2: 时序寄存器与 intf1 相同，但 `TIMING_EN=0`（slave 接口不使能 timing engine）

intf1 时序解码（半屏值，分屏 split 后）：
- `INTF_HSYNC_CTL 0x01970028` → hsync_period=407, hsync_pulse_width=40
- `INTF_DISPLAY_HCTL 0x015a0050` → hsync_start_x=80（hbp=40）, hsync_end_x=346（hfp=60）
- `INTF_VSYNC_PERIOD_F0 0x0021fba0` = 407×5472 → v_total=5472
- `INTF_VSYNC_PULSE_WIDTH_F0 0x65c` = 407×4 → vsync pulse 4
- `INTF_DISPLAY_V_START 0x22fa` = 407×22 → vspw(4)+vbp(18)
- `INTF_DISPLAY_V_END 0x1008f9` = 407×2582−1 → vtotal−vfp=2582 → vfp=2890
- active_v_start/end = 0（无 border）；active_hctl=0
- 压缩后每接口 active 宽 267（= ceil(800×8bpp / 24)，DSC bpp=8）

→ **还原的面板整屏模式：1600×2560，htotal 1880（hfp 120, hspw 80, hbp 80），vtotal 5472（vspw 4, vbp 18, vfp 2890）**；
  两块 LM 各 800×2560（左右分屏）。vfp 2890 异常大 —— 疑似 QCDX 为凑 120Hz 选的虚拟总行数，待面板手册核对。

### 8.3 DSI 控制器（DSI0 与 DSI1 完全对称；基址 0x0AE94000 / 0x0AE96000，偏移已 +4）
- `6G_HW_VERSION=0x20050001` → DSI 6G v2.5.1（对应 Linux `sa8775p_dsi_cfg`）
- `CTRL=0x1f7`：ENABLE|VID_MODE_EN|CMD_MODE_EN|LANE0..3|CLK_EN（4 lane）
- `VID_CFG0=0x02009130`：DST_FORMAT=RGB888(3)、TRAFFIC_MODE=NON_BURST_SYNCH_EVENT(1)、
  BLLP_POWER_STOP、EOF_BLLP_POWER_STOP、DATABUS_WIDEN
- `VID_CFG1=0`（RGB_SWAP=0）
- `ACTIVE_H 0x015b0050`：start 80, end 347（→267）；`ACTIVE_V 0x0a160016`：start 22, end 2582（→2560）
- `TOTAL 0x155f0196`：H_TOTAL=406→407，V_TOTAL=5471→5472
- `ACTIVE_HSYNC 0x00280000`：start 0, end 40；`ACTIVE_VSYNC_VPOS 0x00040000`：start 0, end 4
- `LANE_CTRL 0x01000000`（HS_REQ_SEL_PHY），`LANE_SWAP=0`，`CLK_CTRL=0x3f`（全开），
  `CLK_STATUS` dsi0=0x008067c1 / dsi1=0x008077c1
- `VIDEO_COMPRESSION_MODE_CTRL=0x03200b21`：EN=1、DATATYPE=0x0b（compressed pixel stream）、
  WC=0x320=800、EOL_BYTE_NUM=2、PKT_PER_LINE 字段=0
- PHY：`REV=0x24`, `CLK_CFG0=0x31`, `CTRL_0=0x7f`, `LANE_CFG0=0x21`
- PLL：`feedback_divider=0x4e`(78), `system_muxes=0xc0`, `cmode=0x10`, `pll_cntrl=0x1c`, `outdiv=0`

### 8.4 待补测（下一轮 ProbeDpu=2）
- DSC 编码器活配置（0x80000+0x100 / +0x200，已加入 dump 表）与 `INTF_MUX`（0x25c）
- 测前先唤醒屏幕（否则读回全 0）

### 8.5 DSC 活配置（DPU 8.0 用的是 DSC 1.2 硬件块：`dpu_hw_dsc_1_2.c`）
DCE 基址 0x80000；编码器子块 +0x100 (DSC_0) / +0x200 (DSC_1)，控制子块 +0xF00 / +0xF80。两个 DSC 寄存器完全一致：

| 寄存器 | 值 | 解码 |
|---|---|---|
| ENC_DF_CTRL (0x100) | 0x257c0202 | initial_lines=2，bit9 video=1，obuf_max_addr=2399 |
| DSC_MAIN_CONF (0x130) | 0x10120258 | **dsc_version_minor=1 → DSC 1.1**；bpp=8.0（0x80/16）；block_pred_enable=1；convert_rgb=1；line_buf_depth=9；bpc=8 |
| DSC_PICTURE_SIZE (0x134) | 0x0a000320 | 800×2560（每 DSC 半屏） |
| DSC_SLICE_SIZE (0x138) | 0x00140320 | slice 800×320（竖直 8 个 slice） |
| DSC_MISC_SIZE (0x13c) | 0x320 | slice_chunk_size=800 |
| DSC_HRD_DELAYS (0x140) | 0x02910200 | initial_xmit_delay=512，initial_dec_delay=657 |
| DSC_RC_SCALE (0x144) | 0x20 | initial_scale_value=32 |
| DSC_RC_SCALE_INC_DEC (0x148) | 0x000b0247 | scale_increment_interval=583，scale_decrement_interval=11 |
| DSC_RC_OFFSETS_1 (0x14c) | 0x0c | first_line_bpg_offset=12，second_line=0 |
| DSC_RC_OFFSETS_2 (0x150) | 0x0368050e | nfl_bpg_offset=1294，slice_bpg_offset=872 |
| DSC_RC_OFFSETS_3 (0x154) | 0x10e01800 | initial_offset=6144，final_offset=4320 |
| DSC_FLATNESS_QP (0x15c) | 0x983 | min 3 / max 12 / thresh 2 |
| DSC_RC_MODEL_SIZE (0x160) | 0x2000 | 8192 |
| DSC_RC_CONFIG (0x164) | 0x03316b06 | edge=6, lim0=11, lim1=11, tgt_hi=3, tgt_lo=3 |
| rc_buf_thresh ×4 | 0x382a1c0e, 0x69625446, 0x7b797770, 0x00007e7d | 标准 DSC 默认表 |
| rc_min/max_qp, rc_bpg_offsets | 见 log | 标准 DSC 默认表 |
| DSC_CFG (ctl +0xF04) | 0x801 | enable=1, bpc8=1, video 模式（bit17=0） |
| DSC_DATA_IN_SWAP (ctl +0xF08) | 0x2c688 | |
| DSC_CTL (ctl +0xF00) | dsc0=0, dsc1=1 | |
| DSC_CLK_CTRL (ctl +0xF0C) | dsc0=0, dsc1=0xc0000000 | |

**结论：面板 = 1600×2560 拆两半（左/右 800×2560），每半一个 DSC 编码器（DSC 1.1, 8bpp, slice 800×320），
两个 DSI 各发一半，4 lane，widebus（48bit/pclk），NON_BURST_SYNCH_EVENT，intf1=master / intf2=slave，
LM0/LM1 → PP0/PP1 → INTF1/INTF2（INTF_MUX: intf1=0x000f0000→PP0, intf2=0x000f0001→PP1）。**

## 9. B 阶段实现（1）：mdss0 电源/时钟模块 `a690_disp.c`

新增 `kmd/skeleton/a690_disp.c/.h`，`A690DispPowerUp(BOOLEAN Apply, A690_LOG_FN Log)`，按 Linux 顺序复刻；
`Apply=FALSE` 是只读 dry-run（只 log 不改），`Apply=TRUE` 才写。KMD 里 `ProbeDpu=3` 走 dry-run，`ProbeDpu>=4` 走 apply。

### 9.1 序列（全部来自 dispcc-sc8280xp.c / gcc-sc8280xp.c / gdsc.c / clk-rcg2.c）
1. GCC DISP_AHB_CBCR (gcc page 0x04) + GCC DISP_XO_CBCR (0x28) 先开（访问 dispcc 的前置）
2. MDSS GDSC（dispcc0 0x3000）：`(v & ~0x00ff0006) | 0x0022f000`（en_rest=2, en_few=2, clk_dis_wait=0xf；HW_CTRL=0, SW_OVERRIDE=0）
   → 清 SW_COLLAPSE(bit0) → 轮询 PWR_ON(bit31) → 置 RETAIN_FF(bit11)
3. MDSS AHB RCG (0x2364) cfg=`0x1` → TCXO div1 = 19.2 MHz（PLL1 在 QCDX 下是关的，AHB 只能走 TCXO）；AHB CBCR (0x20bc)
4. dispcc0 PLL0（LUCID/TRION，offset 0）：1500 MHz = 19.2×78.125
   L=0x4e, ALPHA=0x2000, CAL_L=0x44(TRION_PLL_CAL_VAL), CONFIG_CTL=0x20485699,
   CONFIG_CTL_U=0x2261, CONFIG_CTL_U1=0x2a9a699c, USER_CTL=0, USER_CTL_U=0x805,
   TEST_CTL_U1=0x01800000；MODE|=UPDATE_BYPASS(bit23) → 清 OUTCTRL → OPMODE=STANDBY(0) → MODE|=RESET_N(bit2)
   → OPMODE=RUN(1) → 等 LOCK_DET(bit31) → USER_CTL|=PLL_OUT_MASK(7) → MODE|=OUTCTRL(bit0)
5. MDP RCG (0x20f4) cfg=`0x105` → PLL0/3 = 500 MHz；MDP CBCR (0x200c)；LUT CBCR (0x202c)；
   VSYNC RCG (0x2124) cfg=`0x1` (TCXO)，VSYNC CBCR (0x203c)
6. GCC DISP_HF_AXI (0x10)、DISP_SF_AXI (0x18) branch on
7. CORE reset（0x2000）：**只在进入时 GDSC 是关的情况下** assert+deassert 脉冲；否则不动
8. 收尾读 DPU rev（0xAE01000+0）= 0x80000000

### 9.2 实测（2026-12-17 23:0x，测试机，QCDX 仍在运显示）
- `ProbeDpu=3` dry-run：几乎全部命中，只有 **LUT 时钟判为未开**：`lut_cbcr=0x220`（bit0=0）。
- `ProbeDpu=4` apply：唯一实际写入 = 打开 MDP LUT branch（0x220→0x221），随后 `disp powerup done 1`；
  再跑 dry-run 全部命中（lut 0x221）。显示设备状态正常。
- 学到的编码：**RCG2 隐藏分频字段 = 2*div − 1**（div 1 是 `1` 不是 0）；CBCR 判 on 要同时看 bit0 和 bit31(CLK_OFF)；
  QCDX 自己不开 LUT 时钟（0x220），我们的 bring-up 会开。

### 9.3 下一步
- DPU 子块初始化代码（CTL_TOP/active 位、INTF 时序、LM、DSC 1.2、PP 绑定、SSPP、flush）
- DSI 控制器 + PHY（stage C），面板时序/初始化命令（HX83121A）
- 最后才是接管 ACPI GPU 设备（替掉 QCDX，需保留回滚）

## 10. B 阶段实现（2）：DPU 子块初始化/计划校验 `a690_dpu.c`

新增 `kmd/skeleton/a690_dpu.c/.h`：`A690DpuProgram(Flags, Log)`，按 Linux `dpu_hw_intf.c / dpu_hw_lm.c /
dpu_hw_dsc_1_2.c / dpu_hw_ctl.c / dpu_hw_pingpong.c` 的公式，从模式参数算出 CTL/LM/INTF/DSC/PP 的寄存器计划值，
和 QCDX 活配置逐寄存器比对。
`Flags`: `0`=只读校验；`WRITE`(1)=写不一致项；`FLUSH`(2)=末尾执行 CTL flush/start（未测）；`FORCE`(4)=即使相等也写。
KMD 里：`ProbeDpu=5` verify，`6` FORCE write（不 flush），`>=7` 电源 apply + FORCE|WRITE|FLUSH。

### 10.1 模式参数（每接口/每 DSC 的压缩流时序）
`width=267（ceil(800×8bpp/24bpp)） height=2560 htotal=407(hspw 40/hbp 40/hfp 60) vtotal=5472(vspw 4/vbp 18/vfp 2890)`
`PictureWidth=800 PictureHeight=2560 DceBytesPerLine=800 WideBus=1 Compression=1`

### 10.2 实测结果（2026-12-17 23:5x，测试机，QCDX 仍运显示）
- `ProbeDpu=5`（首轮）：112 命中 / 3 不一致，全是**动态**寄存器：
  `top.intr_en`（live 0x04000000，之前快照 0x0c000000 → intf1 underrun/vsync IRQ 运行时开关），
  `dsc0c/dsc1c.clk_ctrl`（live 0，之前快照 0xc0000000）。改成仅记录（info）后：
  **113/113 全部命中，differ=0**。
- `ProbeDpu=6`（FORCE 写全量计划值，值相同、不 flush）：**113 次写入全部 readback ok，bad=0**；
  再跑 `ProbeDpu=5` 仍 113/113 命中。显示设备状态 OK，boot 时间未变（无崩溃）。
- 学到的/确认的：
  - `INTF_DISPLAY_DATA_HCTL=0x00d50050` → data_width=134=ceil(800/6)：widebus+DSC 压缩下 `dce_bytes_per_line=800` 的 /6 公式正确。
  - `INTF_CONFIG=0x00800000`（QCDX 固定 bit23，含义未知）；`CONFIG2=0x1111`（widebus bit0 + data_hctl bit4 + DCE compress bit12 + 观测 bit8）。
  - `INTF_MUX = 0x000f0000 | pp_index`（intf1→PP0，intf2→PP1）；`PANEL_FORMAT=0x2100`（RGB888 8bpc）。
  - LM0/LM1 `OP_MODE=0x2 / 0x80000002`（bit31=SPLIT_LEFT_RIGHT），`OUT_SIZE=0x0a000320`。
  - `DSC_CMN_MAIN_CNF (0x80000+0)=0x80` → `(slice_count & 3)<<7` = 1 → **每个 DSC 编码器 slice_count=1**。
  - DSC ctl：`DSC_CTL=0`(→PP0) / `1`(→PP1)；`DSC_CFG=0x801`；`DATA_IN_SWAP=0x2c688`（vendor 专有，mainline 不写）。
  - CTL0: `TOP=0xf0000000` `DSC_ACTIVE=3` `INTF_ACTIVE=6` `INTF_MASTER=2`。
  - QCDX 的 `PP_DSC_MODE`(0xa0)=0，而 mainline `dpu_hw_pp_dsc_enable` 写 1（DPU 8.0 差异，D 阶段再查）。
  - QCDX 的 `CTL_LAYER_ACTIVE`/`CTL_PIPE_ACTIVE`=0（mainline 会写，暂时只做零值校验）。

### 10.3 未决/待核对
- `DSC_SLICE_SIZE=0x00140320` 解为 slice_width=800、slice_height=0x14=20（语义待查；`CMN_MAIN_CNF=0x80` 说明是单 slice）。
- `INTF_CONFIG bit23`、`CONFIG2 bit8` 含义未知（记为观测常量）。
- `INTF_FRAME_LINE_COUNT_EN` live=0 vs mainline 写 3（未纳入比对）。
- PP DSC_MODE 差异（见上）。
- CTL flush/start 序列（`A690DpuFlush`）已实现未实测（`ProbeDpu>=7` 会在接管设备后用）。
- SSPP（source pipe）初始化尚未写：等 E 阶段的扫描格式定下来。

### 10.4 下一步
- SSPP（VIG/DMA）初始配置 + `A690DpuFlush` 实测（仅在接管设备或确认安全后）
- DSI 控制器 + 5nm PHY（stage C）；面板 Himax HX83121A 初始化命令/时序来源

## 11. B 阶段实现（3）：SSPP 活状态 + 主扫描管道的计划校验

### 11.1 SSPP 活状态 dump（`ProbeDpu=8`，`A690DpuDumpSspp`）
QCDX 当前活跃的 source pipe（`sspp0..3`=VIG0..3，`sspp4..7`=DMA0..3）：

| pipe | 状态 |
|---|---|
| `sspp0` (VIG0, 0x4000) | 左半屏：`src_size=out_size=0xa000320` (800×2560)，`src_xy=out_xy=0`，`src0=C6200000`，`ystride0=0x1900`(6400)，`src_format=0x0237FF`，`unpack=0x03020001`，`op_mode=0x80000000` |
| `sspp1` (VIG1, 0x6000) | 右半屏：同上但 `src_xy=out_xy=0x320`(800)，同一 `src0=C6200000` |
| `sspp2..6` | 未用（`src_size=0`，其余为复位值：`op_mode=0x80000000`、`fetch=0x87`、`ubwc_static=0x40000101`、`danger=0xfffff`、`safe=0xfff0`、`qos=1`） |
| `sspp7` (0x2a000, DMA3 类) | 也活跃：`src_size=out_size=0xa000320`，`src0=0x2080000`、`src1=0x2080000`、`src2/3=0x206C000`，`ystride0=0x19001900`，`ystride1=0x00800080`，`src_format=0x800237FF`(UBWC, fetch_mode=2)，`unpack=0x03010002`(ABGR8888)，`op_mode=0x80000001`(BWC_EN)，`multirect=0x3`（RECT0+RECT1 parallel）。**用途未知**（全屏 800×2560 UBWC，多矩形；暂不复制） |

活跃 pipe 各静态寄存器在**未用 pipe 上也是同样值**（说明是 QCDX 对全部 pipe 的全局初始化，或复位值）：
`ubwc_static=0x40000101`、`fetch_config=0x87`、`danger_lut=0xfffff`、`safe_lut=0xfff0`、`qos_ctrl=1`、`deci=0`。

### 11.2 像素格式解码（对照 Linux `mdp_format.c` / `dpu_hw_sspp.c`）
- `src_format=0x0237ff`：interleaved、4 分量 8bpc（bpc 字段=3）、32bpp（bpp-1=3）、`unpack_count=4`、
  bit8 SRCC3_EN(alpha)、bit17 UNPACK_TIGHT、fetch_mode=0 (linear)。
- `unpack=0x03020001` → element `{B,G,R,A}={1,0,2,3}` → **ARGB8888**（Linux `INTERLEAVED_RGBA_FMT(ARGB8888)`）。
- `sspp7` 的 `0x03010002` → ABGR8888（UBWC）。
- 桌面扫描面 = 1600×2560 线性 ARGB8888（stride 6400），VIG0/VIG1 各取左右 800 像素半屏。

### 11.3 计划校验结果（`A690DpuProgram` 现含 SSPP）
新增 `A690DpuPlanSspp()`：对 VIG0/VIG1 校验 14 个静态字段（size/xy/stride/format/unpack/op_mode/fetch/lut/qos/ubwc_static/multirect），
`src0_addr` 动态仅记录。实测 `ProbeDpu=5`：**141/141 命中**（DPU 113 + SSPP 28），differ=0；
`ProbeDpu=6` FORCE 写：**141 次写入 readback 全 OK**，bad=0；再校验仍 141/141；显示设备 OK，boot 时间未变。
ROOT 测试设备已清理。

## 12. C 阶段实现（1）：DSI 控制器寄存器计划校验 `a690_dsi.c`

新增 `kmd/skeleton/a690_dsi.c/.h`：`A690DsiProgram(Flags, Log)`，按 Linux `dsi_host.c`
（`dsi_ctrl_enable()`/`dsi_timing_setup()`/`dsi_update_dsc_timing()`）公式对 DSI0(0xAE94000)/DSI1(0xAE96000)
（6G v2.5.1，寄存器 = xml 偏移 + 4）算计划并比对。`ProbeDpu=10` 只读校验，`11` FORCE 写。

### 12.1 模式参数（每接口）
`hdisplay 267, hfp 60, hsw 40, hbp 40 → htotal 407；vdisplay 2560, vfp 2890, vsw 4, vbp 18 → vtotal 5472；
bytes_per_line 800（slice_chunk_size × slice_count=1）`
Linux 公式：`ha_start = htotal - hsync_start(=hdisplay+hfp) = 80`，`ha_end=347`，`va_start=22`，`va_end=2582`，
`hs_end=40`，`vs_end=4`，`total = (vtotal-1)<<16 | (htotal-1)`。

### 12.2 计划值（DSI0/DSI1 相同；实测 42/42 命中）
| 寄存器（偏移） | 值 | 说明 |
|---|---|---|
| CTRL (0x004) | 0x1f7 | ENABLE|VID_MODE_EN|CMD_MODE_EN|LANE0-3|CLK_EN |
| VID_CFG0 (0x010) | 0x02009130 | RGB888(3)<<4，traffic=1（NON_BURST_SYNCH_EVENT），BLLP/EOF power stop，DATABUS_WIDEN(bit25) |
| VID_CFG1 (0x020) | 0 | 无 RGB swap |
| ACTIVE_H (0x024) | 0x015b0050 | start 80 end 347 |
| ACTIVE_V (0x028) | 0x0a160016 | start 22 end 2582 |
| TOTAL (0x02c) | 0x155f0196 | H_TOTAL=406 V_TOTAL=5471 |
| ACTIVE_HSYNC (0x030) | 0x00280000 | start 0 end 40（hspw） |
| VSYNC_HPOS (0x034) | 0 | |
| VSYNC_VPOS (0x038) | 0x00040000 | start 0 end 4（vspw） |
| LANE_CTRL (0x0ac) | 0 | 非连续时钟（CLOCK_NON_CONTINUOUS）→ 不置位 |
| LANE_SWAP (0x0b0) | 0 | |
| CLK_CTRL (0x11c) | 0x3f | 6 个时钟使能（QCDX 不置 FORCE_ON_DYN_AHBM_HCLK bit9） |
| CLKOUT_TIMING (0x0c4) | 0 | QCDX=0（mainline 会写 phy timing） |
| EOT_PACKET_CTRL (0x0cc) | 1 | TX_EOT_APPEND |
| ERR_INT_MASK0 (0x10c) | 0x6ffffbff | QCDX 值（mainline 写 0x13ff3fe0） |
| CMD_CFG0/1 (0x040/0x044) | 0x00100008 / 0x00013c2c | 命令模式配置（QCDX 保留） |
| CMD_MODE_MDP_CTRL2 (0x1b8) | 0x00110006 | 同上 |
| RESET (0x118) / PHY_RESET (0x12c) | 0 / 0 | |
| VIDEO_COMPRESSION_MODE_CTRL (0x2a0) | 0x03200b21 | WC=800，DATATYPE=0x0b，EOL_BYTE_NUM=2（800%3），PKT_PER_LINE 字段=0（1>>1），EN=1 |

### 12.3 动态/实例差异（仅记录，不进计划）
- `INTR_CTRL`、`CLK_STATUS`、`LANE_STATUS`、`CLKOUT_TIMING`（当前 0）
- `TRIG_CTRL`：dsi0=0x04（DMA_TRIGGER=SW），dsi1=0x00010004（多 bit16，含义待查）
- `CMD_DMA_CTRL`：dsi0=0x14000000，dsi1=0x94000000（dsi1 多 bit31 BROADCAST_EN）
- `version=0x03000104`（MAJOR=3），`6g_hw_version=0x20050001`（v2.5.1）

### 12.4 实测
`ProbeDpu=10`：**42/42 命中**（21 项 × 2），differ=0；`ProbeDpu=11` FORCE 写：**42 次写入 readback 全 OK**，bad=0；
再校验 42/42；显示设备 OK，boot 时间未变。

### 12.5 下一步
- DSI PHY（5nm，dsi_phy_7nm.c 的 8775p cfgs）+ PLL 寄存器计划；DSI 时钟（dispcc DSI0/DSI1 byte/pixel clocks）
- 面板 Himax HX83121A 初始化命令/时序来源（cmd mode 发送）

## 13. C 阶段实现（2）：DSI PHY（5nm）dump + 计划校验 `A690DsiPhyProgram`

PHY 寄存器映射（dtsi）：PHY 0xAE94400/0xAE96400（DSI 基址 +0x400，size 0x200）、
lane 阵列 +0x600（5 lane，stride 0x80，各含 cfg0/cfg1/cfg2/test_datapath/pin_swap/lprx_ctrl/tx_dctrl）、
PLL +0x900（0x280）。Linux 参考：`dsi_phy_7nm.c`（5nm 8775p 用 `DSI_PHY_7NM_QUIRK_V4_2`）+ `dsi_phy.c`（timing calc v4）。

### 13.1 关键发现：QCDX 现在是 60Hz 模式
- PLL0 `DECIMAL_DIV_START_1=0x14`(20) + `FRAC=0x038402` → vco = 801.75 MHz。
- `CLK_CFG0=0x31`（bit_clk_div=1、pix_clk_div=3）、`CLK_CFG1=0x31`（DSICLK_SEL=1 → by-2 bit clk）。
  → bit_clk = 801.75 MHz；pclk = vco/2/3 = **133.625 MHz** → 407 × 5472 × **60.0 Hz**。
  （之前 §8 假设 120Hz；其实 QCDX 当前跑 60Hz，vfp 2890 是凑 60Hz 的大 vblank。120Hz 还要另算 PLL/timing。）
- `CLK_CFG1=0x37` for PHY1：`BITCLK_SEL=1` = bonded slave（用外部 PLL，PHY1 自己的 PLL 未启动，寄存器值也不同）。
- PHY0 `pll_cntrl=1`，PHY1 `pll_cntrl=0`。
- `CLK_CFG0=0x31` 同时：div_by(bit)=1；`pix_clk_div`=3（one-based）。
- vco 计算（`dsi_pll_calc_dec_frac`）：`dec = vco*2^18/(2*19.2M) >> 18`，`frac = 余数` → 20/0x38402 ✓。

### 13.2 计划值（`A690DsiPhyProgram`，probe 13 校验/ 14 FORCE 写）
CMN（PHY0/PHY1 相同，除 per-instance 行）：
`clk_cfg0=0x31`、`clk_cfg1=0x31(PHY0)/0x37(PHY1)`、`rbuf_ctrl=1`、`vreg_ctrl_0=0x52`、`ctrl_0=0x7f`、
`ctrl_1=0`、`ctrl_2=0x40`、`ctrl_3=0x04`、`lane_cfg0=0x21`、`lane_cfg1=0x84`、`pll_cntrl=1/0`、
`dphy_sot=0xb8`、`lane_ctrl0=0x1f`、`timing_0..13 = 0,0x1c,7,7,0x17,0x21,7,7,8,2,4,0,0x18,0x0c`、
`hstx_str_0=0x88`、`rescode_top=0x03`、`rescode_bot=0x3c`、`lptx_str=0x55`、`vreg_ctrl_1=0x5c`、
`ctrl_4=0x04`、`ctrl_5=0x01`、`spare10=0`。
Lane：`cfg0/1=0`、`cfg2=0x0a`（lane4=0x8a）、`lprx_ctrl=3`（lane0）、
`tx_dctrl={0x40,0x40,0x40,0x44(PHY0)/0x40(PHY1),0x41}`、其余 0。
PHY0 PLL（45 项）：`feedback_divider=0x4e`、`system_muxes=0xc0`、`cmode=0x10`、`outdiv=0`、
`decimal_div_start_1=0x14`、`frac low/mid/high=0x02/0x84/0x03`、`pfilt=0x2f`、`ifilt=0x3f`、
`lockdet=0x40`、`fastlock_control=0x3f`、`core_input_override=0x12`、`pll_digital_timers_two=8`、
`mash_control=3`、`pll_lock_override=0x80`、`bias_control_1/2=0x40/0x20` 等（详见 `g_A690PhyPllPlan`）。

### 13.3 与 mainline v4.2 quirk 的差异（待 D 阶段复核）
- `vreg_ctrl_0=0x52`（mainline 在 bit_rate<=1.5G 时写 0x53；live bit_clk 801.75MHz 按理应走 0x53）。
- `rescode_top/bot=0x03/0x3c`（mainline v4.2 写 0x00/0x39 for >1.5G / 0x3c/0x38 for <=1.5G）。
- `tx_dctrl` lane3=0x44（mainline 表 `0x46`）。
- `dphy_sot=0xb8`、`psm_ctrl/rsm_ctrl/vco_tune_map/pll_gain/fastlock_control/band_sel_cal_settings` 等
  mainline 不写（可能是 QCDX 的默认/标定值）。
- timing calc v4 用 mainline 公式 + bit_rate=801.75M 算出：clk_trail=8(live 7)、hs_exit=35(live 23)、
  hs_rqst=5(live 8)、clk_pre=26(live 24)、clk_post=23(live 12) → **QCDX 的 D-PHY timing 公式与 mainline v4 不同**。
  目前计划直接采用 live 常量；换 120Hz 前必须解决这个公式（或找出 QCDX 的取值法）。

### 13.4 实测（0.0.0.22）
- `ProbeDpu=13`：**195/195 命中**（differ=0）；
- `ProbeDpu=14` FORCE 写：195 次写入 readback 全 OK（bad=0），再校验仍 195/195；
- 显示设备 OK，boot 时间未变；ROOT 测试设备已清理。

### 13.5 下一步
- dispcc 的 DSI 时钟（byte/pixel 源、CBCR 等）计划
- 面板 Himax HX83121A 初始化命令（cmd mode）来源
- 真机接管前的安全网（启动尝试计数 + watchdog 自动回滚演练）

## 14. C 阶段实现（3）：dispcc0 的 DSI 时钟计划（`A690DispDsiClocks`）

`ProbeDpu=15` 只读校验 / `16` apply。寄存器（dispcc0，来自 dispcc-sc8280xp.c）实测值：

| 时钟 | CBCR | RCG cfg | div |
|---|---|---|---|
| pclk0 / pclk1 | 0x2004 / 0x2008 = 1 | 0x20c4/0x20c8、0x20dc/0x20e0 = `0x100`（src_sel=1 → DSI0 PHY DSICLK，div 0） | — |
| byte0 / byte1 | 0x2044 / 0x204c = 1 | 0x213c/0x2140、0x2158/0x215c = `0x200`（src_sel=2 → DSI0 PHY BYTECLK，div 0） | — |
| byte0_intf / byte1_intf | 0x2048 / 0x2050 = 1 | — | 0x2154 / 0x2170 = 1（→ byte/2） |
| esc0 / esc1 | 0x2054 / 0x2058 = 1 | 0x2174/0x2178、0x218c/0x2190 = `0x000`（TCXO） | — |

- **两个 DSI 的 pclk/byte 源都是 PHY0 的 PLL 输出**（bonded slave 共用 master PLL）✓
- RCG2 的 hidden div 字段：field 0 = 不分频（`calc_rate`: `if (pre_div) rate /= pre_div+1`）。
- 实测 `ProbeDpu=15`：全部命中（`dsi clk done 1`）。显示设备 OK，ROOT 设备已清理。

### 下一步
- 真机接管前的安全网（启动尝试计数 + watchdog 自动回滚 + 演练）
- 面板 HX83121A 初始化命令（cmd mode）来源
- 把 `A690DispPowerUp` / `A690DispDsiClocks` / `A690DpuProgram` / `A690DsiProgram` / `A690DsiPhyProgram` 串成真实接管时的初始化序列（目前全是 verify/同值写校验）

## 15. 接管安全网：trial 启动计数 + watchdog v3

之前 watchdog v2 只在 `PendingRevert=1` 时工作（60s 检查 PnP 状态 → 5 分钟无条件回滚），缺"BSOD 循环"防护。
新增：

### 15.1 KMD 侧（`A690StartDevice`）
- 仅当 `HKLM\SOFTWARE\A690Test\PendingRevert == 1`（operator 设置的 trial 标志）时生效：
  - StartDevice 一进来（**碰硬件之前**）：`BootAttempts++`、`BootOk=0`；
  - `BootAttempts > 2` → `a->TrialSkip = TRUE`（日志 `trial limit reached, skip risky init`，后续 risk 初始化要检查它）；
  - StartDevice 正常结束时 `BootOk=1`（日志 `trial BootOk <attempt> <skip>`）。
- 复位/清理：`PendingRevert=0` 即完全不参与（ROOT 测试设备日常验证不受影响）。

### 15.2 测试机 watchdog v3（`a690_watchdog.ps1`，AtStartup SYSTEM）
在 v2 基础上加：60s 后读 `BootAttempts/BootOk` —— `attempts > 2` 直接 `Revert()`（不等 5 分钟）；
其余逻辑不变（`a690kmd` 绑定但 PnP problem≠0 → fast revert；service 不是 a690kmd → 清 flag 退出；
5 分钟仍 PendingRevert=1 且 service=a690kmd → 无条件 revert）。

### 15.3 实测（ROOT 测试设备模拟，2026-12-18 00:5x）
- `PendingRevert=1` + 装 ROOT 设备 → 日志 `trial attempt 1` + `trial BootOk 1 0`，注册表 `BootAttempts=1 BootOk=1` ✓
- 预置 `BootAttempts=2` 再装 → 尝试 3、4：日志 `trial limit reached, skip risky init 3/4` + `trial BootOk ... 1`（skip=1）✓
- 复位 `PendingRevert/BootAttempts/BootOk=0`，ROOT 设备已清理。
- 说明：ROOT 设备一次 install 会触发两次 StartDevice，所以计数会跳 2 —— 真实 ACPI 设备每次启动应只 +1（待真机验证）。

### 15.4 接管步骤（草案）
1. 设 `PendingRevert=1`、`Parameters\BringUp=1`；2. `devcon update a690kmd.inf ACPI\VEN_QCOM&DEV_0636`；
3. 重启 → 我们的 KMD 接管并跑 `A690DisplayBringUp` → SSH 看 `a690kmd.log`；
4. 成功（driver 起来、不黑）→ 清 `PendingRevert`；失败/黑屏 → 60s~5min watchdog 自动 revert 回 QCDX。

## 16. 串接：`A690DisplayBringUp`（probe 20 试跑）

`a690_disp.c` 里把已验证的各步串成一个函数（Force=1 时全量写同值）：
1. `A690DispPowerUp(TRUE)` — mdss0 GDSC/PLL0/MDP/AHB/VSYNC 时钟（§9）
2. `A690DispDsiClocks(TRUE)` — DSI byte/pclk/esc 时钟（§14）
3. `A690DpuProgram(WRITE|FORCE)` — CTL/LM/INTF/DSC/PP + SSPP（§10/§11）
4. `A690DsiProgram(WRITE|FORCE)` — DSI0/DSI1 控制器（§12）
5. `A690DsiPhyProgram(WRITE|FORCE)` — DSI PHY0/PHY1 CMN/lane/PLL（§13）

`ProbeDpu=20` 在 ROOT 测试设备上试跑（QCDX 仍在驱动显示，值均与 live 相同）：
`disp powerup done 1` → `dsi clk done 1` → `dpu plan result 8d/8d`（141 写入）→ `dsi plan result 2a/2a`（42）
→ `phy plan result c3/c3`（195）→ `bringup done 1`；显示设备 OK、boot 时间未变、ROOT 设备已清理。

**注意**：这次是"照 QCDX 活配置回放"（验证 sequence 与写入路径），还没做真实接管：
- 真实的接管 = `devcon update a690kmd.inf ACPI\VEN_QCOM&DEV_0636` + 重启，KMD StartDevice 里调 `A690DisplayBringUp`（计划由 `Parameters\BringUp=1` 控制）；
- 接管后没有 QCDX 分配好的扫描缓冲/面板初始化命令，屏幕会黑（用户已接受），要靠 SSH 看日志；
- 回滚路径：`PendingRevert=1` + watchdog v3（§15）。

## 17. 第一次真实接管成功（2026-12-18 00:57–01:00）

状态：**ACPI GPU 设备（ACPI\VEN_QCOM&DEV_0636）当前由 a690kmd 0.0.0.28 驱动**，屏幕黑（预期），SSH/Tailscale 正常。

操作序列：
1. `PendingRevert=1`、`BootAttempts=0`、`BootOk=0`、`Parameters\BringUp=1`
2. `devcon update a690kmd.inf ACPI\VEN_QCOM&DEV_0636` → 立即切换（热切换，无需重启）：StartDevice → trial attempt 1 → BringUp 跑完
   （dpu 141 写入、dsi 42、phy 195，全部 readback ok，`bringup done 1`）；系统存活（SSH 正常）。
3. `shutdown /r /t 5 /f` → 重启。boot time 0:59:08，内核 boot 起自动跑 StartDevice → trial attempt 2 →
   `bringup done 1`；`BootOk=1`。
4. 在 watchdog 5 分钟窗口内清 `PendingRevert=0`，保持当前接管状态（不自动回滚）。

重启后（冷启动）差异 —— 我们的 BringUp 写入成功，冷状态与 QCDX live 不同的项：
- `dpu.lm0.op_mode` 0 → 0x2，`dpu.lm1.op_mode` 0x80000000 → 0x80000002
- `dpu.intf1/intf2.config` 0x80800000 → 0x00800000（冷状态多了 bit31 = prog fetch enable）
- `dpu.intf1/intf2` 时序：`hsync_ctl=0x01AB0028`(period **427**) → `0x01970028`(407)；
  `vsync_period=0x23A720`、`vsync_pulse=0x6AC`、`disp_v_start=0x24B2`、`disp_v_end=0x10D2B1`、
  `disp_hctl=0x016E0064`、`disp_data_hctl=0x00E90064` —— 都是 htotal=427（多 20 行/列，疑 UEFI GOP 残留模式）的时序。
- dsi 时钟 CBCR 冷启动时已经=1（branch log 的 `v 0` 输出不是 mismatch，是 logging 约定）。
- DPU 计划里 141-20=121 项冷状态已匹配（DSC 等已被固件/复位默认值对齐）。

未完成（下一步）：
- `A690DpuFlush`（CTL_FLUSH/CTL_START）还没执行过——现在是测试它的时机（设备由我们控制）。
- SSPP 扫描地址（动态，未写）→ 没有 framebuffer，屏幕必黑；WDDM 显示 DDI（VidPN/Commit/Flip）还没做。
- 面板 HX83121A 初始化命令（cmd mode）未知，面板可能仍在低功耗态。
- 需要时回滚：`devcon update <qcdx8280-2026.inf> ACPI\VEN_QCOM&DEV_0636`（watchdog Revert() 同）、或设 PendingRevert=1 后重启交给 watchdog。

## 18. CTL flush/start 实测（2026-12-18 01:1x，设备已由 a690kmd 控制）

0.0.0.29 加 `A690DpuFlushStart(SsppFlush, Log)`（导出 `a690_dpu.c` 里原来的 static `A690DpuFlush`）
+ `Parameters\DpuFlush=1` 时在 BringUp 之后调用（SsppFlush=0x3，VIG0+VIG1）。

实测（PendingRevert=1 下 devcon update 触发设备 restart → StartDevice → trial attempt 1 → BringUp → flush）：
- `bringup start` → dpu 141 写入 / dsi 42 / phy 195 → `bringup done 1`
- `dpu flush req 0x3` → `dpu flush start 0xC04200C3 0x20000000`（pending = SsppFlush|LM0/LM1 bit6/7|bit17|bit22|bit30|bit31；CTL_FLUSH 读回 0x20000000）
- 系统存活（SSH 正常、DWM 仍 CreateDevice）；`PendingRevert` 已清 0 保持状态。

**到此所有已验证的显示初始化步骤（power→DSI clocks→DPU→DSI→PHY→flush/start）都已在真机上由自研 KMD 跑过一遍，无崩溃。**
下一步（要看到画面还缺的）：
- SSPP 扫描地址/stride（动态，未写）→ 需要 WDDM 显示 DDI（VidPN/CommitVidPn/SetVidPnSourceAddress）提供 framebuffer；
- 面板 HX83121A 初始化命令（cmd mode）：现在面板可能仍停在低功耗/黑屏态；
- 背光；以及真实的 DPU 层/混合配置（CTL_LAYER 等）——目前只复刻了 QCDX live 的 CTL/LM/INTF/DSC/PP/SSPP 静态字段。

## 19. 画面调试（2026-12-18 02:0x–02:4x）：花屏 → CTL_LAYER → QCDX 真实层图（DMA3 multirect）

用户观察：先「花屏」(左半竖条纹 / 右半纯青)，后「屏幕中央一条细线」。说明 DSI/DSC/INTF 时序链已通（花屏=DPU 在扫无效内存），
但 CTL 层映射/混合没配好。

### 19.1 SolidFill 尝试序列（未目视验证；用户睡着）
- 0.0.0.30：VIG0/VIG1 solid fill + `CTL_LAYER=0x01000001/0x01000008`（字段值 1）→ 用户：中央一条细线。
- 0.0.0.31：按 Linux `dpu_hw_ctl_setup_blendstage` 公式：plane 的 stage=`DPU_STAGE_0`（=1），写入字段值=mix=`stage+1`=2；
  `CTL_LAYER=0x01000002 / 0x01000010`；加 LM blend stage1 `op=0x100, const_alpha=0xFF0000`；`src_xy=0`。
- 0.0.0.32：sc8280xp LM 带 `DPU_MIXER_SOURCESPLIT`（PIPES_PER_STAGE=2）→ Linux 把两 pipe 放同一 stage_cfg，
  两个 LM 都写 `CTL_LAYER=0x01000012`（2<<0 | 2<<3 | bit24）。

### 19.2 回 QCDX 抓真实层图（关键）
把 CTL_LAYER/layer_ext×4/fetch_pipe_active/LM blend/SSPP REC1 加入 dump 表（0.0.0.33/34），
切回 QCDX（devcon update qcdx inf）→ ROOT 设备 `ProbeDpu=2`(ctl)/`8`(sspp) dump：
- `ctl0.layer0 = ctl0.layer1 = 0x01000000`（仅 BORDER_OUT，无 layer 字段！）；
  `layer_ext2_0 = layer_ext2_1 = 0x00200020`；`fetch_pipe_active = 0x08`（DMA3 的 fetch 位）；
  `pipe_active=0`、`layer_active=0`。
  → 0x00200020 解码：DMA3 的 `ctl_blend_config[SSPP_DMA3]={{2,4},{2,20}}` → mix 2 在 shift4(RECT0) + shift20(RECT1) → stage 1 的 RECT0/RECT1。
- `lm0/lm1.blend0_op = 0x400`（BG_INV_ALPHA），`blend0_const_alpha = 0x00ff0000`。
- `sspp7`（DMA3, 0x2a000）：rect0 `src_size/out_size=800x2560, src_xy/out_xy=0`；
  REC1 `src_size 800x2560, src_xy 0x320, out_size 800x2560, out_xy 0x320`；`multirect=0x3`；
  `src_format 0x800237FF`（UBWC ABGR8888）/ `unpack 0x03010002` / `op_mode 0x80000001`（BWC_EN）；
  `ystride0=0x19001900`, `ystride1=0x00800080`, `ubwc_static_rec1=0x40000000`。
- ⇒ **QCDX 的桌面图层是 DMA3 (sspp7) multirect**（RECT0=左半, RECT1=右半），不是 VIG0/VIG1（VIG0/1 的配置可能另有用途/遗留）。

### 19.3 0.0.0.35/36：按 QCDX 真实层图做 solid fill
- DMA3 rect0/rect1：`src_format |= bit22`(SOLID_FILL)、清 bits31:30(fetch_mode)、`op_mode &= ~1`(BWC_EN)、
  SRC0/SRC2(rect0)与 SRC1/SRC3(rect1) 地址=0；`SRC_CONSTANT_COLOR(0x3c)=Color0`，`REC1(0x180)=Color1`。
- CTL 还原 QCDX：`layer0/1=0x01000000`、`layer_ext2_0/1=0x00200020`、`fetch_pipe_active=0x08`；
  LM blend `op=0x400`、`const_alpha=0xFF0000`。
- flush：`pending = 0xC24200C0`（含 SSPP_DMA3 bit25）。
- 0.0.0.36 颜色带 alpha：`0xFFFF0000`（左红）/ `0xFF0000FF`（右蓝）——Linux `_dpu_plane_color_fill`:
  `(color & 0xFFFFFF) | (alpha << 24)`，fmt=ABGR8888。
- 状态：ACPI GPU = a690kmd 0.0.0.36，BringUp=1/DpuFlush=1/SolidFill=1，PendingRevert=0。**屏幕结果待目视确认**。

## 20. 🎉 显示链路打通（2026-12-18 02:21）

**用户目视确认：横屏上半红 / 下半蓝**（= 竖屏左半红 / 右半蓝；红=LM0/rect0，蓝=LM1/rect1）。

- 0.0.0.37：DMA3 (sspp7) 完整 solid fill 配置（RECT0/RECT1 800×2560、RECT1 xy 0x320、multirect=3、
  ABGR8888+SOLID_FILL `0x004237ff`、const color 0xFFFF0000 / 0xFF0000FF）+ QCDX 层图
  （CTL_LAYER 0x01000000、CTL_LAYER_EXT2 0x00200020、fetch_pipe_active 0x08、LM blend 0x400/0xFF0000）
  → 目视确认为正确画面。
- **意义**：DPU 层混合/CTL/SM/INTF + DSC 1.1 + DSI 控制器 + PHY + 面板 全链路第一次由自研 KMD 打通并出正确画面。
- 关键经验：solid fill 只改 format/color 不够，DMA3 冷态几何是复位值 → 必写出一个"小亮斑"；
  必须把几何/多矩形等整套重写。
- 现状：ACPI GPU = a690kmd 0.0.0.37（BringUp=1/DpuFlush=1/SolidFill=1，PendingRevert=0），红/蓝 solid 画面。

### 下一步：从 solid fill 到真实桌面
1. **从显存读像素**（SSPP 真实扫描）：需要 display SMMU（apps_smmu SID 0x402）或物理地址映射 — 尚未碰过；
   系统内存分配 + 填图案 → DMA3 线性格式扫描 → 看是否读到图像。
2. WDDM 显示 DDI（VidPN/CommitVidPn/SetVidPnSourceAddress/GetScanLine）+ primary allocation，让 DWM 用我们的显示路径。
3. 面板 HX83121A 初始化命令（cmd mode）——目前纯靠面板上电默认态出图（已能看到 solid 画面，说明至少 current 态可显示）。
4. 背光/亮度（现在屏幕是亮的，可能 BIOS 已开背光）。
