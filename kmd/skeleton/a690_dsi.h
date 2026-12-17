// A690 DSI controller (DSI 6G v2.5.1, two instances: DSI0 0xAE94000, DSI1 0xAE96000).
//
// Register layout comes from the mainline Linux DSI driver
// (drivers/gpu/drm/msm/dsi/dsi_host.c and registers/display/dsi.xml).
// On DSI6G v2.x every register except 6G_HW_VERSION is at xml offset + 4
// (DSI_6G_REG_SHIFT).
//
// Target mode: 1600x2560 split into two 800-wide half panels; each DSI carries
// one DSC-compressed half at 4 lanes, wide bus, NON_BURST_SYNCH_EVENT:
//   compressed stream timing: hdisplay 267, htotal 407 (hfp 60, hspw 40, hbp 40),
//   vdisplay 2560, vtotal 5472 (vfp 2890, vspw 4, vbp 18).
//
// A690DsiProgram(0, Log) is read-only verify against the live QCDX config;
// A690DsiProgram(A690_DSI_PROG_WRITE | A690_DSI_PROG_FORCE, Log) writes the
// plan. Dynamic runtime registers are logged only.
#pragma once

#include <ntddk.h>

#include "a690_smmu.h" /* A690_LOG_FN */

#define A690_DSI0_PA       0x0AE94000ULL
#define A690_DSI1_PA       0x0AE96000ULL
#define A690_DSI_SIZE      PAGE_SIZE

#define A690_DSI_PROG_WRITE  0x1u
#define A690_DSI_PROG_FORCE  0x4u

NTSTATUS A690DsiProgram(ULONG Flags, A690_LOG_FN Log);

/* Read-only dump of DSI PHY (CMN + 5 lanes + PLL) for both instances. */
NTSTATUS A690DsiDumpPhy(A690_LOG_FN Log);

/* Verify (Flags=0) or program the DSI PHY plan for the current 60Hz mode. */
NTSTATUS A690DsiPhyProgram(ULONG Flags, A690_LOG_FN Log);
