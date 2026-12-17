// A690 DSI controller (DSI 6G v2.5.1) register programming for mdss0.
//
// Derived from mainline Linux:
//   drivers/gpu/drm/msm/dsi/dsi_host.c   dsi_ctrl_enable(), dsi_timing_setup(),
//                                        dsi_update_dsc_timing()
//   drivers/gpu/drm/msm/registers/display/dsi.xml  (bit fields)
// All offsets below are the DSI6G shifted offsets (xml offset + 4).
//
// Live QCDX state (test machine, 2026-12-17, display on) confirmed every
// formula in dsi_timing_setup() for the split/DSC/widebus mode.

#include <ntddk.h>
#include <ntstrsafe.h>
#include <stdarg.h>

#include "a690_dsi.h"

#define A690_DSI_TAG 'S69A'

#define A690_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/* DSI6G v2.x registers (xml offset + 4) */
#define DSI_6G_HW_VERSION       0x000u
#define DSI_CTRL                0x004u
#define DSI_VID_CFG0            0x010u
#define DSI_VID_CFG1            0x020u
#define DSI_ACTIVE_H            0x024u
#define DSI_ACTIVE_V            0x028u
#define DSI_TOTAL               0x02cu
#define DSI_ACTIVE_HSYNC        0x030u
#define DSI_ACTIVE_VSYNC_HPOS   0x034u
#define DSI_ACTIVE_VSYNC_VPOS   0x038u
#define DSI_CMD_DMA_CTRL        0x03cu
#define DSI_CMD_CFG0            0x040u
#define DSI_CMD_CFG1            0x044u
#define DSI_TRIG_CTRL           0x084u
#define DSI_LANE_STATUS         0x0a8u
#define DSI_LANE_CTRL           0x0acu
#define DSI_LANE_SWAP_CTRL      0x0b0u
#define DSI_CLKOUT_TIMING_CTRL  0x0c4u
#define DSI_EOT_PACKET_CTRL     0x0ccu
#define DSI_ERR_INT_MASK0       0x10cu
#define DSI_INTR_CTRL           0x110u
#define DSI_RESET               0x118u
#define DSI_CLK_CTRL            0x11cu
#define DSI_CLK_STATUS          0x120u
#define DSI_PHY_RESET           0x12cu
#define DSI_T_CLK_PRE_EXTEND    0x180u
#define DSI_CMD_MODE_MDP_CTRL2  0x1b8u
#define DSI_VERSION             0x1f4u
#define DSI_VIDEO_COMPRESSION   0x2a0u

/* CTRL bits */
#define DSI_CTRL_ENABLE         (1u << 0)
#define DSI_CTRL_VID_MODE_EN    (1u << 1)
#define DSI_CTRL_CMD_MODE_EN    (1u << 2)
#define DSI_CTRL_LANE0          (1u << 4)
#define DSI_CTRL_CLK_EN         (1u << 8)

/* VID_CFG0 bits */
#define DSI_VID_CFG0_DST_RGB888         (3u << 4)
#define DSI_VID_CFG0_TRAFFIC_SYNC_EVENT (1u << 8)
#define DSI_VID_CFG0_BLLP_POWER_STOP    (1u << 12)
#define DSI_VID_CFG0_EOF_BLLP_STOP      (1u << 15)
#define DSI_VID_CFG0_DATABUS_WIDEN      (1u << 25)

/* CLK_CTRL: AHBS_HCLK | AHBM_SCLK | PCLK | DSICLK | BYTECLK | ESCCLK */
#define DSI_CLK_CTRL_ALL        0x3fu

/* VIDEO_COMPRESSION_MODE_CTRL */
#define DSI_VID_COMP_EN         1u
#define DSI_VID_COMP_DATATYPE_COMPRESSED_PIXEL_STREAM 0x0bu

/* mainline dsi_ctrl_enable() writes 0x13ff3fe0; QCDX leaves 0x6ffffbff */
#define DSI_ERR_INT_MASK0_OBSERVED 0x6ffffbffu

/*
 * Per-interface stream timing (DSC-compressed, split half panel).
 * DRM mode convention: hsync_start = hdisplay + hfp, hsync_end = hsync_start
 * + hspw, htotal = hsync_end + hbp (same for vertical).
 */
typedef struct _A690_DSI_MODE {
    ULONG HDisplay;   /* 267 */
    ULONG HFP;        /* 60 */
    ULONG HSW;        /* 40 */
    ULONG HBP;        /* 40 */
    ULONG VDisplay;   /* 2560 */
    ULONG VFP;        /* 2890 */
    ULONG VSW;        /* 4 */
    ULONG VBP;        /* 18 */
    ULONG BytesPerLine; /* 800 = slice_chunk_size * slice_count */
} A690_DSI_MODE;

static VOID A690DsiGetMode(A690_DSI_MODE *m)
{
    RtlZeroMemory(m, sizeof(*m));
    m->HDisplay = 267u;
    m->HFP = 60u;
    m->HSW = 40u;
    m->HBP = 40u;
    m->VDisplay = 2560u;
    m->VFP = 2890u;
    m->VSW = 4u;
    m->VBP = 18u;
    m->BytesPerLine = 800u;
}

typedef struct _A690_DSI_CTX {
    volatile UCHAR *Dsi;
    A690_LOG_FN Log;
    BOOLEAN Write;
    BOOLEAN Force;
    ULONG Match;
    ULONG Differ;
    ULONG Written;
    ULONG Bad;
} A690_DSI_CTX;

static ULONG A690DsiRead(volatile UCHAR *base, ULONG off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(base + off));
}

static VOID A690DsiWrite(volatile UCHAR *base, ULONG off, ULONG val)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(base + off), val);
}

static VOID A690DsiCheck(A690_DSI_CTX *c, const char *name, ULONG off,
                         ULONG want, ULONG mask)
{
    ULONG cur = A690DsiRead(c->Dsi, off);
    ULONG nv;

    if ((cur & mask) == (want & mask)) {
        c->Match++;
        c->Log(name, cur, want);
        if (!(c->Write && c->Force))
            return;
    } else {
        c->Differ++;
        c->Log(name, cur, want);
        if (!c->Write)
            return;
    }
    nv = (cur & ~mask) | (want & mask);
    A690DsiWrite(c->Dsi, off, nv);
    c->Written++;
    cur = A690DsiRead(c->Dsi, off);
    if ((cur & mask) == (want & mask)) {
        c->Log("dsi wr ok", cur, off);
    } else {
        c->Bad++;
        c->Log("dsi wr bad", cur, want);
    }
}

static VOID A690DsiCheckF(A690_DSI_CTX *c, ULONG off, ULONG want, ULONG mask,
                          const char *fmt, ...)
{
    char nm[64];
    va_list args;

    va_start(args, fmt);
    RtlStringCbVPrintfA(nm, sizeof(nm), fmt, args);
    va_end(args);
    A690DsiCheck(c, nm, off, want, mask);
}

static VOID A690DsiInfo(A690_DSI_CTX *c, const char *name, ULONG off)
{
    c->Log(name, A690DsiRead(c->Dsi, off), 0);
}

static VOID A690DsiPlanOne(A690_DSI_CTX *c, ULONG idx, const A690_DSI_MODE *m)
{
    ULONG htotal = m->HDisplay + m->HFP + m->HSW + m->HBP;
    ULONG vtotal = m->VDisplay + m->VFP + m->VSW + m->VBP;
    ULONG hsync_start = m->HDisplay + m->HFP;
    ULONG vsync_start = m->VDisplay + m->VFP;
    ULONG ha_start = htotal - hsync_start;   /* hsw + hbp */
    ULONG ha_end = ha_start + m->HDisplay;
    ULONG va_start = vtotal - vsync_start;   /* vsw + vbp */
    ULONG va_end = va_start + m->VDisplay;
    ULONG hs_end = m->HSW;
    ULONG vs_end = m->VSW;
    ULONG ctrl, vid_cfg0, vid_comp;
    ULONG pkt_per_line, eol_byte_num, bytes_per_pkt;

    /* CTRL: ENABLE | VID_MODE_EN | CMD_MODE_EN | LANE0..3 | CLK_EN = 0x1f7 */
    ctrl = DSI_CTRL_ENABLE | DSI_CTRL_VID_MODE_EN | DSI_CTRL_CMD_MODE_EN |
           (0xfu << 4) | DSI_CTRL_CLK_EN;

    /* VID_CFG0: RGB888, non-burst sync event, BLLP/EOF power stop, wide bus */
    vid_cfg0 = DSI_VID_CFG0_DST_RGB888 | DSI_VID_CFG0_TRAFFIC_SYNC_EVENT |
               DSI_VID_CFG0_BLLP_POWER_STOP | DSI_VID_CFG0_EOF_BLLP_STOP |
               DSI_VID_CFG0_DATABUS_WIDEN;

    /* VIDEO_COMPRESSION_MODE_CTRL: single slice per interface (slice_count=1,
     * slice_per_pkt=1) -> pkt_per_line=1 -> field 0; eol = 800 % 3 = 2 */
    pkt_per_line = 1;
    eol_byte_num = m->BytesPerLine % 3u;
    bytes_per_pkt = m->BytesPerLine;
    vid_comp = (bytes_per_pkt << 16) |
               (DSI_VID_COMP_DATATYPE_COMPRESSED_PIXEL_STREAM << 8) |
               ((pkt_per_line >> 1) << 6) |
               (eol_byte_num << 4) |
               DSI_VID_COMP_EN;

    A690DsiCheckF(c, DSI_CTRL, ctrl, 0xffffffffu, "dsi%u.ctrl", idx);
    A690DsiCheckF(c, DSI_VID_CFG0, vid_cfg0, 0xffffffffu,
                  "dsi%u.vid_cfg0", idx);
    A690DsiCheckF(c, DSI_VID_CFG1, 0u, 0xffffffffu, "dsi%u.vid_cfg1", idx);
    A690DsiCheckF(c, DSI_ACTIVE_H, (ha_end << 16) | ha_start, 0xffffffffu,
                  "dsi%u.active_h", idx);
    A690DsiCheckF(c, DSI_ACTIVE_V, (va_end << 16) | va_start, 0xffffffffu,
                  "dsi%u.active_v", idx);
    A690DsiCheckF(c, DSI_TOTAL, ((vtotal - 1u) << 16) | (htotal - 1u),
                  0xffffffffu, "dsi%u.total", idx);
    A690DsiCheckF(c, DSI_ACTIVE_HSYNC, (hs_end << 16) | 0u, 0xffffffffu,
                  "dsi%u.hsync", idx);
    A690DsiCheckF(c, DSI_ACTIVE_VSYNC_HPOS, 0u, 0xffffffffu,
                  "dsi%u.vsync_hpos", idx);
    A690DsiCheckF(c, DSI_ACTIVE_VSYNC_VPOS, (vs_end << 16) | 0u, 0xffffffffu,
                  "dsi%u.vsync_vpos", idx);
    A690DsiCheckF(c, DSI_LANE_CTRL, 0u, 0xffffffffu, "dsi%u.lane_ctrl", idx);
    A690DsiCheckF(c, DSI_LANE_SWAP_CTRL, 0u, 0xffffffffu,
                  "dsi%u.lane_swap", idx);
    A690DsiCheckF(c, DSI_CLK_CTRL, DSI_CLK_CTRL_ALL, 0xffffffffu,
                  "dsi%u.clk_ctrl", idx);
    A690DsiCheckF(c, DSI_CLKOUT_TIMING_CTRL, 0u, 0xffffffffu,
                  "dsi%u.clkout_timing", idx);
    A690DsiCheckF(c, DSI_EOT_PACKET_CTRL, 1u, 0xffffffffu,
                  "dsi%u.eot_packet_ctrl", idx);
    A690DsiCheckF(c, DSI_ERR_INT_MASK0, DSI_ERR_INT_MASK0_OBSERVED,
                  0xffffffffu, "dsi%u.err_int_mask0", idx);
    A690DsiCheckF(c, DSI_CMD_CFG0, 0x00100008u, 0xffffffffu,
                  "dsi%u.cmd_cfg0", idx);
    A690DsiCheckF(c, DSI_CMD_CFG1, 0x00013c2cu, 0xffffffffu,
                  "dsi%u.cmd_cfg1", idx);
    A690DsiCheckF(c, DSI_CMD_MODE_MDP_CTRL2, 0x00110006u, 0xffffffffu,
                  "dsi%u.cmd_mdp_ctrl2", idx);
    A690DsiCheckF(c, DSI_RESET, 0u, 0xffffffffu, "dsi%u.reset", idx);
    A690DsiCheckF(c, DSI_PHY_RESET, 0u, 0xffffffffu, "dsi%u.phy_reset", idx);
    A690DsiCheckF(c, DSI_VIDEO_COMPRESSION, vid_comp, 0xffffffffu,
                  "dsi%u.vid_comp", idx);

    /* dynamic/runtime state: not part of the static plan */
    A690DsiInfo(c, idx ? "dsi1.trig_ctrl(dyn)" : "dsi0.trig_ctrl(dyn)",
                DSI_TRIG_CTRL);
    A690DsiInfo(c, idx ? "dsi1.cmd_dma_ctrl(dyn)" : "dsi0.cmd_dma_ctrl(dyn)",
                DSI_CMD_DMA_CTRL);
    A690DsiInfo(c, idx ? "dsi1.intr_ctrl(dyn)" : "dsi0.intr_ctrl(dyn)",
                DSI_INTR_CTRL);
    A690DsiInfo(c, idx ? "dsi1.clk_status(dyn)" : "dsi0.clk_status(dyn)",
                DSI_CLK_STATUS);
    A690DsiInfo(c, idx ? "dsi1.lane_status(dyn)" : "dsi0.lane_status(dyn)",
                DSI_LANE_STATUS);
    A690DsiInfo(c, idx ? "dsi1.version" : "dsi0.version", DSI_VERSION);
    A690DsiInfo(c, idx ? "dsi1.6g_hw_version" : "dsi0.6g_hw_version",
                DSI_6G_HW_VERSION);
    A690DsiInfo(c, idx ? "dsi1.t_clk_pre_ext" : "dsi0.t_clk_pre_ext",
                DSI_T_CLK_PRE_EXTEND);
}

NTSTATUS A690DsiProgram(ULONG Flags, A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *dsi0 = NULL, *dsi1 = NULL;
    A690_DSI_CTX ctx;
    A690_DSI_MODE mode;
    BOOLEAN ok;

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    pa.QuadPart = A690_DSI0_PA;
    dsi0 = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_DSI_SIZE,
                                            PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = A690_DSI1_PA;
    dsi1 = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_DSI_SIZE,
                                            PAGE_READWRITE | PAGE_NOCACHE);
    if (!dsi0 || !dsi1) {
        Log("dsi map failed", (ULONG_PTR)(dsi0 != NULL),
            (ULONG_PTR)(dsi1 != NULL));
        ok = FALSE;
        goto out;
    }

    A690DsiGetMode(&mode);
    RtlZeroMemory(&ctx, sizeof(ctx));
    ctx.Log = Log;
    ctx.Write = (Flags & A690_DSI_PROG_WRITE) != 0;
    ctx.Force = (Flags & A690_DSI_PROG_FORCE) != 0;

    Log("dsi program", Flags, 0);

    ctx.Dsi = dsi0;
    A690DsiPlanOne(&ctx, 0, &mode);

    ctx.Dsi = dsi1;
    A690DsiPlanOne(&ctx, 1, &mode);

    Log("dsi plan result", ctx.Match, (ctx.Differ << 16) | ctx.Written);
    Log("dsi plan bad", ctx.Bad, Flags);

    ok = (ctx.Differ == 0 && ctx.Bad == 0) ||
         (ctx.Write && ctx.Bad == 0);

out:
    if (dsi1)
        MmUnmapIoSpace((PVOID)dsi1, A690_DSI_SIZE);
    if (dsi0)
        MmUnmapIoSpace((PVOID)dsi0, A690_DSI_SIZE);
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}


/* ---------------- DSI PHY (5nm, 7nm-style blocks) live dump ---------------- */
/* PHY bases (sc8280xp.dtsi): phy 0xAE94400/0xAE96400 (+0x400 from DSI),
 * lane array 0xAE94600/0xAE96600 (+0x600), PLL 0xAE94900/0xAE96900 (+0x900).
 * Lane array: 5 lanes, stride 0x80 (dsi_phy_7nm.xml: LN array offset 0). */

typedef struct _A690_PHY_REG {
    ULONG Off;
    const char *Name;
} A690_PHY_REG;

static const A690_PHY_REG g_A690PhyCmnRegs[] = {
    { 0x000u, "rev_id0" }, { 0x004u, "rev_id1" }, { 0x008u, "rev_id2" },
    { 0x00cu, "rev_id3" }, { 0x010u, "clk_cfg0" }, { 0x014u, "clk_cfg1" },
    { 0x018u, "glbl_ctrl" }, { 0x01cu, "rbuf_ctrl" }, { 0x020u, "vreg_ctrl_0" },
    { 0x024u, "ctrl_0" }, { 0x028u, "ctrl_1" }, { 0x02cu, "ctrl_2" },
    { 0x030u, "ctrl_3" }, { 0x034u, "lane_cfg0" }, { 0x038u, "lane_cfg1" },
    { 0x03cu, "pll_cntrl" }, { 0x040u, "dphy_sot" },
    { 0x0a0u, "lane_ctrl0" }, { 0x0a4u, "lane_ctrl1" },
    { 0x0a8u, "lane_ctrl2" }, { 0x0acu, "lane_ctrl3" },
    { 0x0b0u, "lane_ctrl4" },
    { 0x0b4u, "timing_0" }, { 0x0b8u, "timing_1" }, { 0x0bcu, "timing_2" },
    { 0x0c0u, "timing_3" }, { 0x0c4u, "timing_4" }, { 0x0c8u, "timing_5" },
    { 0x0ccu, "timing_6" }, { 0x0d0u, "timing_7" }, { 0x0d4u, "timing_8" },
    { 0x0d8u, "timing_9" }, { 0x0dcu, "timing_10" }, { 0x0e0u, "timing_11" },
    { 0x0e4u, "timing_12" }, { 0x0e8u, "timing_13" },
    { 0x0ecu, "hstx_str_0" }, { 0x0f0u, "hstx_str_1" },
    { 0x0f4u, "rescode_top" }, { 0x0f8u, "rescode_bot" },
    { 0x0fcu, "rescode_mid" }, { 0x100u, "lptx_str" },
    { 0x104u, "pemph_0" }, { 0x108u, "pemph_1" }, { 0x10cu, "str_swi_sel" },
    { 0x110u, "vreg_ctrl_1" }, { 0x114u, "ctrl_4" }, { 0x128u, "spare4" },
    { 0x140u, "phy_status" }, { 0x148u, "lane_status0" },
    { 0x14cu, "lane_status1" }, { 0x1acu, "spare10" }, { 0x1b0u, "ctrl_5" },
};

static const A690_PHY_REG g_A690PhyLaneRegs[] = {
    { 0x00u, "cfg0" }, { 0x04u, "cfg1" }, { 0x08u, "cfg2" },
    { 0x0cu, "test_datapath" }, { 0x10u, "pin_swap" },
    { 0x14u, "lprx_ctrl" }, { 0x18u, "tx_dctrl" },
};

static const A690_PHY_REG g_A690PhyPllRegs[] = {
    { 0x000u, "analog_ctrl_one" }, { 0x004u, "analog_ctrl_two" },
    { 0x008u, "int_loop_settings" }, { 0x00cu, "int_loop_settings_two" },
    { 0x010u, "analog_ctrl_three" }, { 0x014u, "analog_ctrl_four" },
    { 0x018u, "analog_ctrl_five" }, { 0x01cu, "int_loop_ctrl" },
    { 0x020u, "dsm_divider" }, { 0x024u, "feedback_divider" },
    { 0x028u, "system_muxes" }, { 0x02cu, "freq_update_overrides" },
    { 0x030u, "cmode" }, { 0x034u, "psm_ctrl" }, { 0x038u, "rsm_ctrl" },
    { 0x03cu, "vco_tune_map" }, { 0x040u, "pll_cntrl" },
    { 0x044u, "calibration_settings" }, { 0x050u, "band_sel_cal_settings" },
    { 0x054u, "band_sel_min" }, { 0x058u, "band_sel_max" },
    { 0x068u, "band_sel_cal_settings_three" }, { 0x090u, "pfilt" },
    { 0x094u, "ifilt" }, { 0x098u, "pll_gain" }, { 0x0a4u, "lockdet" },
    { 0x0a8u, "outdiv" }, { 0x0acu, "fastlock_control" },
    { 0x0b8u, "core_override" }, { 0x0bcu, "core_input_override" },
    { 0x0c0u, "rate_change" }, { 0x0c4u, "pll_digital_timers" },
    { 0x0c8u, "pll_digital_timers_two" }, { 0x0ccu, "decimal_div_start" },
    { 0x0dcu, "dec_frac_muxes" }, { 0x0e0u, "decimal_div_start_1" },
    { 0x0e4u, "frac_div_start_low_1" }, { 0x0e8u, "frac_div_start_mid_1" },
    { 0x0ecu, "frac_div_start_high_1" }, { 0x100u, "mash_control" },
    { 0x150u, "ssc_control" }, { 0x154u, "pll_outdiv_rate" },
    { 0x158u, "pll_lockdet_rate_1" }, { 0x15cu, "pll_lockdet_rate_2" },
    { 0x160u, "pll_prop_gain_rate_1" }, { 0x164u, "pll_prop_gain_rate_2" },
    { 0x168u, "pll_band_sel_rate_1" }, { 0x16cu, "pll_band_sel_rate_2" },
    { 0x170u, "pll_int_gain_ifilt_band_1" },
    { 0x174u, "pll_int_gain_ifilt_band_2" },
    { 0x178u, "pll_fl_int_gain_pfilt_band_1" },
    { 0x17cu, "pll_fl_int_gain_pfilt_band_2" },
    { 0x180u, "pll_fastlock_en_band" }, { 0x190u, "pll_lock_override" },
    { 0x194u, "pll_lock_delay" }, { 0x19cu, "clock_inverters" },
    { 0x1a4u, "bias_control_1" }, { 0x1a8u, "bias_control_2" },
    { 0x1b0u, "common_status_one" }, { 0x1b4u, "common_status_two" },
    { 0x1b8u, "band_sel_cal" }, { 0x1d0u, "pll_misc_config" },
    { 0x1d4u, "fll_config" },
};

NTSTATUS A690DsiDumpPhy(A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *dsi0 = NULL, *dsi1 = NULL;
    volatile UCHAR *base[2];
    ULONG inst, k, i;
    char nm[64];

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    pa.QuadPart = A690_DSI0_PA;
    dsi0 = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_DSI_SIZE,
                                            PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = A690_DSI1_PA;
    dsi1 = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_DSI_SIZE,
                                            PAGE_READWRITE | PAGE_NOCACHE);
    if (!dsi0 || !dsi1) {
        Log("phy dump map failed", (ULONG_PTR)(dsi0 != NULL),
            (ULONG_PTR)(dsi1 != NULL));
        goto out;
    }
    base[0] = dsi0;
    base[1] = dsi1;

    for (inst = 0; inst < 2; inst++) {
        volatile UCHAR *b = base[inst];

        for (k = 0; k < A690_ARRAY_SIZE(g_A690PhyCmnRegs); k++) {
            RtlStringCbPrintfA(nm, sizeof(nm), "phy%u.%s", inst,
                               g_A690PhyCmnRegs[k].Name);
            Log(nm, A690DsiRead(b, 0x400u + g_A690PhyCmnRegs[k].Off), 0);
        }
        for (i = 0; i < 5; i++) {
            for (k = 0; k < A690_ARRAY_SIZE(g_A690PhyLaneRegs); k++) {
                RtlStringCbPrintfA(nm, sizeof(nm), "phy%u.lane%u.%s", inst,
                                   i, g_A690PhyLaneRegs[k].Name);
                Log(nm, A690DsiRead(b, 0x600u + i * 0x80u +
                                        g_A690PhyLaneRegs[k].Off), 0);
            }
        }
        for (k = 0; k < A690_ARRAY_SIZE(g_A690PhyPllRegs); k++) {
            RtlStringCbPrintfA(nm, sizeof(nm), "phy%u.pll.%s", inst,
                               g_A690PhyPllRegs[k].Name);
            Log(nm, A690DsiRead(b, 0x900u + g_A690PhyPllRegs[k].Off), 0);
        }
    }
    Log("phy dump done", 1, 0);

out:
    if (dsi1)
        MmUnmapIoSpace((PVOID)dsi1, A690_DSI_SIZE);
    if (dsi0)
        MmUnmapIoSpace((PVOID)dsi0, A690_DSI_SIZE);
    return STATUS_SUCCESS;
}


/* ---------------- DSI PHY (5nm) plan for the live 60Hz mode ---------------- */
/*
 * Observed QCDX state (2026-12-17/18):
 *   PLL0 vco = 801.75 MHz (dec=20, frac=0x38402 at 19.2 MHz ref)
 *   -> bit_clk = vco / outdiv(1) / bit_clk_div(1) = 801.75 MHz
 *   -> pclk = pclk_mux(by-2 bit clk) / pix_clk_div(3) = 133.625 MHz
 *   -> 407 * 5472 * 60 Hz = 133.62 MHz : QCDX runs the panel at 60Hz, not 120.
 * PHY1 is the bonded slave: clk_cfg1 BITCLK_SEL=1 (external PLL) and its own
 * PLL is not started. qregisters differ from mainline v4.2 quirk in a few
 * values (vreg_ctrl_0 0x52, rescode 0x03/0x3c, tx_dctrl lane3) -> the plan
 * uses the values read back live.
 */

typedef struct _A690_PHY_VAL {
    ULONG Off;
    ULONG Val;
    const char *Name;
} A690_PHY_VAL;

/* CMN block offsets relative to the PHY base (+0x400 from DSI base) */
#define PHY_CMN_CLK_CFG0      0x010u
#define PHY_CMN_CLK_CFG1      0x014u
#define PHY_CMN_GLBL_CTRL     0x018u
#define PHY_CMN_RBUF_CTRL     0x01cu
#define PHY_CMN_VREG_CTRL_0   0x020u
#define PHY_CMN_CTRL_0        0x024u
#define PHY_CMN_CTRL_1        0x028u
#define PHY_CMN_CTRL_2        0x02cu
#define PHY_CMN_CTRL_3        0x030u
#define PHY_CMN_LANE_CFG0     0x034u
#define PHY_CMN_LANE_CFG1     0x038u
#define PHY_CMN_PLL_CNTRL     0x03cu
#define PHY_CMN_DPHY_SOT      0x040u
#define PHY_CMN_LANE_CTRL0    0x0a0u
#define PHY_CMN_TIMING_0      0x0b4u
#define PHY_CMN_HSTX_STR_0    0x0ecu
#define PHY_CMN_HSTX_STR_1    0x0f0u
#define PHY_CMN_RESCODE_TOP   0x0f4u
#define PHY_CMN_RESCODE_BOT   0x0f8u
#define PHY_CMN_RESCODE_MID   0x0fcu
#define PHY_CMN_LPTX_STR      0x100u
#define PHY_CMN_PEMPH_0       0x104u
#define PHY_CMN_PEMPH_1       0x108u
#define PHY_CMN_STR_SWI_SEL   0x10cu
#define PHY_CMN_VREG_CTRL_1   0x110u
#define PHY_CMN_CTRL_4        0x114u
#define PHY_CMN_SPARE10       0x1acu
#define PHY_CMN_CTRL_5        0x1b0u

#define PHY_LANE_BASE         0x600u
#define PHY_LANE_STRIDE       0x80u
#define PHY_PLL_BASE          0x900u

static VOID A690PhyCheckF(A690_DSI_CTX *c, ULONG off, ULONG want, ULONG mask,
                          const char *fmt, ...)
{
    char nm[64];
    va_list args;

    va_start(args, fmt);
    RtlStringCbVPrintfA(nm, sizeof(nm), fmt, args);
    va_end(args);
    A690DsiCheck(c, nm, off, want, mask);
}

static VOID A690PhyInfoF(A690_DSI_CTX *c, ULONG off, const char *fmt, ...)
{
    char nm[64];
    va_list args;

    va_start(args, fmt);
    RtlStringCbVPrintfA(nm, sizeof(nm), fmt, args);
    va_end(args);
    A690DsiInfo(c, nm, off);
}

/* CMN plan shared by PHY0 and PHY1 (timing: 60Hz mode, bit_clk 801.75 MHz) */
static const A690_PHY_VAL g_A690PhyCmnPlan[] = {
    { PHY_CMN_CLK_CFG0, 0x31u, "clk_cfg0" },
    { PHY_CMN_GLBL_CTRL, 0x00u, "glbl_ctrl" },
    { PHY_CMN_RBUF_CTRL, 0x01u, "rbuf_ctrl" },
    { PHY_CMN_VREG_CTRL_0, 0x52u, "vreg_ctrl_0" },
    { PHY_CMN_CTRL_0, 0x7fu, "ctrl_0" },
    { PHY_CMN_CTRL_1, 0x00u, "ctrl_1" },
    { PHY_CMN_CTRL_2, 0x40u, "ctrl_2" },
    { PHY_CMN_CTRL_3, 0x04u, "ctrl_3" },
    { PHY_CMN_LANE_CFG0, 0x21u, "lane_cfg0" },
    { PHY_CMN_LANE_CFG1, 0x84u, "lane_cfg1" },
    { PHY_CMN_DPHY_SOT, 0xb8u, "dphy_sot" },
    { PHY_CMN_LANE_CTRL0, 0x1fu, "lane_ctrl0" },
    { PHY_CMN_TIMING_0, 0x00u, "timing_0" },
    { PHY_CMN_TIMING_0 + 0x04u, 0x1cu, "timing_1" },  /* clk_zero */
    { PHY_CMN_TIMING_0 + 0x08u, 0x07u, "timing_2" },  /* clk_prepare */
    { PHY_CMN_TIMING_0 + 0x0cu, 0x07u, "timing_3" },  /* clk_trail */
    { PHY_CMN_TIMING_0 + 0x10u, 0x17u, "timing_4" },  /* hs_exit */
    { PHY_CMN_TIMING_0 + 0x14u, 0x21u, "timing_5" },  /* hs_zero */
    { PHY_CMN_TIMING_0 + 0x18u, 0x07u, "timing_6" },  /* hs_prepare */
    { PHY_CMN_TIMING_0 + 0x1cu, 0x07u, "timing_7" },  /* hs_trail */
    { PHY_CMN_TIMING_0 + 0x20u, 0x08u, "timing_8" },  /* hs_rqst */
    { PHY_CMN_TIMING_0 + 0x24u, 0x02u, "timing_9" },
    { PHY_CMN_TIMING_0 + 0x28u, 0x04u, "timing_10" },
    { PHY_CMN_TIMING_0 + 0x2cu, 0x00u, "timing_11" },
    { PHY_CMN_TIMING_0 + 0x30u, 0x18u, "timing_12" }, /* clk_pre */
    { PHY_CMN_TIMING_0 + 0x34u, 0x0cu, "timing_13" }, /* clk_post */
    { PHY_CMN_HSTX_STR_0, 0x88u, "hstx_str_0" },
    { PHY_CMN_HSTX_STR_1, 0x00u, "hstx_str_1" },
    { PHY_CMN_RESCODE_TOP, 0x03u, "rescode_top" },
    { PHY_CMN_RESCODE_BOT, 0x3cu, "rescode_bot" },
    { PHY_CMN_RESCODE_MID, 0x00u, "rescode_mid" },
    { PHY_CMN_LPTX_STR, 0x55u, "lptx_str" },
    { PHY_CMN_PEMPH_0, 0x00u, "pemph_0" },
    { PHY_CMN_PEMPH_1, 0x00u, "pemph_1" },
    { PHY_CMN_STR_SWI_SEL, 0x00u, "str_swi_sel" },
    { PHY_CMN_VREG_CTRL_1, 0x5cu, "vreg_ctrl_1" },
    { PHY_CMN_CTRL_4, 0x04u, "ctrl_4" },
    { PHY_CMN_SPARE10, 0x00u, "spare10" },
    { PHY_CMN_CTRL_5, 0x01u, "ctrl_5" },
};

/* PLL plan (PHY0 only; 801.75 MHz VCO as programmed by QCDX) */
static const A690_PHY_VAL g_A690PhyPllPlan[] = {
    { 0x004u, 0x03u, "analog_ctrl_two" },
    { 0x008u, 0x3fu, "int_loop_settings" },
    { 0x018u, 0x01u, "analog_ctrl_five" },
    { 0x01cu, 0x80u, "int_loop_ctrl" },
    { 0x020u, 0x00u, "dsm_divider" },
    { 0x024u, 0x4eu, "feedback_divider" },
    { 0x028u, 0xc0u, "system_muxes" },
    { 0x02cu, 0x00u, "freq_update_overrides" },
    { 0x030u, 0x10u, "cmode" },
    { 0x034u, 0x20u, "psm_ctrl" },
    { 0x038u, 0x10u, "rsm_ctrl" },
    { 0x03cu, 0x02u, "vco_tune_map" },
    { 0x040u, 0x1cu, "pll_cntrl" },
    { 0x044u, 0x40u, "calibration_settings" },
    { 0x050u, 0x20u, "band_sel_cal_settings" },
    { 0x058u, 0xffu, "band_sel_max" },
    { 0x068u, 0xbau, "band_sel_cal_settings_three" },
    { 0x090u, 0x2fu, "pfilt" },
    { 0x094u, 0x3fu, "ifilt" },
    { 0x0a4u, 0x40u, "lockdet" },
    { 0x0a8u, 0x00u, "outdiv" },
    { 0x0acu, 0x3fu, "fastlock_control" },
    { 0x0b8u, 0x00u, "core_override" },
    { 0x0bcu, 0x12u, "core_input_override" },
    { 0x0c4u, 0x08u, "pll_digital_timers" },
    { 0x0c8u, 0x08u, "pll_digital_timers_two" },
    { 0x0ccu, 0x41u, "decimal_div_start" },
    { 0x0e0u, 0x14u, "decimal_div_start_1" },   /* dec = 20 */
    { 0x0e4u, 0x02u, "frac_div_start_low_1" },
    { 0x0e8u, 0x84u, "frac_div_start_mid_1" },
    { 0x0ecu, 0x03u, "frac_div_start_high_1" },  /* frac = 0x38402 */
    { 0x100u, 0x03u, "mash_control" },
    { 0x150u, 0x00u, "ssc_control" },
    { 0x158u, 0x30u, "pll_lockdet_rate_1" },
    { 0x160u, 0x0au, "pll_prop_gain_rate_1" },
    { 0x168u, 0xc0u, "pll_band_sel_rate_1" },
    { 0x170u, 0x82u, "pll_int_gain_ifilt_band_1" },
    { 0x178u, 0x4cu, "pll_fl_int_gain_pfilt_band_1" },
    { 0x190u, 0x80u, "pll_lock_override" },
    { 0x194u, 0x01u, "pll_lock_delay" },
    { 0x19cu, 0x00u, "clock_inverters" },
    { 0x1a4u, 0x40u, "bias_control_1" },
    { 0x1a8u, 0x20u, "bias_control_2" },
    { 0x1b0u, 0x51u, "common_status_one" }, /* read-only status in live? skip? */
};

static VOID A690DsiPhyPlanOne(A690_DSI_CTX *c, ULONG inst, volatile UCHAR *base)
{
    ULONG k, i;

    c->Dsi = base; /* A690DsiCheck reads c->Dsi + off; use absolute offsets */

    for (k = 0; k < A690_ARRAY_SIZE(g_A690PhyCmnPlan); k++) {
        A690PhyCheckF(c, 0x400u + g_A690PhyCmnPlan[k].Off,
                      g_A690PhyCmnPlan[k].Val, 0xffffffffu,
                      "phy%u.%s", inst, g_A690PhyCmnPlan[k].Name);
    }
    /* per-instance CMN: clk_cfg1 (PHY1 slave: BITCLK_SEL=1) and pll_cntrl */
    A690PhyCheckF(c, 0x400u + PHY_CMN_CLK_CFG1, inst ? 0x37u : 0x31u,
                  0xffffffffu, "phy%u.clk_cfg1", inst);
    A690PhyCheckF(c, 0x400u + PHY_CMN_PLL_CNTRL, inst ? 0x00u : 0x01u,
                  0xffffffffu, "phy%u.pll_cntrl", inst);

    /* lanes: 5 x 0x80 stride */
    for (i = 0; i < 5; i++) {
        ULONG lb = 0x600u + i * 0x80u;
        ULONG tx = 0x40u;
        if (inst == 0 && i == 3)
            tx = 0x44u;
        if (i == 4)
            tx = 0x41u;
        A690PhyCheckF(c, lb + 0x00u, 0u, 0xffffffffu, "phy%u.lane%u.cfg0", inst, i);
        A690PhyCheckF(c, lb + 0x04u, 0u, 0xffffffffu, "phy%u.lane%u.cfg1", inst, i);
        A690PhyCheckF(c, lb + 0x08u, i == 4 ? 0x8au : 0x0au, 0xffffffffu,
                      "phy%u.lane%u.cfg2", inst, i);
        A690PhyCheckF(c, lb + 0x0cu, 0u, 0xffffffffu,
                      "phy%u.lane%u.test_datapath", inst, i);
        A690PhyCheckF(c, lb + 0x10u, 0u, 0xffffffffu,
                      "phy%u.lane%u.pin_swap", inst, i);
        A690PhyCheckF(c, lb + 0x14u, i == 0 ? 3u : 0u, 0xffffffffu,
                      "phy%u.lane%u.lprx_ctrl", inst, i);
        A690PhyCheckF(c, lb + 0x18u, tx, 0xffffffffu,
                      "phy%u.lane%u.tx_dctrl", inst, i);
    }

    /* PLL0 plan only for PHY0; PHY1's own PLL is not running (slave) */
    if (inst == 0) {
        for (k = 0; k < A690_ARRAY_SIZE(g_A690PhyPllPlan); k++) {
            A690PhyCheckF(c, 0x900u + g_A690PhyPllPlan[k].Off,
                          g_A690PhyPllPlan[k].Val, 0xffffffffu,
                          "phy%u.pll.%s", inst, g_A690PhyPllPlan[k].Name);
        }
        A690PhyInfoF(c, 0x900u + 0x1b0u, "phy%u.pll.common_status_one(dyn)", inst);
    } else {
        A690PhyInfoF(c, 0x900u + 0x0e0u, "phy%u.pll.decimal_div_start_1(info)", inst);
        A690PhyInfoF(c, 0x900u + 0x090u, "phy%u.pll.pfilt(info)", inst);
    }

    /* dynamic status */
    A690PhyInfoF(c, 0x400u + 0x140u, "phy%u.phy_status(dyn)", inst);
    A690PhyInfoF(c, 0x400u + 0x148u, "phy%u.lane_status0(dyn)", inst);
    A690PhyInfoF(c, 0x400u + 0x14cu, "phy%u.lane_status1(dyn)", inst);
}

NTSTATUS A690DsiPhyProgram(ULONG Flags, A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *dsi0 = NULL, *dsi1 = NULL;
    A690_DSI_CTX ctx;
    BOOLEAN ok;

    if (!Log)
        return STATUS_INVALID_PARAMETER;

    pa.QuadPart = A690_DSI0_PA;
    dsi0 = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_DSI_SIZE,
                                            PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = A690_DSI1_PA;
    dsi1 = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_DSI_SIZE,
                                            PAGE_READWRITE | PAGE_NOCACHE);
    if (!dsi0 || !dsi1) {
        Log("phy program map failed", (ULONG_PTR)(dsi0 != NULL),
            (ULONG_PTR)(dsi1 != NULL));
        ok = FALSE;
        goto out;
    }

    RtlZeroMemory(&ctx, sizeof(ctx));
    ctx.Log = Log;
    ctx.Write = (Flags & A690_DSI_PROG_WRITE) != 0;
    ctx.Force = (Flags & A690_DSI_PROG_FORCE) != 0;

    Log("phy program", Flags, 0);

    A690DsiPhyPlanOne(&ctx, 0, dsi0);
    A690DsiPhyPlanOne(&ctx, 1, dsi1);

    Log("phy plan result", ctx.Match, (ctx.Differ << 16) | ctx.Written);
    Log("phy plan bad", ctx.Bad, Flags);

    ok = (ctx.Differ == 0 && ctx.Bad == 0) ||
         (ctx.Write && ctx.Bad == 0);

out:
    if (dsi1)
        MmUnmapIoSpace((PVOID)dsi1, A690_DSI_SIZE);
    if (dsi0)
        MmUnmapIoSpace((PVOID)dsi0, A690_DSI_SIZE);
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}
