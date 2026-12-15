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
