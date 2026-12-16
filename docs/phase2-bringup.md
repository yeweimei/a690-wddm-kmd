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
