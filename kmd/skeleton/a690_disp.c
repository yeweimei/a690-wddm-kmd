// A690 display subsystem (mdss0) power + clock bring-up for SC8280XP.
//
// Register layout and sequencing come from Linux:
//   drivers/clk/qcom/dispcc-sc8280xp.c   (PLL0/PLL1, RCGs, branches, GDSC, reset)
//   drivers/clk/qcom/gcc-sc8280xp.c      (GCC_DISP_* branches)
//   drivers/clk/qcom/gdsc.c              (GDSC init/enable)
//   drivers/clk/qcom/clk-rcg2.c          (RCG2 set/update, shared RCG)
//   drivers/clk/qcom/clk-alpha-pll.c     (LUCID/TRION PLL)
//
// State observed from QCDX on the test machine (2026-12-17, display on):
//   dispcc0 GDSCR=0xf822f800 (PWR_ON, RETAIN_FF, SW_COLLAPSE=0)
//   PLL0 L=0x4e alpha=0x2000 mode=0x80001805 (LOCK_DET|OUTCTRL) -> 1500 MHz
//   MDP RCG cfg=0x105/0x107 (PLL0 div 3 -> 500 MHz, or div 4 -> 375 MHz)
//   MDP/AHB/VSYNC branches enabled, GCC DISP_AHB/HF_AXI/SF_AXI enabled
//   PLL1 off (so the AHB root must run from TCXO, not PLL1)

#include <ntddk.h>

#include "a690_disp.h"
#include "a690_dpu.h"
#include "a690_dsi.h"

#define A690_DISP_TAG 'P69A'

/* ---- GCC display branches (offsets in the 0x127000 page) ---- */
#define GCC_DISP_AHB_CBCR        0x0004u
#define GCC_DISP_HF_AXI_CBCR     0x0010u
#define GCC_DISP_SF_AXI_CBCR     0x0018u
#define GCC_DISP_XO_CBCR         0x0028u

/* ---- dispcc0 register offsets ---- */
#define DISPCC_MDSS_CORE_BCR     0x2000u
#define DISPCC_MDSS_GDSCR        0x3000u
#define DISPCC_MDP_CBCR          0x200cu
#define DISPCC_MDP_LUT_CBCR      0x202cu
#define DISPCC_VSYNC_CBCR        0x203cu
#define DISPCC_AHB_CBCR          0x20bcu
#define DISPCC_MDP_RCG           0x20f4u
#define DISPCC_VSYNC_RCG         0x2124u
#define DISPCC_AHB_RCG           0x2364u

/* ---- dispcc0 PLL0 (LUCID/TRION, pll->offset = 0) ---- */
#define PLL_MODE                 0x00u
#define PLL_L_VAL                0x04u
#define PLL_CAL_L_VAL            0x08u
#define PLL_USER_CTL             0x0cu
#define PLL_USER_CTL_U           0x10u
#define PLL_USER_CTL_U1          0x14u
#define PLL_CONFIG_CTL           0x18u
#define PLL_CONFIG_CTL_U         0x1cu
#define PLL_CONFIG_CTL_U1        0x20u
#define PLL_TEST_CTL             0x24u
#define PLL_TEST_CTL_U           0x28u
#define PLL_TEST_CTL_U1          0x2cu
#define PLL_STATUS               0x30u
#define PLL_OPMODE               0x38u
#define PLL_ALPHA_VAL            0x40u

#define PLL_MODE_OUTCTRL         (1u << 0)
#define PLL_MODE_RESET_N         (1u << 2)
#define PLL_MODE_ACTIVE_FLAG     (1u << 30)
#define PLL_MODE_LOCK_DET        (1u << 31)
#define PLL_OPMODE_STANDBY       0x0u
#define PLL_OPMODE_RUN           0x1u
#define PLL_OUT_MASK             0x7u

/* From dispcc-sc8280xp.c: disp_cc_pll0_config (1500 MHz = 19.2 * 78.125) */
#define PLL0_L_VAL               0x4eu
#define PLL0_ALPHA_VAL           0x2000u
#define PLL0_CAL_L_VAL           0x44u  /* TRION_PLL_CAL_VAL */
#define PLL0_CONFIG_CTL          0x20485699u
#define PLL0_CONFIG_CTL_U        0x00002261u
#define PLL0_CONFIG_CTL_U1       0x2a9a699cu
#define PLL0_TEST_CTL            0x00000000u
#define PLL0_TEST_CTL_U          0x00000000u
#define PLL0_TEST_CTL_U1         0x01800000u
#define PLL0_USER_CTL            0x00000000u
#define PLL0_USER_CTL_U          0x00000805u
#define PLL0_USER_CTL_U1         0x00000000u

/* RCG configs (src_sel << 8 | src_div; hidden div = (field + 1) / 2) */
#define DISPCC_MDP_RCG_CFG_500   0x00000105u /* PLL0 (1) / 3 -> 500 MHz */
/* hidden div field = 2*div - 1, so div 1 is 0x1 (not 0x0) */
#define DISPCC_AHB_RCG_CFG_TCXO  0x00000001u /* TCXO (0) / 1 -> 19.2 MHz */
#define DISPCC_VSYNC_RCG_CFG_TCXO 0x00000001u

#define A690_CBCR_ENABLE         1u
#define A690_CBCR_CLK_OFF        0x80000000u
#define A690_RCG_ROOT_EN         (1u << 1)
#define A690_RCG_UPDATE          (1u << 0)
#define A690_RCG_ROOT_OFF        (1u << 31)

#define A690_GDSC_PWR_ON         (1u << 31)
#define A690_GDSC_RETAIN_FF      (1u << 11)
#define A690_GDSC_INIT_MASK      0x00ff0006u /* wait fields + SW_OVERRIDE + HW_CTRL */
#define A690_GDSC_INIT_VALUE     ((2u << 20) | (2u << 16) | (0xfu << 12))

static ULONG A690Dr(volatile UCHAR *b, ULONG o)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(b + o));
}

static VOID A690Dw(volatile UCHAR *b, ULONG o, ULONG v)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v);
}

static BOOLEAN A690BranchOn(volatile UCHAR *b, ULONG off, BOOLEAN apply,
                            const char *tag, A690_LOG_FN Log)
{
    ULONG v = A690Dr(b, off);
    ULONG i;

    if ((v & A690_CBCR_ENABLE) == 0 || (v & A690_CBCR_CLK_OFF)) {
        Log(tag, v, 0);
        if (!apply)
            return FALSE;
        A690Dw(b, off, (v | A690_CBCR_ENABLE) & ~A690_CBCR_CLK_OFF);
        for (i = 0; i < 150; i++) {
            v = A690Dr(b, off);
            if ((v & A690_CBCR_CLK_OFF) == 0 && (v & A690_CBCR_ENABLE)) {
                Log(tag, v, 0);
                return TRUE;
            }
            KeStallExecutionProcessor(10);
        }
        Log(tag, A690Dr(b, off), 0xdead);
        return FALSE;
    }
    Log(tag, v, 0);
    return TRUE;
}

static BOOLEAN A690RcgSet(volatile UCHAR *b, ULONG rcg, ULONG cfg, BOOLEAN apply,
                          const char *tag, A690_LOG_FN Log)
{
    ULONG cur = A690Dr(b, rcg + 4u);
    ULONG cmd;
    ULONG i;

    if (cur == cfg) {
        Log(tag, cur, 0);
        return TRUE;
    }
    Log(tag, cur, cfg); /* current vs wanted */
    if (!apply)
        return FALSE;

    /* Force the RCG on (ROOT_EN), write CFG_RCGR, latch (CMD_UPDATE), release. */
    cmd = A690Dr(b, rcg);
    A690Dw(b, rcg, cmd | A690_RCG_ROOT_EN);
    for (i = 0; i < 200; i++) {
        if ((A690Dr(b, rcg) & A690_RCG_ROOT_OFF) == 0)
            break;
        KeStallExecutionProcessor(1);
    }
    A690Dw(b, rcg + 4u, cfg);
    A690Dw(b, rcg, A690Dr(b, rcg) | A690_RCG_UPDATE);
    for (i = 0; i < 500; i++) {
        if ((A690Dr(b, rcg) & A690_RCG_UPDATE) == 0)
            break;
        KeStallExecutionProcessor(1);
    }
    A690Dw(b, rcg, A690Dr(b, rcg) & ~A690_RCG_ROOT_EN);
    cur = A690Dr(b, rcg + 4u);
    Log(tag, cur, 0);
    return (cur == cfg);
}

static BOOLEAN A690MdssGdscOn(volatile UCHAR *cc, BOOLEAN apply, A690_LOG_FN Log)
{
    ULONG v = A690Dr(cc, DISPCC_MDSS_GDSCR);
    ULONG i;

    if (v & A690_GDSC_PWR_ON) {
        Log("disp gdsc on", v, 0);
        return TRUE;
    }
    Log("disp gdsc off", v, 0);
    if (!apply)
        return FALSE;

    /* gdsc_init: SW control (HW_CTRL=0, SW_OVERRIDE=0) + wait fields 2/2/0xf */
    v = (v & ~A690_GDSC_INIT_MASK) | A690_GDSC_INIT_VALUE;
    A690Dw(cc, DISPCC_MDSS_GDSCR, v);
    /* gdsc_enable: release SW_COLLAPSE (bit0) and poll PWR_ON */
    A690Dw(cc, DISPCC_MDSS_GDSCR, v & ~1u);
    for (i = 0; i < 200; i++) {
        if (A690Dr(cc, DISPCC_MDSS_GDSCR) & A690_GDSC_PWR_ON)
            break;
        KeStallExecutionProcessor(10);
    }
    if ((A690Dr(cc, DISPCC_MDSS_GDSCR) & A690_GDSC_PWR_ON) == 0) {
        Log("disp gdsc timeout", A690Dr(cc, DISPCC_MDSS_GDSCR), 0);
        return FALSE;
    }
    A690Dw(cc, DISPCC_MDSS_GDSCR, A690Dr(cc, DISPCC_MDSS_GDSCR) | A690_GDSC_RETAIN_FF);
    Log("disp gdsc now on", A690Dr(cc, DISPCC_MDSS_GDSCR), 0);
    return TRUE;
}

static BOOLEAN A690Pll0On(volatile UCHAR *cc, BOOLEAN apply, A690_LOG_FN Log)
{
    ULONG mode = A690Dr(cc, PLL_MODE);
    ULONG l = A690Dr(cc, PLL_L_VAL);
    ULONG alpha = A690Dr(cc, PLL_ALPHA_VAL);
    ULONG op = A690Dr(cc, PLL_OPMODE);
    ULONG i;

    if ((mode & PLL_MODE_LOCK_DET) && (mode & PLL_MODE_OUTCTRL) &&
        op == PLL_OPMODE_RUN && l == PLL0_L_VAL && alpha == PLL0_ALPHA_VAL) {
        Log("disp pll0 ok", mode, l);
        return TRUE;
    }
    Log("disp pll0 need cfg", mode, l);
    if (!apply)
        return FALSE;

    /* clk_trion_pll_configure() */
    A690Dw(cc, PLL_L_VAL, PLL0_L_VAL);
    A690Dw(cc, PLL_CAL_L_VAL, PLL0_CAL_L_VAL);
    A690Dw(cc, PLL_ALPHA_VAL, PLL0_ALPHA_VAL);
    A690Dw(cc, PLL_CONFIG_CTL, PLL0_CONFIG_CTL);
    A690Dw(cc, PLL_CONFIG_CTL_U, PLL0_CONFIG_CTL_U);
    A690Dw(cc, PLL_CONFIG_CTL_U1, PLL0_CONFIG_CTL_U1);
    A690Dw(cc, PLL_USER_CTL, PLL0_USER_CTL);
    A690Dw(cc, PLL_USER_CTL_U, PLL0_USER_CTL_U);
    A690Dw(cc, PLL_USER_CTL_U1, PLL0_USER_CTL_U1);
    A690Dw(cc, PLL_TEST_CTL, PLL0_TEST_CTL);
    A690Dw(cc, PLL_TEST_CTL_U, PLL0_TEST_CTL_U);
    A690Dw(cc, PLL_TEST_CTL_U1, PLL0_TEST_CTL_U1);
    A690Dw(cc, PLL_MODE, A690Dr(cc, PLL_MODE) | (1u << 23)); /* PLL_UPDATE_BYPASS */
    A690Dw(cc, PLL_MODE, A690Dr(cc, PLL_MODE) & ~PLL_MODE_OUTCTRL);
    A690Dw(cc, PLL_OPMODE, PLL_OPMODE_STANDBY);
    A690Dw(cc, PLL_MODE, A690Dr(cc, PLL_MODE) | PLL_MODE_RESET_N);

    /* clk_trion_pll_enable(): RUN -> wait LOCK_DET -> outputs */
    A690Dw(cc, PLL_OPMODE, PLL_OPMODE_RUN);
    for (i = 0; i < 1500; i++) {
        if (A690Dr(cc, PLL_MODE) & PLL_MODE_LOCK_DET)
            break;
        KeStallExecutionProcessor(1);
    }
    if ((A690Dr(cc, PLL_MODE) & PLL_MODE_LOCK_DET) == 0) {
        Log("disp pll0 lock timeout", A690Dr(cc, PLL_MODE), 0);
        return FALSE;
    }
    A690Dw(cc, PLL_USER_CTL, A690Dr(cc, PLL_USER_CTL) | PLL_OUT_MASK);
    A690Dw(cc, PLL_MODE, A690Dr(cc, PLL_MODE) | PLL_MODE_OUTCTRL);
    Log("disp pll0 on", A690Dr(cc, PLL_MODE), A690Dr(cc, PLL_L_VAL));
    return TRUE;
}

NTSTATUS A690DispPowerUp(BOOLEAN Apply, A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *gcc = NULL, *cc = NULL;
    BOOLEAN ok = TRUE;
    BOOLEAN wasOff;
    ULONG rev;

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    pa.QuadPart = A690_GCC_DISPP_PA;
    gcc = (volatile UCHAR *)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = A690_DISPCC0_PA;
    cc = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_DISPCC0_SIZE,
                                          PAGE_READWRITE | PAGE_NOCACHE);
    if (!gcc || !cc) {
        Log("disp power map failed", (ULONG_PTR)gcc, (ULONG_PTR)cc);
        ok = FALSE;
        goto out;
    }

    Log("disp powerup start", Apply, 0);

    /* 1. GCC DISP AHB + XO (needed to reach the dispcc registers) */
    ok &= A690BranchOn(gcc, GCC_DISP_AHB_CBCR, Apply, "disp gcc_disp_ahb", Log);
    ok &= A690BranchOn(gcc, GCC_DISP_XO_CBCR, Apply, "disp gcc_disp_xo", Log);

    /* 2. MDSS GDSC */
    wasOff = (A690Dr(cc, DISPCC_MDSS_GDSCR) & A690_GDSC_PWR_ON) == 0;
    ok &= A690MdssGdscOn(cc, Apply, Log);

    /* 3. MDSS AHB root (TCXO, PLL1 is off on this SoC) + branch */
    ok &= A690RcgSet(cc, DISPCC_AHB_RCG, DISPCC_AHB_RCG_CFG_TCXO, Apply,
                     "disp ahb_rcg", Log);
    ok &= A690BranchOn(cc, DISPCC_AHB_CBCR, Apply, "disp ahb_cbcr", Log);

    /* 4. PLL0 -> 1500 MHz */
    ok &= A690Pll0On(cc, Apply, Log);

    /* 5. MDP root (PLL0/3 -> 500 MHz) + MDP/LUT/VSYNC branches */
    ok &= A690RcgSet(cc, DISPCC_MDP_RCG, DISPCC_MDP_RCG_CFG_500, Apply,
                     "disp mdp_rcg", Log);
    ok &= A690BranchOn(cc, DISPCC_MDP_CBCR, Apply, "disp mdp_cbcr", Log);
    ok &= A690BranchOn(cc, DISPCC_MDP_LUT_CBCR, Apply, "disp lut_cbcr", Log);
    ok &= A690RcgSet(cc, DISPCC_VSYNC_RCG, DISPCC_VSYNC_RCG_CFG_TCXO, Apply,
                     "disp vsync_rcg", Log);
    ok &= A690BranchOn(cc, DISPCC_VSYNC_CBCR, Apply, "disp vsync_cbcr", Log);

    /* 6. AXI bus clocks */
    ok &= A690BranchOn(gcc, GCC_DISP_HF_AXI_CBCR, Apply, "disp hf_axi", Log);
    ok &= A690BranchOn(gcc, GCC_DISP_SF_AXI_CBCR, Apply, "disp sf_axi", Log);

    /* 7. Core reset: only pulse when we just powered the domain up. */
    if (Apply && wasOff) {
        A690Dw(cc, DISPCC_MDSS_CORE_BCR, 1u);
        KeStallExecutionProcessor(10);
        A690Dw(cc, DISPCC_MDSS_CORE_BCR, 0u);
        Log("disp core reset pulse", 1, 0);
    } else {
        Log("disp core_bcr", A690Dr(cc, DISPCC_MDSS_CORE_BCR), 0);
    }

    /* 8. Report the DPU hw revision (MDP reg 0x0) */
    {
        PHYSICAL_ADDRESS pa2;
        volatile UCHAR *mdp;
        pa2.QuadPart = 0x0AE01000ULL;
        mdp = (volatile UCHAR *)MmMapIoSpaceEx(pa2, PAGE_SIZE,
                                               PAGE_READWRITE | PAGE_NOCACHE);
        if (mdp) {
            rev = A690Dr(mdp, 0);
            Log("disp dpu rev", rev, ok);
            MmUnmapIoSpace((PVOID)mdp, PAGE_SIZE);
        }
    }

out:
    if (cc)
        MmUnmapIoSpace((PVOID)cc, A690_DISPCC0_SIZE);
    if (gcc)
        MmUnmapIoSpace((PVOID)gcc, PAGE_SIZE);
    Log("disp powerup done", ok, 0);
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}


/* ---- DSI clocks (dispcc0) for the 60Hz dual-DSI mode ---- */
/*
 * Live values (2026-12-18, QCDX running):
 *   pclk0/1 cbcr = 1, byte0/1 cbcr = 1, byte0/1_intf cbcr = 1, esc0/1 cbcr = 1
 *   pclk0/1 rcg cfg = 0x100  (src_sel=1 -> DSI0 PHY DSICLK, divider field 0)
 *   byte0/1 rcg cfg = 0x200  (src_sel=2 -> DSI0 PHY BYTECLK, divider field 0)
 *   esc0/1  rcg cfg = 0x000  (src_sel=0 -> TCXO, divider field 0)
 *   byte0/1 intf div = 1     (divider field 1 -> byte_intf = byte/2)
 * PHY1 is the bonded slave: both DSI pclk/byte clocks are sourced from PHY0's
 * PLL outputs (src_sel 1 / 2 on both instances).
 */
#define DISPCC_PCLK0_CBCR       0x2004u
#define DISPCC_PCLK1_CBCR       0x2008u
#define DISPCC_BYTE0_CBCR       0x2044u
#define DISPCC_BYTE0_INTF_CBCR  0x2048u
#define DISPCC_BYTE1_CBCR       0x204cu
#define DISPCC_BYTE1_INTF_CBCR  0x2050u
#define DISPCC_ESC0_CBCR        0x2054u
#define DISPCC_ESC1_CBCR        0x2058u
#define DISPCC_PCLK0_RCG        0x20c4u
#define DISPCC_PCLK1_RCG        0x20dcu
#define DISPCC_BYTE0_RCG        0x213cu
#define DISPCC_BYTE0_INTF_DIV   0x2154u
#define DISPCC_BYTE1_RCG        0x2158u
#define DISPCC_BYTE1_INTF_DIV   0x2170u
#define DISPCC_ESC0_RCG         0x2174u
#define DISPCC_ESC1_RCG         0x218cu

#define A690_PCLK_RCG_CFG_DSICLK  0x00000100u /* src_sel=1 (DSI0 PHY DSICLK) */
#define A690_BYTE_RCG_CFG_BYTECLK 0x00000200u /* src_sel=2 (DSI0 PHY BYTECLK) */
#define A690_ESC_RCG_CFG_TCXO     0x00000000u /* src_sel=0 (TCXO) */
#define A690_BYTE_DIV_VAL         0x00000001u /* byte_intf = byte/2 */

NTSTATUS A690DispDsiClocks(BOOLEAN Apply, A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *cc = NULL;
    BOOLEAN ok = TRUE;
    ULONG v;

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    pa.QuadPart = A690_DISPCC0_PA;
    cc = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_DISPCC0_SIZE,
                                          PAGE_READWRITE | PAGE_NOCACHE);
    if (!cc) {
        Log("dsi clk map failed", 0, 0);
        return STATUS_UNSUCCESSFUL;
    }

    Log("dsi clk start", Apply, 0);

    /* branches */
    ok &= A690BranchOn(cc, DISPCC_PCLK0_CBCR, Apply, "dsi.pclk0_cbcr", Log);
    ok &= A690BranchOn(cc, DISPCC_PCLK1_CBCR, Apply, "dsi.pclk1_cbcr", Log);
    ok &= A690BranchOn(cc, DISPCC_BYTE0_CBCR, Apply, "dsi.byte0_cbcr", Log);
    ok &= A690BranchOn(cc, DISPCC_BYTE0_INTF_CBCR, Apply, "dsi.byte0_intf_cbcr", Log);
    ok &= A690BranchOn(cc, DISPCC_BYTE1_CBCR, Apply, "dsi.byte1_cbcr", Log);
    ok &= A690BranchOn(cc, DISPCC_BYTE1_INTF_CBCR, Apply, "dsi.byte1_intf_cbcr", Log);
    ok &= A690BranchOn(cc, DISPCC_ESC0_CBCR, Apply, "dsi.esc0_cbcr", Log);
    ok &= A690BranchOn(cc, DISPCC_ESC1_CBCR, Apply, "dsi.esc1_cbcr", Log);

    /* root clocks */
    ok &= A690RcgSet(cc, DISPCC_PCLK0_RCG, A690_PCLK_RCG_CFG_DSICLK, Apply,
                     "dsi.pclk0_rcg", Log);
    ok &= A690RcgSet(cc, DISPCC_PCLK1_RCG, A690_PCLK_RCG_CFG_DSICLK, Apply,
                     "dsi.pclk1_rcg", Log);
    ok &= A690RcgSet(cc, DISPCC_BYTE0_RCG, A690_BYTE_RCG_CFG_BYTECLK, Apply,
                     "dsi.byte0_rcg", Log);
    ok &= A690RcgSet(cc, DISPCC_BYTE1_RCG, A690_BYTE_RCG_CFG_BYTECLK, Apply,
                     "dsi.byte1_rcg", Log);
    ok &= A690RcgSet(cc, DISPCC_ESC0_RCG, A690_ESC_RCG_CFG_TCXO, Apply,
                     "dsi.esc0_rcg", Log);
    ok &= A690RcgSet(cc, DISPCC_ESC1_RCG, A690_ESC_RCG_CFG_TCXO, Apply,
                     "dsi.esc1_rcg", Log);

    /* byte_intf dividers */
    v = A690Dr(cc, DISPCC_BYTE0_INTF_DIV);
    if (v != A690_BYTE_DIV_VAL) {
        ok = FALSE;
        Log("dsi.byte0_div", v, A690_BYTE_DIV_VAL);
        if (Apply) {
            A690Dw(cc, DISPCC_BYTE0_INTF_DIV, A690_BYTE_DIV_VAL);
        }
    } else {
        Log("dsi.byte0_div", v, 0);
    }
    v = A690Dr(cc, DISPCC_BYTE1_INTF_DIV);
    if (v != A690_BYTE_DIV_VAL) {
        ok = FALSE;
        Log("dsi.byte1_div", v, A690_BYTE_DIV_VAL);
        if (Apply) {
            A690Dw(cc, DISPCC_BYTE1_INTF_DIV, A690_BYTE_DIV_VAL);
        }
    } else {
        Log("dsi.byte1_div", v, 0);
    }

    MmUnmapIoSpace((PVOID)cc, A690_DISPCC0_SIZE);
    Log("dsi clk done", ok, 0);
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}


/* ---- Full mdss0 display bring-up sequence ----
 * Order: mdss0 power/clock (dispcc0 GDSC, PLL0, MDP/AHB/VSYNC), DSI clocks
 * (byte/pclk/esc), DPU sub-blocks (CTL/LM/INTF/DSC/PP/SSPP), DSI controllers
 * and DSI PHYs. Every step was verified against the live QCDX state
 * (ProbeDpu=5/10/13/15) before being combined here. */
NTSTATUS A690DisplayBringUp(BOOLEAN Force, A690_LOG_FN Log)
{
    NTSTATUS st;
    ULONG dpuFlags, dsiFlags;

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    Log("bringup start", Force ? 1 : 0, 0);

    st = A690DispPowerUp(TRUE, Log);
    if (!NT_SUCCESS(st)) {
        Log("bringup mdss power failed", st, 0);
        return st;
    }

    st = A690DispDsiClocks(TRUE, Log);
    if (!NT_SUCCESS(st)) {
        Log("bringup dsi clocks failed", st, 0);
        return st;
    }

    dpuFlags = A690_DPU_PROG_WRITE | (Force ? A690_DPU_PROG_FORCE : 0u);
    st = A690DpuProgram(dpuFlags, Log);
    if (!NT_SUCCESS(st)) {
        Log("bringup dpu failed", st, 0);
        return st;
    }

    dsiFlags = A690_DSI_PROG_WRITE | (Force ? A690_DSI_PROG_FORCE : 0u);
    st = A690DsiProgram(dsiFlags, Log);
    if (!NT_SUCCESS(st)) {
        Log("bringup dsi failed", st, 0);
        return st;
    }

    st = A690DsiPhyProgram(dsiFlags, Log);
    if (!NT_SUCCESS(st)) {
        Log("bringup dsi phy failed", st, 0);
        return st;
    }

    Log("bringup done", 1, 0);
    return STATUS_SUCCESS;
}
