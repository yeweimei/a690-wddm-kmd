# Phase 1：WDDM 骨架适配器启动（Gate 1 最小里程碑）

日期：2026-12-16

## 结果

`ROOT\A690KMD`（`ROOT\DISPLAY\0000`）作为 WDDM 2.0 render-only 适配器在 Windows 11 ARM64（build 29728）上启动成功：

- PnP：`Status = OK`，`Problem = CM_PROB_NONE`（此前为 Code 43 / `CM_PROB_FAILED_POST_START`）
- `Win32_VideoController` 枚举出 `A690 KMD skeleton (root-enumerated test device)`，与原厂 `Qualcomm(R) Adreno(TM) 8cx Gen 3` 并存且原厂 GPU 保持 OK
- dxgkrnl 调用序列（`C:\Windows\Temp\a690kmd.log`）：
  `StartDevice` → `QAI DRIVERCAPS(1)` → `QAI PHYSICALADAPTERCAPS(15)` → `QAI 47` → `QAI GPUMMUCAPS(13)` → `QAI PAGETABLELEVELDESC(14)` ×3 → `QAI QUERYSEGMENT4(11)` ×2 → `QAI HISTORYBUFFERPRECISION(10)` → `CreateDevice` ×2 → `QAI 48` → 性能查询 `QAI 24/25`

## 根因（Code 43 / `STATUS_REVISION_MISMATCH`）

失败发生在 `QAI 47` 之后，DxgKrnl-Admin 事件 549：`Status = 0xC0000059`（`STATUS_REVISION_MISMATCH`），`FailureReason = 3`（`StartAdapter_AddAdapterFailed`）。

启用 DxgKrnl ETW 后，事件 494 给出直接原因：

- `Failed to create ADAPTER_RENDER on adapter ... (Status = 0xC0000059)`
- 同批次提示：`Not all the render relevant DDIs are NULL.`（EventData1 = 545）

即 dxgkrnl 对“render 相关 DDI 集合”做一致性检查：要么全部为 NULL（纯显示驱动），要么全部非 NULL（可渲染驱动）；只注册一部分会被拒绝，返回 `STATUS_REVISION_MISMATCH`。

我们的 `DRIVER_INITIALIZATION_DATA` 注册了 `CreateDevice / CreateAllocation / CreateContext / Patch / SubmitCommand / SubmitCommandVirtual / PreemptCommand / CancelCommand / BuildPagingBuffer / QueryCurrentFence / CreateProcess / GetNodeMetadata ...` 等绝大多数 render DDI，唯独漏了 `DxgkDdiRender` 和 `DxgkDdiPresent`。补齐这两个（可以返回 `STATUS_NOT_SUPPORTED` 的占位实现）后适配器立即启动成功。

## 复现与排查方法备忘

1. 事件日志：`Microsoft-Windows-DxgKrnl-Admin` 事件 549（字段 `GraphicsVendorId / Status / FailureReason`，Status 为十六进制对应的 NTSTATUS）。
2. ETW：`logman create trace dxgtrace -p "{802EC45A-1E99-4B83-9920-87C98277BA9D}" 0xffffffffffffffff 0xff -o C:\Temp\dxg.etl -ets`（可加 `{9DE90B19-62C4-511D-A1C5-9E990812D18B}` DxgKrnl-SysMm），复现启动失败后 `logman stop`，`tracerpt dxg.etl -o dxg.xml -of XML -y`。事件 494 携带 `EventDescription` 字符串，比事件 549 详细得多。
3. 固件版本/接口：`init.Version = DXGKDDI_INTERFACE_VERSION_WDDM2_0 (0x5023)`，`DriverCaps.WDDMVersion = DXGKDDI_WDDMv2 (0x2000)`；`QAI 47 (64BITONLYCAPS)` 返回 4 字节 0，`QAI 48 (PAGINGPROCESSGPUVASIZE)` 返回 4 字节 0。

## 代码

- 修复提交：`77dbd2a`（`kmd/skeleton/a690kmd.c` 增加 `A690Render` / `A690Present` 占位并注册）
- 构建：GitHub Actions `kmd-build` run `49671977071`，artifact `a690kmd-arm64-skeleton`
- 部署：`devcon install a690kmd.inf ROOT\A690KMD`（测试签名证书加入 Root/TrustedPublisher）

## 下一步

Gate 1 的“适配器可启动”已达成；继续最小 Device/Allocation/Context 流程测试（`DxgkDdiCreateDevice` 等已在启动流程中被调用），随后进入 GPU bring-up（GPUCC/GMU/SQE/ZAP/SMMU/CP）。
