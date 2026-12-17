// A690 display subsystem (mdss0) power + clock bring-up for SC8280XP.
//
// Mirrors the Linux clock/GDSC code paths (dispcc-sc8280xp.c, gcc-sc8280xp.c,
// gdsc.c, clk-rcg2.c, clk-alpha-pll.c) for the mdss0 path that QCDX uses.
// A690DispPowerUp(Apply=FALSE) is a read-only dry run: it logs what would be
// changed and never writes while the vendor driver owns the display.
#pragma once

#include <ntddk.h>

#include "a690_smmu.h" /* A690_LOG_FN */

#define A690_DISPCC0_PA       0x0AF00000ULL
#define A690_DISPCC0_SIZE     0x20000u
#define A690_GCC_DISPP_PA     0x00127000ULL /* GCC 0x100000 + 0x27000 */

NTSTATUS A690DispPowerUp(BOOLEAN Apply, A690_LOG_FN Log);

/* Verify/program the dispcc0 DSI byte/pclk/esc clock plan (live 60Hz config). */
NTSTATUS A690DispDsiClocks(BOOLEAN Apply, A690_LOG_FN Log);

/* Full mdss0 display bring-up sequence (mdss0 power/clock, DSI clocks, DPU
 * sub-blocks, DSI controllers, DSI PHYs). Force = write identical values too. */
NTSTATUS A690DisplayBringUp(BOOLEAN Force, A690_LOG_FN Log);
