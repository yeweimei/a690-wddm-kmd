// A690 display processing unit (DPU 8.0, sc8280xp) sub-block bring-up.
//
// Register layouts and programming formulas follow the mainline Linux DPU
// drivers (dpu_hw_intf.c, dpu_hw_lm.c, dpu_hw_dsc_1_2.c, dpu_hw_ctl.c,
// dpu_hw_pingpong.c) for mdss0. Target mode: 1600x2560 @120Hz dual-DSI +
// DSC 1.1 panel (Himax HX83121A) in split mode:
//   LM0 800x2560 -> PP0 -> INTF1 -> DSI0 (master timing, 4 lanes)
//   LM1 800x2560 -> PP1 -> INTF2 -> DSI1 (slave)
//   DSC0 in DCE0 (enc +0x100, ctl +0xf00), DSC1 (enc +0x200, ctl +0xf80)
//
// A690DpuProgram(0, Log) is a read-only verification: it computes the plan
// from the mode parameters and compares every register with the live state
// (QCDX owns the display today). A690DpuProgram(A690_DPU_PROG_WRITE, Log)
// writes only the registers that differ; FLUSH additionally triggers the CTL
// flush/start sequence (intended for when our driver owns the display).
#pragma once

#include <ntddk.h>

#include "a690_smmu.h" /* A690_LOG_FN */

#define A690_DPU_PROG_WRITE  0x1u
#define A690_DPU_PROG_FLUSH  0x2u
#define A690_DPU_PROG_FORCE  0x4u  /* write all planned regs even when equal */

/*
 * Verify (Flags = 0) or program the DPU sub-blocks for the fixed bring-up
 * mode. Returns STATUS_SUCCESS when every compared register matches the
 * plan (verify mode) or the readback matches after programming.
 */
NTSTATUS A690DpuProgram(ULONG Flags, A690_LOG_FN Log);

/* Read-only dump of the 8 SSPP blocks (live QCDX state) for reverse engineering. */
NTSTATUS A690DpuDumpSspp(A690_LOG_FN Log);

/* Trigger CTL flush + start (video pipeline kick). SsppFlush = CTL_FLUSH
 * bits for the source pipes in use (VIG0|VIG1 = 0x3). */
NTSTATUS A690DpuFlushStart(ULONG SsppFlush, A690_LOG_FN Log);

/* Solid-fill test: VIG0->LM0 (left) and VIG1->LM1 (right) constant colors. */
NTSTATUS A690DpuSolidFill(ULONG Color0, ULONG Color1, A690_LOG_FN Log);

/* Linear-memory scan test: allocate a 1600x2560 buffer (red/blue halves),
 * point DMA3 at it, compare LM MISR against the solid-fill image. */
NTSTATUS A690DpuMemScanTest(A690_LOG_FN Log);
