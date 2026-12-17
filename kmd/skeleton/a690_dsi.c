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
