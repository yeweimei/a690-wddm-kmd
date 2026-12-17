// A690 display processing unit (DPU 8.0, sc8280xp) sub-block bring-up.
//
// Everything here is derived from the mainline Linux DPU driver:
//   dpu_hw_intf.c     INTF timing engine formulas (setup_timing_engine)
//   dpu_hw_lm.c       LM op_mode / out_size
//   dpu_hw_dsc_1_2.c  DSC 1.2 hw block (encoder +0x100/+0x200, ctl +0xf00/+0xf80)
//   dpu_hw_ctl.c      CTL_TOP / active bits / flush registers
//   dpu_hw_pingpong.c PP bind (INTF_MUX / DSC_CTL low nibble)
//
// Target mode (1600x2560 @120Hz, dual DSI + DSC 1.1, split):
//   per-interface stream timing is the DSC-compressed timing QCDX programs:
//     width 267 (= ceil(800 * 8bpp / 24bpp)), height 2560,
//     htotal 407 (hspw 40, hbp 40, hfp 60), vtotal 5472 (vspw 4, vbp 18,
//     vfp 2890).
//   Registers marked "observed" were read back from QCDX on the test machine
//   (2026-12-17, display on) and are not derivable from mainline code alone.

#include <ntddk.h>
#include <ntstrsafe.h>
#include <stdarg.h>

#include "a690_dpu.h"

#define A690_DPU_TAG 'U69A'

#define A690_MDP_PA     0x0AE01000ULL
#define A690_MDP_SIZE   0x90000u

/* SSPP blocks (dpu_8_0_sc8280xp.h): sspp_0..3 (VIG) and sspp_8..11 (DMA) */
static const ULONG g_A690SsppBase[8] = {
    0x04000u, 0x06000u, 0x08000u, 0x0a000u,
    0x24000u, 0x26000u, 0x28000u, 0x2a000u,
};

/* ---- offsets inside the MDP aperture (dpu_8_0_sc8280xp.h) ---- */
#define DPU_TOP_OFF     0x00000u
#define DPU_LM_OFF      0x44000u
#define DPU_CTL_OFF     0x15000u
#define DPU_INTF_OFF    0x34000u
#define DPU_PP_OFF      0x69000u
#define DPU_DCE_OFF     0x80000u

/* MDP top */
#define TOP_INTR_EN         0x010u

/* CTL */
#define CTL_TOP             0x014u
#define CTL_FLUSH           0x018u
#define CTL_START           0x01cu
#define CTL_DSC_ACTIVE      0x0e8u
#define CTL_INTF_ACTIVE     0x0f4u
#define CTL_DSC_FLUSH       0x104u
#define CTL_INTF_FLUSH      0x110u
#define CTL_PERIPH_FLUSH    0x128u
#define CTL_INTF_MASTER     0x134u

/* LM */
#define LM_OP_MODE          0x00u
#define LM_OUT_SIZE         0x04u

/* INTF */
#define INTF_TIMING_EN           0x000u
#define INTF_CONFIG              0x004u
#define INTF_HSYNC_CTL           0x008u
#define INTF_VSYNC_PERIOD_F0     0x00cu
#define INTF_VSYNC_PULSE_F0      0x014u
#define INTF_DISPLAY_V_START_F0  0x01cu
#define INTF_DISPLAY_V_END_F0    0x024u
#define INTF_ACTIVE_V_START_F0   0x02cu
#define INTF_ACTIVE_V_END_F0     0x034u
#define INTF_DISPLAY_HCTL        0x03cu
#define INTF_ACTIVE_HCTL         0x040u
#define INTF_POLARITY_CTL        0x050u
#define INTF_CONFIG2             0x060u
#define INTF_DISPLAY_DATA_HCTL   0x064u
#define INTF_ACTIVE_DATA_HCTL    0x068u
#define INTF_PANEL_FORMAT        0x090u
#define INTF_MUX                 0x25cu

/* INTF_CONFIG bits */
#define INTF_CFG_ACTIVE_H_EN     (1u << 29)
#define INTF_CFG_ACTIVE_V_EN     (1u << 30)

/* INTF_CONFIG2 bits */
#define INTF_CFG2_DATABUS_WIDEN  (1u << 0)
#define INTF_CFG2_DATA_HCTL_EN   (1u << 4)
#define INTF_CFG2_QCDX_BIT8      (1u << 8)  /* observed, meaning TBD */
#define INTF_CFG2_DCE_COMPRESS   (1u << 12)

/* Pingpong */
#define PP_DSC_MODE         0x0a0u

/* DSC encoder registers (relative to enc sub-block) */
#define DSC_ENC_DF_CTRL         0x00u
#define DSC_ENC_MAIN_CONF       0x30u
#define DSC_ENC_PICTURE_SIZE    0x34u
#define DSC_ENC_SLICE_SIZE      0x38u
#define DSC_ENC_MISC_SIZE       0x3cu
#define DSC_ENC_HRD_DELAYS      0x40u
#define DSC_ENC_RC_SCALE        0x44u
#define DSC_ENC_RC_SCALE_INC_DEC 0x48u
#define DSC_ENC_RC_OFFSETS_1    0x4cu
#define DSC_ENC_RC_OFFSETS_2    0x50u
#define DSC_ENC_RC_OFFSETS_3    0x54u
#define DSC_ENC_RC_OFFSETS_4    0x58u
#define DSC_ENC_FLATNESS_QP     0x5cu
#define DSC_ENC_RC_MODEL_SIZE   0x60u
#define DSC_ENC_RC_CONFIG       0x64u
#define DSC_ENC_RC_BUF_THRESH_0 0x68u
#define DSC_ENC_RC_BUF_THRESH_1 0x6cu
#define DSC_ENC_RC_BUF_THRESH_2 0x70u
#define DSC_ENC_RC_BUF_THRESH_3 0x74u
#define DSC_ENC_RC_MIN_QP_0     0x78u
#define DSC_ENC_RC_MIN_QP_1     0x7cu
#define DSC_ENC_RC_MIN_QP_2     0x80u
#define DSC_ENC_RC_MAX_QP_0     0x84u
#define DSC_ENC_RC_MAX_QP_1     0x88u
#define DSC_ENC_RC_MAX_QP_2     0x8cu
#define DSC_ENC_RC_BPG_OFFSETS_0 0x90u
#define DSC_ENC_RC_BPG_OFFSETS_1 0x94u
#define DSC_ENC_RC_BPG_OFFSETS_2 0x98u

/* DSC control registers (relative to ctl sub-block) */
#define DSC_CTL_CTL         0x00u
#define DSC_CTL_CFG         0x04u
#define DSC_CTL_DATA_SWAP   0x08u
#define DSC_CTL_CLK_CTRL    0x0cu

/* QCDX observed register config blocks (see doc comments in header) */
#define A690_INTF_CFG_OBSERVED     0x00800000u

#define A690_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/*
 * Per-interface (DSC-compressed) stream timing seen in QCDX's live config.
 * Reconstructed from the INTF timing registers:
 *   hsync_ctl     0x01970028 -> period 407, pulse 40
 *   display_hctl  0x015a0050 -> hsync_start 80 (hbp 40), end 346 (hfp 60)
 *   vsync_period  0x0021fba0 -> 407 * 5472
 *   vsync_pulse   0x0000065c -> 407 * 4
 *   disp_v_start  0x000022fa -> 407 * 22  (vspw 4 + vbp 18)
 *   disp_v_end    0x001008f9 -> 407 * 2582 - 1 (vfp 2890)
 */
typedef struct _A690_DISP_MODE {
    ULONG Width;        /* 267 = ceil(800 * 8 / 24) compressed pclk */
    ULONG Height;       /* 2560 */
    ULONG HTotal;       /* 407 */
    ULONG VTotal;       /* 5472 */
    ULONG HSyncPulse;   /* 40 */
    ULONG HBackPorch;   /* 40 */
    ULONG HFrontPorch;  /* 60 */
    ULONG VSyncPulse;   /* 4 */
    ULONG VBackPorch;   /* 18 */
    ULONG VFrontPorch;  /* 2890 */
    ULONG PictureWidth;   /* 800  (per DSC encoder / per LM) */
    ULONG PictureHeight;  /* 2560 */
    ULONG DceBytesPerLine;/* 800  compressed bytes per line per DCE */
    BOOLEAN WideBus;
    BOOLEAN Compression;
} A690_DISP_MODE;

static VOID A690DpuGetMode(A690_DISP_MODE *m)
{
    RtlZeroMemory(m, sizeof(*m));
    m->Width = 267u;
    m->Height = 2560u;
    m->HTotal = 407u;
    m->VTotal = 5472u;
    m->HSyncPulse = 40u;
    m->HBackPorch = 40u;
    m->HFrontPorch = 60u;
    m->VSyncPulse = 4u;
    m->VBackPorch = 18u;
    m->VFrontPorch = 2890u;
    m->PictureWidth = 800u;
    m->PictureHeight = 2560u;
    m->DceBytesPerLine = 800u;
    m->WideBus = TRUE;
    m->Compression = TRUE;
}

typedef struct _A690_DPU_CTX {
    volatile UCHAR *Mdp;
    A690_LOG_FN Log;
    BOOLEAN Write;
    BOOLEAN Force;      /* write every planned register even when equal */
    ULONG Match;
    ULONG Differ;
    ULONG Written;
    ULONG Bad;
} A690_DPU_CTX;

typedef struct _A690_REG_VAL {
    ULONG Off;
    ULONG Val;
    const char *Name;
} A690_REG_VAL;

static ULONG A690DpuRead(volatile UCHAR *base, ULONG off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(base + off));
}

static VOID A690DpuWrite(volatile UCHAR *base, ULONG off, ULONG val)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(base + off), val);
}

static VOID A690DpuCheck(A690_DPU_CTX *c, const char *name, ULONG off,
                         ULONG want, ULONG mask)
{
    ULONG cur = A690DpuRead(c->Mdp, off);
    ULONG nv;

    if ((cur & mask) == (want & mask)) {
        c->Match++;
        c->Log(name, cur, want);
        if (!(c->Write && c->Force))
            return;
    } else {
        c->Differ++;
        c->Log(name, cur, want); /* current vs wanted */
        if (!c->Write)
            return;
    }
    nv = (cur & ~mask) | (want & mask);
    A690DpuWrite(c->Mdp, off, nv);
    c->Written++;
    cur = A690DpuRead(c->Mdp, off);
    if ((cur & mask) == (want & mask)) {
        c->Log("dpu wr ok", cur, off);
    } else {
        c->Bad++;
        c->Log("dpu wr bad", cur, want);
    }
}

static VOID A690DpuCheckF(A690_DPU_CTX *c, ULONG off, ULONG want, ULONG mask,
                          const char *fmt, ...)
{
    char nm[64];
    va_list args;

    va_start(args, fmt);
    RtlStringCbVPrintfA(nm, sizeof(nm), fmt, args);
    va_end(args);
    A690DpuCheck(c, nm, off, want, mask);
}

/* log-only readback for registers that are dynamic (runtime-driven by QCDX) */
static VOID A690DpuInfo(A690_DPU_CTX *c, const char *name, ULONG off)
{
    c->Log(name, A690DpuRead(c->Mdp, off), 0);
}

/* ---- DSC encoder config for DSC 1.1, 8bpp, 800x2560, 800x20 slices ---- */
static const A690_REG_VAL g_A690DscEncRegs[] = {
    { DSC_ENC_DF_CTRL, 0x257c0202u, "df_ctrl" },
    { DSC_ENC_MAIN_CONF, 0x10120258u, "main_conf" },
    { DSC_ENC_PICTURE_SIZE, 0x0a000320u, "picture_size" },
    { DSC_ENC_SLICE_SIZE, 0x00140320u, "slice_size" },
    { DSC_ENC_MISC_SIZE, 0x00000320u, "misc_size" },
    { DSC_ENC_HRD_DELAYS, 0x02910200u, "hrd_delays" },
    { DSC_ENC_RC_SCALE, 0x00000020u, "rc_scale" },
    { DSC_ENC_RC_SCALE_INC_DEC, 0x000b0247u, "rc_scale_inc_dec" },
    { DSC_ENC_RC_OFFSETS_1, 0x0000000cu, "rc_offsets_1" },
    { DSC_ENC_RC_OFFSETS_2, 0x0368050eu, "rc_offsets_2" },
    { DSC_ENC_RC_OFFSETS_3, 0x10e01800u, "rc_offsets_3" },
    { DSC_ENC_RC_OFFSETS_4, 0x00000000u, "rc_offsets_4" },
    { DSC_ENC_FLATNESS_QP, 0x00000983u, "flatness_qp" },
    { DSC_ENC_RC_MODEL_SIZE, 0x00002000u, "rc_model_size" },
    { DSC_ENC_RC_CONFIG, 0x03316b06u, "rc_config" },
    { DSC_ENC_RC_BUF_THRESH_0, 0x382a1c0eu, "rc_buf_thresh_0" },
    { DSC_ENC_RC_BUF_THRESH_1, 0x69625446u, "rc_buf_thresh_1" },
    { DSC_ENC_RC_BUF_THRESH_2, 0x7b797770u, "rc_buf_thresh_2" },
    { DSC_ENC_RC_BUF_THRESH_3, 0x00007e7du, "rc_buf_thresh_3" },
    { DSC_ENC_RC_MIN_QP_0, 0x00308400u, "rc_min_qp_0" },
    { DSC_ENC_RC_MIN_QP_1, 0x00318c63u, "rc_min_qp_1" },
    { DSC_ENC_RC_MIN_QP_2, 0x00d394a5u, "rc_min_qp_2" },
    { DSC_ENC_RC_MAX_QP_0, 0x00731484u, "rc_max_qp_0" },
    { DSC_ENC_RC_MAX_QP_1, 0x00a4a0e7u, "rc_max_qp_1" },
    { DSC_ENC_RC_MAX_QP_2, 0x00f6b58bu, "rc_max_qp_2" },
    { DSC_ENC_RC_BPG_OFFSETS_0, 0x3cf80002u, "rc_bpg_offsets_0" },
    { DSC_ENC_RC_BPG_OFFSETS_1, 0x36e38e3au, "rc_bpg_offsets_1" },
    { DSC_ENC_RC_BPG_OFFSETS_2, 0x34d34d36u, "rc_bpg_offsets_2" },
};

/* DSC control sub-block: dsc_ctl = PP index (0/1), cfg = enable + bpc8 + video */
static const A690_REG_VAL g_A690DscCtlRegs[] = {
    { DSC_CTL_CFG, 0x00000801u, "dsc_cfg" },
    { DSC_CTL_DATA_SWAP, 0x0002c688u, "data_in_swap" },
};

static VOID A690DpuPlanTop(A690_DPU_CTX *c)
{
    /* dynamic: QCDX enables the intf1 underrun / vsync IRQ bits at runtime
     * (seen 0x0c000000 then 0x04000000) -> informational only */
    A690DpuInfo(c, "dpu.top.intr_en(dyn)", DPU_TOP_OFF + TOP_INTR_EN);
}

static VOID A690DpuPlanCtl(A690_DPU_CTX *c)
{
    A690DpuCheck(c, "dpu.ctl.top", DPU_CTL_OFF + CTL_TOP, 0xf0000000u,
                 0xffffffffu);
    A690DpuCheck(c, "dpu.ctl.dsc_active", DPU_CTL_OFF + CTL_DSC_ACTIVE,
                 0x3u, 0xffffffffu);
    A690DpuCheck(c, "dpu.ctl.intf_active", DPU_CTL_OFF + CTL_INTF_ACTIVE,
                 0x6u, 0xffffffffu);
    A690DpuCheck(c, "dpu.ctl.intf_master", DPU_CTL_OFF + CTL_INTF_MASTER,
                 0x2u, 0xffffffffu);
    A690DpuCheck(c, "dpu.ctl.layer_active", DPU_CTL_OFF + 0x130u,
                 0x0u, 0xffffffffu);
    A690DpuCheck(c, "dpu.ctl.pipe_active", DPU_CTL_OFF + 0x12cu,
                 0x0u, 0xffffffffu);
}

static VOID A690DpuPlanLm(A690_DPU_CTX *c, const A690_DISP_MODE *m)
{
    ULONG i;

    for (i = 0; i < 2; i++) {
        ULONG b = DPU_LM_OFF + i * 0x1000u;
        /* QCDX sets bit1 (0x2) on both; lm1 adds SPLIT_LEFT_RIGHT (bit31) */
        ULONG op = 0x2u | (i ? 0x80000000u : 0u);

        A690DpuCheckF(c, b + LM_OP_MODE, op, 0xffffffffu,
                      "dpu.lm%u.op_mode", i);
        A690DpuCheckF(c, b + LM_OUT_SIZE,
                      (m->PictureHeight << 16) | m->PictureWidth, 0xffffffffu,
                      "dpu.lm%u.out_size", i);
    }
}

static VOID A690DpuPlanIntf(A690_DPU_CTX *c, const A690_DISP_MODE *m, ULONG idx)
{
    ULONG b = DPU_INTF_OFF + idx * 0x1000u; /* intf1 0x35000, intf2 0x36000 */
    ULONG hsync_period = m->HSyncPulse + m->HBackPorch + m->Width + m->HFrontPorch;
    ULONG vsync_period = m->VSyncPulse + m->VBackPorch + m->Height + m->VFrontPorch;
    ULONG display_v_start = (m->VSyncPulse + m->VBackPorch) * hsync_period;
    ULONG display_v_end = (vsync_period - m->VFrontPorch) * hsync_period - 1u;
    ULONG hsync_start_x = m->HBackPorch + m->HSyncPulse;
    ULONG hsync_end_x = hsync_period - m->HFrontPorch - 1u;
    ULONG hsync_ctl = (hsync_period << 16) | m->HSyncPulse;
    ULONG display_hctl = (hsync_end_x << 16) | hsync_start_x;
    ULONG cfg, cfg2, data_width, data_hctl;

    cfg = A690_INTF_CFG_OBSERVED;
    cfg2 = 0;
    if (m->WideBus)
        cfg2 |= INTF_CFG2_DATABUS_WIDEN;
    if (!(m->Compression && !m->WideBus))
        cfg2 |= INTF_CFG2_DATA_HCTL_EN;
    if (m->Compression)
        cfg2 |= INTF_CFG2_DCE_COMPRESS | INTF_CFG2_QCDX_BIT8;

    if (m->Compression) {
        data_width = m->WideBus ? ((m->DceBytesPerLine + 5u) / 6u)
                                : ((m->DceBytesPerLine + 2u) / 3u);
    } else if (m->WideBus) {
        data_width = m->Width >> 1;
    } else {
        data_width = m->Width;
    }
    data_hctl = ((hsync_start_x + data_width - 1u) << 16) | hsync_start_x;

    A690DpuCheckF(c, b + INTF_TIMING_EN, idx == 1 ? 1u : 0u, 0xffffffffu,
                  "dpu.intf%u.timing_en", idx);
    A690DpuCheckF(c, b + INTF_CONFIG, cfg, 0xffffffffu,
                  "dpu.intf%u.config", idx);
    A690DpuCheckF(c, b + INTF_HSYNC_CTL, hsync_ctl, 0xffffffffu,
                  "dpu.intf%u.hsync_ctl", idx);
    A690DpuCheckF(c, b + INTF_VSYNC_PERIOD_F0, vsync_period * hsync_period,
                  0xffffffffu, "dpu.intf%u.vsync_period", idx);
    A690DpuCheckF(c, b + INTF_VSYNC_PULSE_F0, m->VSyncPulse * hsync_period,
                  0xffffffffu, "dpu.intf%u.vsync_pulse", idx);
    A690DpuCheckF(c, b + INTF_DISPLAY_V_START_F0, display_v_start, 0xffffffffu,
                  "dpu.intf%u.disp_v_start", idx);
    A690DpuCheckF(c, b + INTF_DISPLAY_V_END_F0, display_v_end, 0xffffffffu,
                  "dpu.intf%u.disp_v_end", idx);
    A690DpuCheckF(c, b + INTF_ACTIVE_V_START_F0, 0u, 0xffffffffu,
                  "dpu.intf%u.active_v_start", idx);
    A690DpuCheckF(c, b + INTF_ACTIVE_V_END_F0, 0u, 0xffffffffu,
                  "dpu.intf%u.active_v_end", idx);
    A690DpuCheckF(c, b + INTF_DISPLAY_HCTL, display_hctl, 0xffffffffu,
                  "dpu.intf%u.disp_hctl", idx);
    A690DpuCheckF(c, b + INTF_ACTIVE_HCTL, 0u, 0xffffffffu,
                  "dpu.intf%u.active_hctl", idx);
    A690DpuCheckF(c, b + INTF_POLARITY_CTL, 0u, 0xffffffffu,
                  "dpu.intf%u.polarity", idx);
    A690DpuCheckF(c, b + INTF_CONFIG2, cfg2, 0xffffffffu,
                  "dpu.intf%u.config2", idx);
    A690DpuCheckF(c, b + INTF_DISPLAY_DATA_HCTL, data_hctl, 0xffffffffu,
                  "dpu.intf%u.disp_data_hctl", idx);
    A690DpuCheckF(c, b + INTF_ACTIVE_DATA_HCTL, 0u, 0xffffffffu,
                  "dpu.intf%u.active_data_hctl", idx);
    /* RGB888 8bpc: bpc fields 0 (BPC8), 0x21 in bits 8-15 */
    A690DpuCheckF(c, b + INTF_PANEL_FORMAT, 0x00002100u, 0xffffffffu,
                  "dpu.intf%u.panel_format", idx);
    /* QCDX's INTF_MUX carries 0xf in bits 16-19; PP index in the low nibble */
    A690DpuCheckF(c, b + INTF_MUX, 0x000f0000u | (idx - 1u), 0xffffffffu,
                  "dpu.intf%u.intf_mux", idx);
}

static VOID A690DpuPlanDsc(A690_DPU_CTX *c)
{
    ULONG i, k;

    for (i = 0; i < 2; i++) {
        ULONG enc = DPU_DCE_OFF + (i == 0 ? 0x100u : 0x200u);
        ULONG ctl = DPU_DCE_OFF + (i == 0 ? 0xf00u : 0xf80u);

        for (k = 0; k < A690_ARRAY_SIZE(g_A690DscEncRegs); k++) {
            A690DpuCheckF(c, enc + g_A690DscEncRegs[k].Off,
                          g_A690DscEncRegs[k].Val, 0xffffffffu,
                          "dpu.dsc%u.%s", i, g_A690DscEncRegs[k].Name);
        }
        /* dsc_ctl binds the DSC to its PP (0 or 1); 0xf would be disabled */
        A690DpuCheckF(c, ctl + DSC_CTL_CTL, i, 0xffffffffu,
                      "dpu.dsc%u.dsc_ctl", i);
        for (k = 0; k < A690_ARRAY_SIZE(g_A690DscCtlRegs); k++) {
            A690DpuCheckF(c, ctl + g_A690DscCtlRegs[k].Off,
                          g_A690DscCtlRegs[k].Val, 0xffffffffu,
                          "dpu.dsc%u.%s", i, g_A690DscCtlRegs[k].Name);
        }
    }
    /* shared DCE0 common config: slice_count=1 -> (1 & 3) << 7 = 0x80 */
    A690DpuCheck(c, "dpu.dsc.cmn_main_cnf", DPU_DCE_OFF, 0x80u, 0xffffffffu);
    /* DSC_CLK_CTRL is dynamic (seen 0xc0000000 and 0) -> informational */
    A690DpuInfo(c, "dpu.dsc0.clk_ctrl(dyn)", DPU_DCE_OFF + 0xf00u + DSC_CTL_CLK_CTRL);
    A690DpuInfo(c, "dpu.dsc1.clk_ctrl(dyn)", DPU_DCE_OFF + 0xf80u + DSC_CTL_CLK_CTRL);
}


/* ---- SSPP (source pipe) plan for the primary scanout ----
 * QCDX live state (2026-12-17): VIG0/VIG1 read the left/right 800x2560 halves
 * of one 1600x2560 linear ARGB8888 surface (stride 6400, x offset 0 / 800).
 *   src_format 0x0237ff: interleaved, 4x8bpc, alpha, 32bpp, unpack tight
 *   unpack     0x03020001: ARGB8888 element map {B,G,R,A} -> C1,C0,C2,C3
 *   op_mode    0x80000000: PE_OVERRIDE only (no BWC: linear fetch)
 *   fetch_cfg  0x87 (DPU_FETCH_CONFIG_RESET_VALUE)
 * The source address is dynamic (flip target) and is not compared.
 */
#define SSPP_SRC_SIZE          0x00u
#define SSPP_SRC_XY            0x08u
#define SSPP_OUT_SIZE          0x0cu
#define SSPP_OUT_XY            0x10u
#define SSPP_SRC0_ADDR         0x14u
#define SSPP_SRC_YSTRIDE0      0x24u
#define SSPP_SRC_FORMAT        0x30u
#define SSPP_SRC_UNPACK_PATTERN 0x34u
#define SSPP_SRC_OP_MODE       0x38u
#define SSPP_UBWC_STATIC_CTRL  0x44u
#define SSPP_FETCH_CONFIG      0x48u
#define SSPP_DANGER_LUT        0x60u
#define SSPP_SAFE_LUT          0x64u
#define SSPP_QOS_CTRL          0x6cu
#define SSPP_MULTIRECT_OPMODE  0x170u

#define A690_SSPP_FMT_ARGB8888_LINEAR  0x000237ffu
#define A690_SSPP_UNPACK_ARGB8888      0x03020001u
#define A690_SSPP_OPMODE_LINEAR        0x80000000u
#define A690_SSPP_FETCH_CONFIG_VAL     0x00000087u
#define A690_SSPP_DANGER_LUT_VAL       0x000fffffu
#define A690_SSPP_SAFE_LUT_VAL         0x0000fff0u
#define A690_SSPP_QOS_CTRL_VAL         0x00000001u
#define A690_SSPP_UBWC_STATIC_DEFAULT  0x40000101u

static VOID A690DpuPlanSspp(A690_DPU_CTX *c, const A690_DISP_MODE *m)
{
    ULONG i;
    ULONG full_width = m->PictureWidth * 2u;   /* 1600 */
    ULONG stride = full_width * 4u;            /* 6400, ARGB8888 */
    ULONG size = (m->PictureHeight << 16) | m->PictureWidth;
    ULONG pos;

    for (i = 0; i < 2; i++) {
        ULONG b = g_A690SsppBase[i];
        pos = i ? m->PictureWidth : 0u;

        A690DpuCheckF(c, b + SSPP_SRC_SIZE, size, 0xffffffffu,
                      "sspp%u.src_size", i);
        A690DpuCheckF(c, b + SSPP_SRC_XY, pos, 0xffffffffu,
                      "sspp%u.src_xy", i);
        A690DpuCheckF(c, b + SSPP_OUT_SIZE, size, 0xffffffffu,
                      "sspp%u.out_size", i);
        A690DpuCheckF(c, b + SSPP_OUT_XY, pos, 0xffffffffu,
                      "sspp%u.out_xy", i);
        A690DpuCheckF(c, b + SSPP_SRC_YSTRIDE0, stride, 0xffffffffu,
                      "sspp%u.ystride0", i);
        A690DpuCheckF(c, b + SSPP_SRC_FORMAT, A690_SSPP_FMT_ARGB8888_LINEAR,
                      0xffffffffu, "sspp%u.src_format", i);
        A690DpuCheckF(c, b + SSPP_SRC_UNPACK_PATTERN,
                      A690_SSPP_UNPACK_ARGB8888, 0xffffffffu,
                      "sspp%u.unpack_pat", i);
        A690DpuCheckF(c, b + SSPP_SRC_OP_MODE, A690_SSPP_OPMODE_LINEAR,
                      0xffffffffu, "sspp%u.op_mode", i);
        A690DpuCheckF(c, b + SSPP_FETCH_CONFIG, A690_SSPP_FETCH_CONFIG_VAL,
                      0xffffffffu, "sspp%u.fetch_config", i);
        A690DpuCheckF(c, b + SSPP_DANGER_LUT, A690_SSPP_DANGER_LUT_VAL,
                      0xffffffffu, "sspp%u.danger_lut", i);
        A690DpuCheckF(c, b + SSPP_SAFE_LUT, A690_SSPP_SAFE_LUT_VAL,
                      0xffffffffu, "sspp%u.safe_lut", i);
        A690DpuCheckF(c, b + SSPP_QOS_CTRL, A690_SSPP_QOS_CTRL_VAL,
                      0xffffffffu, "sspp%u.qos_ctrl", i);
        A690DpuCheckF(c, b + SSPP_UBWC_STATIC_CTRL,
                      A690_SSPP_UBWC_STATIC_DEFAULT, 0xffffffffu,
                      "sspp%u.ubwc_static", i);
        A690DpuCheckF(c, b + SSPP_MULTIRECT_OPMODE, 0u, 0xffffffffu,
                      "sspp%u.multirect", i);
        /* dynamic: scanout buffer address (changes on every flip) */
        A690DpuInfo(c, i ? "sspp1.src0_addr(dyn)" : "sspp0.src0_addr(dyn)",
                    b + SSPP_SRC0_ADDR);
    }
}

static VOID A690DpuPlanPp(A690_DPU_CTX *c)
{
    ULONG i;

    for (i = 0; i < 2; i++) {
        ULONG b = DPU_PP_OFF + i * 0x1000u;
        /* QCDX leaves tear/fbc/dsc_mode at 0 for this video-mode panel */
        A690DpuCheckF(c, b + 0x000u, 0u, 0xffffffffu, "dpu.pp%u.tear_check_en", i);
        A690DpuCheckF(c, b + 0x034u, 0u, 0xffffffffu, "dpu.pp%u.fbc_mode", i);
        A690DpuCheckF(c, b + PP_DSC_MODE, 0u, 0xffffffffu, "dpu.pp%u.dsc_mode", i);
    }
}

/*
 * Trigger the CTL flush (and start) for the pipeline built above.
 * Register semantics from dpu_hw_ctl.c::dpu_hw_ctl_trigger_flush_v1().
 * SsppFlush is the CTL_FLUSH mask for the source pipes in use (0 = none yet).
 */
static VOID A690DpuFlush(A690_DPU_CTX *c, ULONG SsppFlush)
{
    ULONG b = DPU_CTL_OFF;
    /* pending_flush_mask: LM0+LM1 (bits 6,7), CTL blanket bit 17,
     * INTF index bit 31, DSC index bit 22, periph index bit 30, plus SSPP bits */
    ULONG pending = SsppFlush | (1u << 6) | (1u << 7) | (1u << 17) |
                    (1u << 22) | (1u << 30) | (1u << 31);

    A690DpuWrite(c->Mdp, b + CTL_INTF_FLUSH, 0x6u);   /* intf1 + intf2 */
    A690DpuWrite(c->Mdp, b + CTL_DSC_FLUSH, 0x3u);    /* dsc0 + dsc1 */
    A690DpuWrite(c->Mdp, b + CTL_PERIPH_FLUSH, 0x6u); /* intf1 + intf2 */
    A690DpuWrite(c->Mdp, b + CTL_FLUSH, pending);
    A690DpuWrite(c->Mdp, b + CTL_START, 0x1u);
    c->Log("dpu flush start", pending, A690DpuRead(c->Mdp, b + CTL_FLUSH));
}

NTSTATUS A690DpuProgram(ULONG Flags, A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *mdp = NULL;
    A690_DPU_CTX ctx;
    A690_DISP_MODE mode;
    BOOLEAN ok;

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    pa.QuadPart = A690_MDP_PA;
    mdp = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_MDP_SIZE,
                                           PAGE_READWRITE | PAGE_NOCACHE);
    if (!mdp) {
        Log("dpu map failed", 0, 0);
        return STATUS_UNSUCCESSFUL;
    }

    RtlZeroMemory(&ctx, sizeof(ctx));
    ctx.Mdp = mdp;
    ctx.Log = Log;
    ctx.Write = (Flags & A690_DPU_PROG_WRITE) != 0;
    ctx.Force = (Flags & A690_DPU_PROG_FORCE) != 0;
    A690DpuGetMode(&mode);

    Log("dpu program", Flags, 0);

    A690DpuPlanTop(&ctx);
    A690DpuPlanCtl(&ctx);
    A690DpuPlanLm(&ctx, &mode);
    A690DpuPlanIntf(&ctx, &mode, 1);
    A690DpuPlanIntf(&ctx, &mode, 2);
    A690DpuPlanDsc(&ctx);
    A690DpuPlanPp(&ctx);
    A690DpuPlanSspp(&ctx, &mode);

    if ((Flags & A690_DPU_PROG_FLUSH) && ctx.Write)
        A690DpuFlush(&ctx, 0u);

    Log("dpu plan result", ctx.Match, (ctx.Differ << 16) | ctx.Written);
    Log("dpu plan bad", ctx.Bad, Flags);

    ok = (ctx.Differ == 0 && ctx.Bad == 0) ||
         (ctx.Write && ctx.Bad == 0);

    MmUnmapIoSpace((PVOID)mdp, A690_MDP_SIZE);
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}


/* ---- SSPP (source pipe) live state dump ---- */

typedef struct _A690_SSPP_REG {
    ULONG Off;
    const char *Name;
} A690_SSPP_REG;

static const A690_SSPP_REG g_A690SsppRegs[] = {
    { 0x000u, "src_size" },
    { 0x008u, "src_xy" },
    { 0x00cu, "out_size" },
    { 0x010u, "out_xy" },
    { 0x014u, "src0_addr" },
    { 0x018u, "src1_addr" },
    { 0x01cu, "src2_addr" },
    { 0x020u, "src3_addr" },
    { 0x024u, "ystride0" },
    { 0x028u, "ystride1" },
    { 0x030u, "src_format" },
    { 0x034u, "unpack_pat" },
    { 0x038u, "src_op_mode" },
    { 0x03cu, "const_color" },
    { 0x044u, "ubwc_static" },
    { 0x048u, "fetch_config" },
    { 0x060u, "danger_lut" },
    { 0x064u, "safe_lut" },
    { 0x068u, "creq_lut" },
    { 0x06cu, "qos_ctrl" },
    { 0x0b4u, "deci_config" },
    { 0x160u, "out_size_rec1" },
    { 0x164u, "out_xy_rec1" },
    { 0x168u, "src_xy_rec1" },
    { 0x16cu, "src_size_rec1" },
    { 0x170u, "multirect_op" },
    { 0x174u, "src_format_rec1" },
    { 0x178u, "unpack_pat_rec1" },
    { 0x17cu, "src_op_mode_rec1" },
    { 0x180u, "const_color_rec1" },
    { 0x1c0u, "ubwc_static_rec1" },
    { 0x330u, "clk_ctrl" },
};

NTSTATUS A690DpuDumpSspp(A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *mdp = NULL;
    ULONG i, k;
    char nm[64];

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    pa.QuadPart = A690_MDP_PA;
    mdp = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_MDP_SIZE,
                                           PAGE_READWRITE | PAGE_NOCACHE);
    if (!mdp) {
        Log("sspp dump map failed", 0, 0);
        return STATUS_UNSUCCESSFUL;
    }

    for (i = 0; i < 8; i++) {
        ULONG b = g_A690SsppBase[i];
        for (k = 0; k < A690_ARRAY_SIZE(g_A690SsppRegs); k++) {
            RtlStringCbPrintfA(nm, sizeof(nm), "sspp%u.%s", i,
                               g_A690SsppRegs[k].Name);
            Log(nm, A690DpuRead(mdp, b + g_A690SsppRegs[k].Off), 0);
        }
    }
    Log("sspp dump done", 1, 0);
    MmUnmapIoSpace((PVOID)mdp, A690_MDP_SIZE);
    return STATUS_SUCCESS;
}


NTSTATUS A690DpuFlushStart(ULONG SsppFlush, A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *mdp = NULL;
    A690_DPU_CTX ctx;

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    pa.QuadPart = A690_MDP_PA;
    mdp = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_MDP_SIZE,
                                           PAGE_READWRITE | PAGE_NOCACHE);
    if (!mdp) {
        Log("dpu flush map failed", 0, 0);
        return STATUS_UNSUCCESSFUL;
    }

    RtlZeroMemory(&ctx, sizeof(ctx));
    ctx.Mdp = mdp;
    ctx.Log = Log;
    ctx.Write = TRUE;
    Log("dpu flush req", SsppFlush, 0);
    A690DpuFlush(&ctx, SsppFlush);
    MmUnmapIoSpace((PVOID)mdp, A690_MDP_SIZE);
    return STATUS_SUCCESS;
}


NTSTATUS A690DpuSolidFill(ULONG Color0, ULONG Color1, A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *mdp = NULL;
    A690_DPU_CTX ctx;
    const ULONG s7 = 0x2a000u; /* DMA3 (sspp7), QCDX's real display pipe */

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    pa.QuadPart = A690_MDP_PA;
    mdp = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_MDP_SIZE,
                                           PAGE_READWRITE | PAGE_NOCACHE);
    if (!mdp) {
        Log("solid map failed", 0, 0);
        return STATUS_UNSUCCESSFUL;
    }

    /*
     * Follow QCDX's real layer graph (dumped live 2026-12-18):
     *   DMA3 (sspp7) multirect RECT0+RECT1, 800x2560 each, RECT1 at x=800,
     *   stage 1 -> CTL_LAYER_EXT2 = 0x00200020, CTL_LAYER = 0x01000000,
     *   fetch_pipe_active = 0x08, LM blend stage1 op = 0x400 / alpha 0xFF0000.
     * All geometry registers must be rewritten here: cold boot leaves DMA3 at
     * reset values, so a format-only patch only produces a tiny lit patch.
     */
    /* RECT0 geometry */
    A690DpuWrite(mdp, s7 + 0x00u, 0x0a000320u); /* src_size  800x2560 */
    A690DpuWrite(mdp, s7 + 0x08u, 0x00000000u); /* src_xy    0 */
    A690DpuWrite(mdp, s7 + 0x0cu, 0x0a000320u); /* out_size  800x2560 */
    A690DpuWrite(mdp, s7 + 0x10u, 0x00000000u); /* out_xy    0 */
    A690DpuWrite(mdp, s7 + 0x14u, 0u);          /* src0 */
    A690DpuWrite(mdp, s7 + 0x18u, 0u);          /* src1 */
    A690DpuWrite(mdp, s7 + 0x1cu, 0u);          /* src2 */
    A690DpuWrite(mdp, s7 + 0x20u, 0u);          /* src3 */
    A690DpuWrite(mdp, s7 + 0x24u, 0u);          /* ystride0 */
    A690DpuWrite(mdp, s7 + 0x28u, 0u);          /* ystride1 */
    /* ABGR8888 linear + SOLID_FILL(bit22): QCDX's 0x800237ff, fetch bits
     * 31:30 cleared, bit22 set -> 0x004237ff */
    A690DpuWrite(mdp, s7 + 0x30u, 0x004237ffu);
    A690DpuWrite(mdp, s7 + 0x34u, 0x03010002u); /* unpack */
    A690DpuWrite(mdp, s7 + 0x38u, 0x80000000u); /* op_mode (no BWC_EN) */
    A690DpuWrite(mdp, s7 + 0x3cu, Color0);      /* const color rect0 */
    A690DpuWrite(mdp, s7 + 0x44u, 0x40000101u); /* ubwc_static (QCDX) */
    A690DpuWrite(mdp, s7 + 0x48u, 0x00000087u); /* fetch_config */
    A690DpuWrite(mdp, s7 + 0x60u, 0x000fffffu); /* danger_lut */
    A690DpuWrite(mdp, s7 + 0x64u, 0x0000fff0u); /* safe_lut */
    A690DpuWrite(mdp, s7 + 0x6cu, 0x00000001u); /* qos_ctrl */

    /* RECT1 (second half) geometry + config */
    A690DpuWrite(mdp, s7 + 0x160u, 0x0a000320u); /* out_size_rec1 */
    A690DpuWrite(mdp, s7 + 0x164u, 0x00000320u); /* out_xy_rec1  x=800 */
    A690DpuWrite(mdp, s7 + 0x168u, 0x00000320u); /* src_xy_rec1  x=800 */
    A690DpuWrite(mdp, s7 + 0x16cu, 0x0a000320u); /* src_size_rec1 */
    A690DpuWrite(mdp, s7 + 0x170u, 0x00000003u); /* multirect RECT0|RECT1 */
    A690DpuWrite(mdp, s7 + 0x174u, 0x004237ffu); /* src_format_rec1 */
    A690DpuWrite(mdp, s7 + 0x178u, 0x03010002u); /* unpack_rec1 */
    A690DpuWrite(mdp, s7 + 0x17cu, 0x80000000u); /* op_mode_rec1 */
    A690DpuWrite(mdp, s7 + 0x180u, Color1);      /* const color rect1 */
    A690DpuWrite(mdp, s7 + 0x1c0u, 0x40000000u); /* ubwc_static_rec1 */

    /* CTL layer graph exactly as QCDX */
    A690DpuWrite(mdp, DPU_CTL_OFF + 0x000u, 0x01000000u);
    A690DpuWrite(mdp, DPU_CTL_OFF + 0x004u, 0x01000000u);
    A690DpuWrite(mdp, DPU_CTL_OFF + 0x070u, 0x00200020u);
    A690DpuWrite(mdp, DPU_CTL_OFF + 0x074u, 0x00200020u);
    A690DpuWrite(mdp, DPU_CTL_OFF + 0x0fcu, 0x00000008u);

    /* LM blend stage1 as QCDX */
    A690DpuWrite(mdp, 0x44000u + 0x20u, 0x00000400u);
    A690DpuWrite(mdp, 0x44000u + 0x24u, 0x00ff0000u);
    A690DpuWrite(mdp, 0x45000u + 0x20u, 0x00000400u);
    A690DpuWrite(mdp, 0x45000u + 0x24u, 0x00ff0000u);

    Log("solid colors(DMA3)", Color0, Color1);

    RtlZeroMemory(&ctx, sizeof(ctx));
    ctx.Mdp = mdp;
    ctx.Log = Log;
    ctx.Write = TRUE;
    A690DpuFlush(&ctx, 1u << 25); /* SSPP_DMA3 flush bit */

    MmUnmapIoSpace((PVOID)mdp, A690_MDP_SIZE);
    return STATUS_SUCCESS;
}


/* ---- memory scan test (SSPP linear fetch + LM MISR checksum) ---- */

static ULONG A690DpuLmMisrRead(volatile UCHAR *mdp, ULONG lmOff,
                               A690_LOG_FN Log, const char *tag)
{
    ULONG ctrl, sig = 0;

    A690DpuWrite(mdp, lmOff + 0x310u, (1u << 10)); /* MISR_CTRL_STATUS_CLEAR */
    A690DpuWrite(mdp, lmOff + 0x310u, 0x1u | (1u << 8) | (1u << 31));
    KeStallExecutionProcessor(60000); /* >2 frames at 60Hz */
    ctrl = A690DpuRead(mdp, lmOff + 0x310u);
    if (ctrl & 0x200u)
        sig = A690DpuRead(mdp, lmOff + 0x314u);
    Log(tag, ctrl, sig);
    return sig;
}

NTSTATUS A690DpuMemScanTest(A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS pa, max;
    volatile UCHAR *mdp = NULL;
    PVOID buf = NULL;
    SIZE_T size;
    ULONG_PTR paVal;
    ULONG x, y;
    ULONG *p;
    ULONG sig0, sig1, sig2;
    A690_DPU_CTX ctx;
    const ULONG s7 = 0x2a000u;

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    size = 1600u * 2560u * 4u;
    max.QuadPart = -1LL;
    buf = MmAllocateContiguousMemory(size, max);
    if (!buf) {
        Log("scan alloc failed", size, 0);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    paVal = MmGetPhysicalAddress(buf).QuadPart;
    Log("scan buf pa", (ULONG_PTR)paVal, (ULONG_PTR)size);

    /* fill left half red / right half blue in ABGR8888 (A:B:G:R word) */
    p = (ULONG *)buf;
    for (y = 0; y < 2560u; y++) {
        for (x = 0; x < 1600u; x++)
            p[y * 1600u + x] = (x < 800u) ? 0xff0000ffu : 0xffff0000u;
    }

    pa.QuadPart = A690_MDP_PA;
    mdp = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_MDP_SIZE,
                                           PAGE_READWRITE | PAGE_NOCACHE);
    if (!mdp) {
        Log("scan map failed", 0, 0);
        MmFreeContiguousMemory(buf);
        return STATUS_UNSUCCESSFUL;
    }

    /* baseline MISR of the current solid-fill image */
    sig0 = A690DpuLmMisrRead(mdp, 0x44000u, Log, "misr lm0 solid");
    A690DpuLmMisrRead(mdp, 0x45000u, Log, "misr lm1 solid");

    /* DMA3 linear fetch from the buffer (geometry as solid fill) */
    A690DpuWrite(mdp, s7 + 0x00u, 0x0a000320u);
    A690DpuWrite(mdp, s7 + 0x08u, 0u);
    A690DpuWrite(mdp, s7 + 0x0cu, 0x0a000320u);
    A690DpuWrite(mdp, s7 + 0x10u, 0u);
    A690DpuWrite(mdp, s7 + 0x14u, (ULONG)paVal); /* src0 rect0 */
    A690DpuWrite(mdp, s7 + 0x18u, (ULONG)paVal); /* src1 rect1 */
    A690DpuWrite(mdp, s7 + 0x1cu, 0u);
    A690DpuWrite(mdp, s7 + 0x20u, 0u);
    A690DpuWrite(mdp, s7 + 0x24u, 0x19001900u); /* ystride0: 6400 both halves */
    A690DpuWrite(mdp, s7 + 0x28u, 0u);           /* ystride1 */
    A690DpuWrite(mdp, s7 + 0x30u, 0x000237ffu);  /* linear ABGR8888 */
    A690DpuWrite(mdp, s7 + 0x34u, 0x03010002u);
    A690DpuWrite(mdp, s7 + 0x38u, 0x80000000u);
    A690DpuWrite(mdp, s7 + 0x160u, 0x0a000320u);
    A690DpuWrite(mdp, s7 + 0x164u, 0x00000320u);
    A690DpuWrite(mdp, s7 + 0x168u, 0x00000320u);
    A690DpuWrite(mdp, s7 + 0x16cu, 0x0a000320u);
    A690DpuWrite(mdp, s7 + 0x170u, 0x00000003u);
    A690DpuWrite(mdp, s7 + 0x174u, 0x000237ffu);
    A690DpuWrite(mdp, s7 + 0x178u, 0x03010002u);
    A690DpuWrite(mdp, s7 + 0x17cu, 0x80000000u);

    RtlZeroMemory(&ctx, sizeof(ctx));
    ctx.Mdp = mdp;
    ctx.Log = Log;
    ctx.Write = TRUE;
    A690DpuFlush(&ctx, 1u << 25);

    KeStallExecutionProcessor(60000);
    sig1 = A690DpuLmMisrRead(mdp, 0x44000u, Log, "misr lm0 scan");
    A690DpuLmMisrRead(mdp, 0x45000u, Log, "misr lm1 scan");
    Log("misr cmp lm0", sig0, sig1);

    /* change buffer content: all green, expect MISR to change */
    for (y = 0; y < 2560u; y++)
        for (x = 0; x < 1600u; x++)
            p[y * 1600u + x] = 0xff00ff00u;
    KeStallExecutionProcessor(60000);
    sig2 = A690DpuLmMisrRead(mdp, 0x44000u, Log, "misr lm0 green");
    Log("misr cmp green", sig1, sig2);

    MmUnmapIoSpace((PVOID)mdp, A690_MDP_SIZE);
    MmFreeContiguousMemory(buf);
    Log("scan test done", 1, 0);
    return STATUS_SUCCESS;
}
