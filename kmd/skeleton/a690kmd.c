// A690 WDDM KMD - Phase 1 minimal WDDM skeleton (hardware-free).
//
// Goal: register with Dxgkrnl (WDDM 2.0, render-only, no display), let the
// adapter start on the root-enumerated test device ROOT\A690KMD. No GPU
// registers/firmware are touched yet.

#include <ntddk.h>
#include <ntstrsafe.h>
#include <dispmprt.h>

#include "a690_gmu.h"
#include "a690_disp.h"
#include "a690_dpu.h"
#include "a690_dsi.h"

#define A690_TAG 'D69A'

NTSYSAPI NTSTATUS NTAPI ZwFlushBuffersFile(HANDLE FileHandle, PIO_STATUS_BLOCK IoStatusBlock);

static HANDLE g_LogHandle = NULL;

static VOID A690LogOpen(VOID)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\Temp\\a690kmd.log");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    ZwCreateFile(&g_LogHandle, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                 FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                 FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(iosb.Status))
        g_LogHandle = NULL;
}

static VOID A690Log2(const char *tag, ULONG_PTR v1, ULONG_PTR v2)
{
    char buf[192];
    IO_STATUS_BLOCK iosb;
    if (!g_LogHandle || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    RtlStringCbPrintfA(buf, sizeof(buf), "%s %p %p\r\n", tag, (void *)v1, (void *)v2);
    ZwWriteFile(g_LogHandle, NULL, NULL, NULL, &iosb, buf, (ULONG)strlen(buf), NULL, NULL);
    (VOID)ZwFlushBuffersFile(g_LogHandle, &iosb);
}

/* ---- trial-mode accounting (HKLM\SOFTWARE\A690Test) ----
 * Only active while PendingRevert == 1 (set by the operator before a risky
 * display takeover). BootAttempts is incremented at the very start of
 * StartDevice (before any hardware work) so a BSOD loop is counted; BootOk
 * is set to 1 only after StartDevice completes. See a690_watchdog.ps1. */
#define A690_TEST_KEY L"\\Registry\\Machine\\SOFTWARE\\A690Test"
#define A690_TRIAL_MAX_ATTEMPTS 2u

static ULONG A690TestGetDword(PWSTR name, ULONG def)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG v = def;

    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = name;
    q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    q[0].DefaultLength = sizeof(v);
    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, A690_TEST_KEY,
                                           q, NULL, NULL)))
        return def;
    return v;
}

static VOID A690TestSetDword(PWSTR name, ULONG v)
{
    (VOID)RtlWriteRegistryValue(RTL_REGISTRY_ABSOLUTE, A690_TEST_KEY, name,
                                REG_DWORD, &v, sizeof(v));
}

/* driver Parameters key (HKLM\SYSTEM\CurrentControlSet\Services\a690kmd\Parameters) */
#define A690_PARAMS_KEY L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters"

static ULONG A690ParamGetDword(PWSTR name, ULONG def)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG v = def;

    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = name;
    q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    q[0].DefaultLength = sizeof(v);
    if (!NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, A690_PARAMS_KEY,
                                           q, NULL, NULL)))
        return def;
    return v;
}
#define A690_NODE_COUNT 1u
#define A690_APERTURE_ID 1u
#define A690_APERTURE_SIZE (512u * 1024u * 1024u)
#define A690_PAGING_BUF_SIZE 0x10000u
#define A690_VA_BITS 39u
#define A690_LEVELS 3u
#define A690_GPU_REG_PA 0x03D00000ULL   /* SC8280XP GPU register aperture */
#define A690_GPU_REG_SIZE 0x40000u
#define A690_GCC_PAGE_PA 0x00171000ULL  /* GCC GPU page: GCC base 0x100000 + 0x71000 */
#define A690_GCC_PLL_PAGE_PA 0x00152000ULL /* GCC GPU GPLL0 src branches: GCC base + 0x52000 */
#define A690_GPUCC_PA 0x03D90000ULL
#define A690_GPUCC_SIZE 0x9000u

/* GCC GPU clock branches, offsets in the 0x171000 page (gcc-sc8280xp.c) */
#define GCC_GPU_CFG_AHB_CBCR     0x004u
#define GCC_GPU_MEMNOC_GFX_CBCR  0x010u
#define GCC_GPU_SNOC_DVM_CBCR    0x020u
#define GCC_DDRSS_GPU_AXI_CBCR   0x15cu
/* GPUCC registers, byte offsets (gpucc-sc8280xp.c) */
#define GPU_CC_CXO_AON_CBCR      0x1004u
#define GPU_CC_AHB_CBCR          0x1078u
#define GPU_CC_CX_GMU_CBCR       0x1098u
#define GPU_CC_CXO_CBCR          0x109cu
#define GPU_CC_CX_GDSCR          0x106cu
#define GPU_CC_CX_GDS_HW_CTRL    0x1540u
#define GPU_CC_HUB_AON_CBCR      0x1178u
#define GPU_CC_HUB_CX_INT_CBCR   0x1204u
#define GPU_CC_GMU_RCG_CMD       0x1120u
#define GPU_CC_HUB_RCG_CMD       0x117cu
#define GPU_CC_CX_SNOC_DVM_CBCR  0x108cu
#define GPU_CC_CRC_AHB_CBCR      0x107cu
#define GPU_CC_CB_CBCR           0x1170u
#define GPU_CC_SMMU_VOTE_CBCR    0x5000u
#define GPU_CC_GX_GDSCR          0x100cu
#define GPU_CC_GX_CLAMP_IO_CTRL  0x1508u

#define A690_CBCR_ENABLE      0x1u
#define A690_CBCR_CLK_OFF     0x80000000u
#define A690_GDSC_SW_COLLAPSE 0x1u
#define A690_GDSC_INIT_MASK   0xFFF006u
#define A690_GDSC_INIT_VALUE  0x282000u
#define A690_GDSC_PWR_ON      0x80000000u
#define A690_GDSC_RETAIN_FF   0x800u

static ULONG A690Rr(volatile UCHAR *base, ULONG off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(base + off));
}

static VOID A690Rw(volatile UCHAR *base, ULONG off, ULONG v)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(base + off), v);
}

/* Enable a clock branch and wait for CLK_OFF to clear (bounded ~1.5 ms). */
static BOOLEAN A690BranchOn(volatile UCHAR *base, ULONG off)
{
    ULONG v = A690Rr(base, off);
    ULONG i;

    /* Like Linux clk_enable_regmap: touch only the enable bit; CLK_OFF (bit 31)
     * is status, not something to write. */
    A690Rw(base, off, v | A690_CBCR_ENABLE);
    for (i = 0; i < 150; i++) {
        if ((A690Rr(base, off) & A690_CBCR_CLK_OFF) == 0)
            return TRUE;
        KeStallExecutionProcessor(10);
    }
    return FALSE;
}

/* Enable a QCOM shared RCG (clk_rcg2_shared_enable in Linux clk-rcg2.c):
 * ROOT_EN (CMD bit1) -> wait ROOT_OFF clear -> CMD_UPDATE (bit0) -> clear ROOT_EN. */
static VOID A690RcgEnable(volatile UCHAR *base, ULONG cmdOff)
{
    ULONG cmd, i;

    cmd = A690Rr(base, cmdOff);
    A690Log2("rcg cmd/cfg before", cmd, A690Rr(base, cmdOff + 4u));
    A690Rw(base, cmdOff, cmd | (1u << 1));
    for (i = 0; i < 200; i++) {
        cmd = A690Rr(base, cmdOff);
        if ((cmd & 0x80000000u) == 0)
            break;
        KeStallExecutionProcessor(1);
    }
    A690Rw(base, cmdOff, cmd | 1u);
    for (i = 0; i < 500; i++) {
        cmd = A690Rr(base, cmdOff);
        if ((cmd & 1u) == 0)
            break;
        KeStallExecutionProcessor(1);
    }
    A690Rw(base, cmdOff, A690Rr(base, cmdOff) & ~(1u << 1));
    A690Log2("rcg cmd/cfg after", A690Rr(base, cmdOff), A690Rr(base, cmdOff + 4u));
}

/* SC8280XP GPU CX power/clock sequence: Linux gpucc-sc8280xp.c + qcom clk gdsc.c. */
static BOOLEAN A690GpuPowerUp(void)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *gcc, *gpucc, *gccpll = NULL;
    ULONG v, status, i;
    BOOLEAN ok = FALSE;

    pa.QuadPart = A690_GCC_PAGE_PA;
    gcc = (volatile UCHAR *)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = A690_GCC_PLL_PAGE_PA;
    gccpll = (volatile UCHAR *)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = A690_GPUCC_PA;
    gpucc = (volatile UCHAR *)MmMapIoSpaceEx(pa, A690_GPUCC_SIZE,
                                             PAGE_READWRITE | PAGE_NOCACHE);
    if (!gcc || !gpucc || !gccpll) {
        A690Log2("gpu power map failed", (ULONG_PTR)gcc, (ULONG_PTR)gpucc);
        goto out;
    }

    /* 1. GCC GPU clocks: CFG AHB must be alive before GPUCC is touched. */
    A690Log2("gcc cfg_ahb before", A690Rr(gcc, GCC_GPU_CFG_AHB_CBCR), 0);
    v = A690Rr(gcc, GCC_GPU_CFG_AHB_CBCR);
    if ((v & A690_CBCR_ENABLE) == 0)
        A690Rw(gcc, GCC_GPU_CFG_AHB_CBCR,
               (v | A690_CBCR_ENABLE) & ~A690_CBCR_CLK_OFF);
    for (i = 0; i < 150; i++) {
        v = A690Rr(gcc, GCC_GPU_CFG_AHB_CBCR);
        if ((v & A690_CBCR_CLK_OFF) == 0)
            break;
        KeStallExecutionProcessor(10);
    }
    A690Log2("gcc cfg_ahb after", v, 0);
    if (v & A690_CBCR_CLK_OFF) {
        A690Log2("gcc gpu ahb still off, abort", 0, 0);
        goto out;
    }
    /* GPU GPLL0 source branches (gcc_gpu_gpll0_clk_src / div): without them the
     * GCC GPU branches below stay halted even after enable is written. */
    v = A690Rr(gccpll, 0);
    A690Log2("gcc gpu gpll0 before", v, 0);
    A690Rw(gccpll, 0, v | (1u << 15) | (1u << 16));
    A690Log2("gcc gpu gpll0 after", A690Rr(gccpll, 0), 0);
    A690BranchOn(gcc, GCC_GPU_MEMNOC_GFX_CBCR);
    A690BranchOn(gcc, GCC_GPU_SNOC_DVM_CBCR);
    A690BranchOn(gcc, GCC_DDRSS_GPU_AXI_CBCR);
    A690Log2("gcc memnoc/snoc", A690Rr(gcc, GCC_GPU_MEMNOC_GFX_CBCR),
             A690Rr(gcc, GCC_GPU_SNOC_DVM_CBCR));
    A690Log2("gcc ddrss_gpu_axi", A690Rr(gcc, GCC_DDRSS_GPU_AXI_CBCR), 0);

    /* 2. CX GDSC: init timing fields, release SW collapse, poll GDS_HW_CTRL.PWR_ON. */
    v = A690Rr(gpucc, GPU_CC_CX_GDSCR);
    A690Log2("cx gdscr before", v, A690Rr(gpucc, GPU_CC_CX_GDS_HW_CTRL));
    if (v & A690_GDSC_SW_COLLAPSE) {
        v = (v & ~A690_GDSC_INIT_MASK) | A690_GDSC_INIT_VALUE;
        A690Rw(gpucc, GPU_CC_CX_GDSCR, v);
        v = A690Rr(gpucc, GPU_CC_CX_GDSCR) & ~A690_GDSC_SW_COLLAPSE;
        A690Rw(gpucc, GPU_CC_CX_GDSCR, v);
        KeStallExecutionProcessor(1);
    }
    status = 0;
    for (i = 0; i < 150; i++) {
        status = A690Rr(gpucc, GPU_CC_CX_GDS_HW_CTRL);
        if (status & A690_GDSC_PWR_ON)
            break;
        KeStallExecutionProcessor(10);
    }
    A690Log2("cx gds hw_ctrl", status, A690Rr(gpucc, GPU_CC_CX_GDSCR));
    if ((status & A690_GDSC_PWR_ON) == 0) {
        A690Log2("cx gdsc power on timeout", status, 0);
        goto out;
    }
    A690Rw(gpucc, GPU_CC_CX_GDSCR, A690Rr(gpucc, GPU_CC_CX_GDSCR) | A690_GDSC_RETAIN_FF);

    /* 2b. GPUCC shared RCGs: their child branches (AHB/HUB/GMU) only enable if
     * the RCG source is running (clk_rcg2_shared_enable). */
    A690RcgEnable(gpucc, GPU_CC_HUB_RCG_CMD);
    A690RcgEnable(gpucc, GPU_CC_GMU_RCG_CMD);

    /* 3. GPUCC CX clocks: CXO, AHB, CX_GMU, HUB AON, SMMU vote. */
    A690Log2("cxo_cbcr/hub_aon", A690Rr(gpucc, GPU_CC_CXO_CBCR),
             A690Rr(gpucc, GPU_CC_HUB_AON_CBCR));
    A690BranchOn(gpucc, GPU_CC_CXO_CBCR);
    A690BranchOn(gpucc, GPU_CC_AHB_CBCR);
    A690BranchOn(gpucc, GPU_CC_CRC_AHB_CBCR);
    A690BranchOn(gpucc, GPU_CC_CB_CBCR);
    A690BranchOn(gpucc, GPU_CC_CX_SNOC_DVM_CBCR);
    A690BranchOn(gpucc, GPU_CC_CX_GMU_CBCR);
    A690BranchOn(gpucc, GPU_CC_HUB_AON_CBCR);
    A690BranchOn(gpucc, GPU_CC_HUB_CX_INT_CBCR);
    A690BranchOn(gpucc, GPU_CC_SMMU_VOTE_CBCR);
    A690Log2("gcc memnoc/snoc after", A690Rr(gcc, GCC_GPU_MEMNOC_GFX_CBCR),
             A690Rr(gcc, GCC_GPU_SNOC_DVM_CBCR));
    A690Log2("gpucc ahb/cxo", A690Rr(gpucc, GPU_CC_AHB_CBCR),
             A690Rr(gpucc, GPU_CC_CXO_CBCR));
    A690Log2("gpucc crmu/cb", A690Rr(gpucc, GPU_CC_CRC_AHB_CBCR),
             A690Rr(gpucc, GPU_CC_CB_CBCR));
    A690Log2("gpucc hub_int/hub_aon", A690Rr(gpucc, GPU_CC_HUB_CX_INT_CBCR),
             A690Rr(gpucc, GPU_CC_HUB_AON_CBCR));
    A690Log2("gpucc cx_snoc/smmu_vote", A690Rr(gpucc, GPU_CC_CX_SNOC_DVM_CBCR),
             A690Rr(gpucc, GPU_CC_SMMU_VOTE_CBCR));
    A690Log2("cx_gmu_cbcr", A690Rr(gpucc, GPU_CC_CX_GMU_CBCR), 0);
    A690Log2("cxo_cbcr after", A690Rr(gpucc, GPU_CC_CXO_CBCR),
             A690Rr(gpucc, GPU_CC_SMMU_VOTE_CBCR));
    A690Log2("gx gdscr/clamp", A690Rr(gpucc, GPU_CC_GX_GDSCR),
             A690Rr(gpucc, GPU_CC_GX_CLAMP_IO_CTRL));
    ok = TRUE;
out:
    if (gpucc)
        MmUnmapIoSpace((PVOID)gpucc, A690_GPUCC_SIZE);
    if (gcc)
        MmUnmapIoSpace((PVOID)gcc, PAGE_SIZE);
    if (gccpll)
        MmUnmapIoSpace((PVOID)gccpll, PAGE_SIZE);
    return ok;
}

/*
 * Hardware probe, gated by Services\a690kmd\Parameters\ProbeGpu:
 *   1 = read-only register read (MMIO map / unmap)
 *   2 = GPUCC/CX GDSC power-up sequence, then register read
 *   3 = power-up + GPU SMMU setup only
 *   4 = + GMU firmware boot (no HFI)
 *   5 = full GMU boot + HFI start (then register read)
 */
/* ---- SMMU device interface probe (qciommu, ACPI\QCOM068F\0) ---- */
static const GUID A690_GUID_SMMU_IF =
    { 0x36079ae4, 0x78e8, 0x452d, { 0xaf, 0x50, 0x0c, 0xff, 0x78, 0xb2, 0xf1, 0xca } };

static VOID A690LogText(const char *s)
{
    IO_STATUS_BLOCK iosb;

    if (!g_LogHandle || !s || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    ZwWriteFile(g_LogHandle, NULL, NULL, NULL, &iosb, (PVOID)s, (ULONG)strlen(s),
                NULL, NULL);
    (VOID)ZwFlushBuffersFile(g_LogHandle, &iosb);
}

static VOID A690LogWide(const char *tag, PCWSTR w)
{
    UNICODE_STRING us;
    ANSI_STRING as;
    char buf[400];

    if (!w)
        return;
    RtlInitUnicodeString(&us, w);
    if (NT_SUCCESS(RtlUnicodeStringToAnsiString(&as, &us, TRUE))) {
        RtlStringCbPrintfA(buf, sizeof(buf), "%s %s\r\n", tag, as.Buffer);
        A690LogText(buf);
        RtlFreeAnsiString(&as);
    }
}

static NTSTATUS A690QueryIfComplete(PDEVICE_OBJECT dev, PIRP irp, PVOID ctx)
{
    UNREFERENCED_PARAMETER(dev);
    UNREFERENCED_PARAMETER(irp);
    KeSetEvent((PKEVENT)ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS A690SendQueryInterface(PDEVICE_OBJECT dev, const GUID *guid,
                                       PINTERFACE iface, USHORT size, USHORT version)
{
    KEVENT ev;
    PIRP irp;
    PIO_STACK_LOCATION st;
    NTSTATUS status;

    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    irp = IoAllocateIrp(dev->StackSize, FALSE);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(iface, size);
    iface->Size = size;
    iface->Version = version;
    st = IoGetNextIrpStackLocation(irp);
    st->MajorFunction = IRP_MJ_PNP;
    st->MinorFunction = IRP_MN_QUERY_INTERFACE;
    st->Parameters.QueryInterface.InterfaceType = guid;
    st->Parameters.QueryInterface.Size = size;
    st->Parameters.QueryInterface.Version = version;
    st->Parameters.QueryInterface.Interface = iface;
    st->Parameters.QueryInterface.InterfaceSpecificData = NULL;
    IoSetCompletionRoutine(irp, A690QueryIfComplete, &ev, TRUE, TRUE, TRUE);
    status = IoCallDriver(dev, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
        status = irp->IoStatus.Status;
    }
    IoFreeIrp(irp);
    return status;
}

static VOID A690SmmuIfProbe(VOID)
{
    PWSTR links = NULL;
    PWSTR cur;
    NTSTATUS status;
    ULONG count = 0;
    static const USHORT sizes[] = { 0x40, 0x80, 0x100, 0x200, 0x400, 0x800, 0x1000 };

    A690LogText("smmuif probe start\r\n");
    status = IoGetDeviceInterfaces(&A690_GUID_SMMU_IF, NULL, 0, &links);
    A690Log2("smmuif enum status", (ULONG_PTR)status, (ULONG_PTR)links);
    if (!NT_SUCCESS(status) || !links)
        return;

    cur = links;
    while (*cur) {
        UNICODE_STRING sym;
        PFILE_OBJECT file = NULL;
        PDEVICE_OBJECT dev = NULL;
        size_t len = 0;
        UINT i;

        A690LogWide("smmuif link", cur);
        RtlInitUnicodeString(&sym, cur);
        status = IoGetDeviceObjectPointer(&sym, FILE_READ_DATA, &file, &dev);
        A690Log2("smmuif devobj", (ULONG_PTR)status, (ULONG_PTR)dev);
        if (NT_SUCCESS(status) && dev) {
            for (i = 0; i < RTL_NUMBER_OF(sizes); i++) {
                PUCHAR buf = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizes[i],
                                                     A690_TAG);
                PINTERFACE ifc;
                if (!buf)
                    break;
                ifc = (PINTERFACE)buf;
                status = A690SendQueryInterface(dev, &A690_GUID_SMMU_IF, ifc,
                                                sizes[i], 1);
                A690Log2("smmuif qry status/size", (ULONG_PTR)status, sizes[i]);
                if (NT_SUCCESS(status)) {
                    A690Log2("smmuif iface sz/ver", ifc->Size, ifc->Version);
                    A690Log2("smmuif ctx/ref", (ULONG_PTR)ifc->Context,
                             (ULONG_PTR)ifc->InterfaceReference);
                    A690Log2("smmuif deref", (ULONG_PTR)ifc->InterfaceDereference, 0);
                    {
                        ULONG w, nwords = sizes[i] / 8u;
                        for (w = 0; w < 8u && w < nwords; w++) {
                            ULONG64 qv;
                            RtlCopyMemory(&qv, buf + w * 8u, sizeof(qv));
                            A690Log2("smmuif raw", (ULONG_PTR)qv, w);
                        }
                    }
                }
                ExFreePoolWithTag(buf, A690_TAG);
            }
            ObDereferenceObject(file);
        }
        RtlStringCchLengthW(cur, 0x800, &len);
        cur += len + 1;
        count++;
    }
    A690Log2("smmuif links count", count, 0);
    ExFreePool(links);
    A690LogText("smmuif probe done\r\n");
}

/* Separate one-shot registry switch: Services\a690kmd\Parameters\SmmuIfProbe=1 */
static VOID A690MaybeSmmuIfProbe(VOID)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG v = 0;

    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = L"SmmuIfProbe";
    q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    if (!NT_SUCCESS(RtlQueryRegistryValues(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            q, NULL, NULL)) || v != 1) {
        return;
    }
    {
        ULONG zero = 0;
        (VOID)RtlWriteRegistryValue(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            L"SmmuIfProbe", REG_DWORD, &zero, sizeof(zero));
    }
    A690Log2("smmuif flag consumed", v, 0);
    A690SmmuIfProbe();
}

/* ---- DSDT "SOSI" probe (mirrors QCDX FUN_14008a4f0 / FUN_1403d96f8) ----
 * QCDX reads the DSDT via ZwQuerySystemInformation(0x4c = SystemFirmwareTableInformation),
 * scans the raw table for the ASCII name "SOSI", takes the 8-byte value right after it
 * (the QWordPrefix 0x0e + value: value at name pos + 5) as a physical address, and maps
 * 0xb8 bytes there. This probe dumps that 0xb8-byte structure to the log.
 */
typedef struct _A690_FW_TABLE_REQ {
    ULONG Signature;   /* 'ACPI' = 0x41435049 */
    ULONG Action;      /* 1 = get table */
    ULONG TableId;     /* 'DSDT' = 0x54445344 */
    ULONG Length;
    UCHAR Data[1];
} A690_FW_TABLE_REQ;

typedef NTSTATUS (NTAPI *A690_PFN_QSI)(ULONG, PVOID, ULONG, PULONG);

static VOID A690SosiProbe(VOID)
{
    UNICODE_STRING fn;
    A690_PFN_QSI qsi;
    A690_FW_TABLE_REQ *req;
    ULONG ret = 0, size = 0, i, j;
    NTSTATUS st;
    PUCHAR blob, p;
    PHYSICAL_ADDRESS pa;

    A690LogText("sosi probe start\r\n");
    RtlInitUnicodeString(&fn, L"ZwQuerySystemInformation");
    qsi = (A690_PFN_QSI)MmGetSystemRoutineAddress(&fn);
    A690Log2("sosi qsi fn", (ULONG_PTR)qsi, 0);
    if (!qsi)
        return;

    req = (A690_FW_TABLE_REQ *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x10, A690_TAG);
    if (!req)
        return;
    req->Signature = 0x41435049u;
    req->Action = 1;
    req->TableId = 0x54445344u;
    req->Length = 0;
    ret = 0;
    st = qsi(0x4c, req, 0x10, &ret);
    A690Log2("sosi dsdt size st/len", (ULONG_PTR)st, req->Length);
    size = req->Length;
    ExFreePoolWithTag(req, A690_TAG);
    if (size == 0 || size > 0x200000)
        return;

    req = (A690_FW_TABLE_REQ *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x10 + size, A690_TAG);
    if (!req)
        return;
    req->Signature = 0x41435049u;
    req->Action = 1;
    req->TableId = 0x54445344u;
    req->Length = size;
    ret = 0;
    st = qsi(0x4c, req, 0x10 + size, &ret);
    A690Log2("sosi dsdt read st/ret", (ULONG_PTR)st, ret);
    if (!NT_SUCCESS(st)) {
        ExFreePoolWithTag(req, A690_TAG);
        return;
    }

    blob = req->Data;
    for (i = 0; i + 13 <= size; i++) {
        if (blob[i] == 'S' && blob[i + 1] == 'O' && blob[i + 2] == 'S' && blob[i + 3] == 'I') {
            ULONG64 paVal;
            RtlCopyMemory(&paVal, blob + i + 5, sizeof(paVal));
            A690Log2("sosi hit off/pa", i, (ULONG_PTR)paVal);
            pa.QuadPart = (LONGLONG)paVal;
            p = (PUCHAR)MmMapIoSpaceEx(pa, 0xb8, PAGE_READWRITE | PAGE_NOCACHE);
            A690Log2("sosi map", (ULONG_PTR)p, 0);
            if (p) {
                volatile PUINT32 u = (volatile PUINT32)p;
                char nm[33];
                for (j = 0; j < 46; j++)
                    A690Log2("sosi dw", j, u[j]);
                RtlZeroMemory(nm, sizeof(nm));
                /* Read the name in 4-byte aligned chunks: this is device memory
                 * (MmMapIoSpaceEx) where a 16-byte vector load at a non-16-aligned
                 * offset raises STATUS_DATATYPE_MISALIGNMENT on ARM64 (bugcheck 0x7E,
                 * faulting insn was `ldur q17, [p, #0x7c]` from an inlined memcpy). */
                for (j = 0; j < 8; j++) {
                    ULONG dw = u[0x1f + j];
                    RtlCopyMemory(nm + j * 4, &dw, 4);
                }
                A690LogText("sosi name: ");
                A690LogText(nm);
                A690LogText("\r\n");
                MmUnmapIoSpace(p, 0xb8);
            }
            break;
        }
    }
    ExFreePoolWithTag(req, A690_TAG);
    A690LogText("sosi probe done\r\n");
}


/* ---- qciommu IOCTL probe ----
 * The qciommu driver (ACPI\QCOM068F\0, interface GUID {36079ae4...}) dispatches
 * these IOCTL codes: 0x226010, 0x226014, 0x226018, 0x22a000, 0x22a004, 0x22a008
 * (all METHOD_BUFFERED). Throw a 0x1000-byte zero buffer at each and log status.
 */
static VOID A690IoctlProbe(VOID)
{
    static const ULONG codes[] = {
        0x226010u, 0x226014u, 0x226018u, 0x22a000u, 0x22a004u, 0x22a008u
    };
    PWSTR links = NULL, cur;
    NTSTATUS status;
    UINT i;

    A690LogText("ioctl probe start\r\n");
    status = IoGetDeviceInterfaces(&A690_GUID_SMMU_IF, NULL, 0, &links);
    A690Log2("ioctl enum status", (ULONG_PTR)status, (ULONG_PTR)links);
    if (!NT_SUCCESS(status) || !links)
        return;
    cur = links;
    while (*cur) {
        UNICODE_STRING sym;
        PFILE_OBJECT file = NULL;
        PDEVICE_OBJECT dev = NULL;
        size_t len = 0;

        RtlInitUnicodeString(&sym, cur);
        status = IoGetDeviceObjectPointer(&sym, FILE_READ_DATA, &file, &dev);
        A690Log2("ioctl devobj", (ULONG_PTR)status, (ULONG_PTR)dev);
        if (NT_SUCCESS(status) && dev) {
            for (i = 0; i < RTL_NUMBER_OF(codes); i++) {
                PUCHAR buf = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x1000, A690_TAG);
                KEVENT ev;
                IO_STATUS_BLOCK iosb;
                PIRP irp;
                ULONG k;

                if (!buf)
                    break;
                RtlZeroMemory(buf, 0x1000);
                KeInitializeEvent(&ev, NotificationEvent, FALSE);
                RtlZeroMemory(&iosb, sizeof(iosb));
                irp = IoBuildDeviceIoControlRequest(codes[i], dev, buf, 0x1000,
                                                    buf, 0x1000, FALSE, &ev, &iosb);
                if (!irp) {
                    A690Log2("ioctl build fail", codes[i], 0);
                    ExFreePoolWithTag(buf, A690_TAG);
                    continue;
                }
                status = IoCallDriver(dev, irp);
                if (status == STATUS_PENDING) {
                    KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
                    status = iosb.Status;
                }
                A690Log2("ioctl code/status", codes[i], (ULONG_PTR)status);
                A690Log2("ioctl info", (ULONG_PTR)iosb.Information, 0);
                for (k = 0; k < 8; k++)
                    A690Log2("ioctl out", k, ((PULONG64)buf)[k]);
                ExFreePoolWithTag(buf, A690_TAG);
            }
            ObDereferenceObject(file);
        }
        RtlStringCchLengthW(cur, 0x800, &len);
        cur += len + 1;
    }
    ExFreePool(links);
    A690LogText("ioctl probe done\r\n");
}

/* Separate one-shot registry switch: Services\a690kmd\Parameters\IoctlProbe=1 */
static VOID A690MaybeIoctlProbe(VOID)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG v = 0;

    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = L"IoctlProbe";
    q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    if (!NT_SUCCESS(RtlQueryRegistryValues(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            q, NULL, NULL)) || v != 1) {
        return;
    }
    {
        ULONG zero = 0;
        (VOID)RtlWriteRegistryValue(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            L"IoctlProbe", REG_DWORD, &zero, sizeof(zero));
    }
    A690Log2("ioctl flag consumed", v, 0);
    A690IoctlProbe();
}


/* ---- OS IOMMU interface probe (ntoskrnl IoGetIommuInterface) ----
 * Windows exposes DMA_IOMMU_INTERFACE (wdm.h): Version + function pointers
 * (CreateDomain, DeleteDomain, AttachDevice, DetachDevice, FlushDomain,
 *  FlushDomainByVaList, QueryInputMappings, MapLogicalRange, UnmapLogicalRange,
 *  MapIdentityRange, UnmapIdentityRange, SetDeviceFaultReporting, ConfigureDomain).
 * qciommu/qcsmmu import it; we resolve it dynamically and dump v1.
 */
typedef NTSTATUS (NTAPI *A690_PFN_GET_IOMMU_IFACE)(ULONG Version, PVOID InterfaceOut);

static VOID A690IommuIfaceProbe(VOID)
{
    UNICODE_STRING fn;
    A690_PFN_GET_IOMMU_IFACE pfn;
    UCHAR iface[0x80];
    NTSTATUS st;
    ULONG i;

    A690LogText("iommuif probe start\r\n");
    RtlInitUnicodeString(&fn, L"IoGetIommuInterface");
    pfn = (A690_PFN_GET_IOMMU_IFACE)MmGetSystemRoutineAddress(&fn);
    A690Log2("iommuif fn", (ULONG_PTR)pfn, 0);
    if (!pfn)
        return;
    RtlZeroMemory(iface, sizeof(iface));
    st = pfn(1u, iface);
    A690Log2("iommuif status/ver", (ULONG_PTR)st, (ULONG_PTR)*(PULONG)iface);
    if (NT_SUCCESS(st)) {
        typedef NTSTATUS (NTAPI *A690_PFN_DOMAIN_CREATE)(BOOLEAN OsManaged, PVOID *DomainOut);
        typedef NTSTATUS (NTAPI *A690_PFN_DOMAIN_DELETE)(PVOID Domain);
        A690_PFN_DOMAIN_CREATE fCreate = (A690_PFN_DOMAIN_CREATE)((PULONG64)iface)[1];
        A690_PFN_DOMAIN_DELETE fDelete = (A690_PFN_DOMAIN_DELETE)((PULONG64)iface)[2];
        PVOID dom = NULL;
        NTSTATUS st2;

        for (i = 0; i < 16; i++)
            A690Log2("iommuif raw", i, ((PULONG64)iface)[i]);
        if (fCreate) {
            st2 = fCreate(TRUE, &dom);
            A690Log2("iommuif createdomain TRUE", (ULONG_PTR)st2, (ULONG_PTR)dom);
            if (NT_SUCCESS(st2) && dom && fDelete) {
                st2 = fDelete(dom);
                A690Log2("iommuif deletedomain", (ULONG_PTR)st2, 0);
            }
            dom = NULL;
            st2 = fCreate(FALSE, &dom);
            A690Log2("iommuif createdomain FALSE", (ULONG_PTR)st2, (ULONG_PTR)dom);
            if (NT_SUCCESS(st2) && dom && fDelete) {
                st2 = fDelete(dom);
                A690Log2("iommuif deletedomain2", (ULONG_PTR)st2, 0);
            }
        }
    }
    A690LogText("iommuif probe done\r\n");
}

/* Separate one-shot registry switch: Services\a690kmd\Parameters\IommuProbe=1 */
static VOID A690MaybeIommuProbe(VOID)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG v = 0;

    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = L"IommuProbe";
    q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    if (!NT_SUCCESS(RtlQueryRegistryValues(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            q, NULL, NULL)) || v != 1) {
        return;
    }
    {
        ULONG zero = 0;
        (VOID)RtlWriteRegistryValue(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            L"IommuProbe", REG_DWORD, &zero, sizeof(zero));
    }
    A690Log2("iommuif flag consumed", v, 0);
    A690IommuIfaceProbe();
}


/* ---- IOMMU attach probe: get GPU PDO via the display-adapter device interface, try AttachDevice ---- */
typedef NTSTATUS (NTAPI *A690_PFN_IOMMU_CREATEDOMAIN)(BOOLEAN OsManaged, PVOID *DomainOut);
typedef NTSTATUS (NTAPI *A690_PFN_IOMMU_DELETEDOMAIN)(PVOID Domain);
typedef NTSTATUS (NTAPI *A690_PFN_IOMMU_ATTACH)(PVOID Domain, PDEVICE_OBJECT Pdo, ULONG Base, ULONG Count);
typedef NTSTATUS (NTAPI *A690_PFN_IOMMU_DETACH)(PVOID Domain, PDEVICE_OBJECT Pdo, ULONG Id);

NTSYSAPI PDEVICE_OBJECT NTAPI IoGetDeviceAttachmentBaseRef(PDEVICE_OBJECT DeviceObject);

/* {5b45201d-f2f2-4f3b-85bb-30ff1f953599} is registered on the GPU ACPI device
 * (ACPI\VEN_QCOM&DEV_0636&SUBSYS_QRD08280&REV_1823\0), one of its 9 device interfaces. */
static const GUID A690_GUID_DISPLAY_IF =
    { 0x5b45201d, 0xf2f2, 0x4f3b, { 0x85, 0xbb, 0x30, 0xff, 0x1f, 0x95, 0x35, 0x99 } };

static PDEVICE_OBJECT A690FindGpuPdo(PFILE_OBJECT *OutFile)
{
    PWSTR links = NULL, cur;
    NTSTATUS st;
    PDEVICE_OBJECT found = NULL;

    *OutFile = NULL;
    st = IoGetDeviceInterfaces(&A690_GUID_DISPLAY_IF, NULL, 0, &links);
    A690Log2("iommuatt enum status", (ULONG_PTR)st, (ULONG_PTR)links);
    if (!NT_SUCCESS(st) || !links)
        return NULL;
    cur = links;
    while (*cur) {
        UNICODE_STRING sym;
        PFILE_OBJECT file = NULL;
        PDEVICE_OBJECT dev = NULL;
        size_t len = 0;

        A690LogWide("iommuatt link", cur);
        RtlInitUnicodeString(&sym, cur);
        st = IoGetDeviceObjectPointer(&sym, FILE_READ_DATA, &file, &dev);
        A690Log2("iommuatt open", (ULONG_PTR)st, (ULONG_PTR)dev);
        if (NT_SUCCESS(st) && dev) {
            found = dev;
            *OutFile = file;
            break;
        }
        RtlStringCchLengthW(cur, 0x800, &len);
        cur += len + 1;
    }
    ExFreePool(links);
    return found;
}

static VOID A690IommuAttachProbe(VOID)
{
    UNICODE_STRING fn;
    A690_PFN_GET_IOMMU_IFACE pfn;
    UCHAR iface[0x80];
    NTSTATUS st;
    PVOID dom = NULL;
    PFILE_OBJECT file = NULL;
    PDEVICE_OBJECT dev, pdo;
    static const ULONG ids[] = { 0x303000cu, 0x3030000u, 0u, 5u };
    UINT i;

    A690LogText("iommuatt probe start\r\n");
    RtlInitUnicodeString(&fn, L"IoGetIommuInterface");
    pfn = (A690_PFN_GET_IOMMU_IFACE)MmGetSystemRoutineAddress(&fn);
    if (!pfn) {
        A690LogText("iommuatt no fn\r\n");
        return;
    }
    RtlZeroMemory(iface, sizeof(iface));
    st = pfn(1u, iface);
    A690Log2("iommuatt iface st", (ULONG_PTR)st, 0);
    if (!NT_SUCCESS(st))
        return;

    st = ((A690_PFN_IOMMU_CREATEDOMAIN)((PULONG64)iface)[1])(TRUE, &dom);
    A690Log2("iommuatt createdomain", (ULONG_PTR)st, (ULONG_PTR)dom);
    if (!NT_SUCCESS(st) || !dom)
        return;

    dev = A690FindGpuPdo(&file);
    A690Log2("iommuatt gpu dev", (ULONG_PTR)dev, (ULONG_PTR)file);
    if (dev) {
        pdo = IoGetDeviceAttachmentBaseRef(dev);
        A690Log2("iommuatt gpu pdo", (ULONG_PTR)pdo, (ULONG_PTR)(dev == pdo));
        if (pdo) {
            for (i = 0; i < RTL_NUMBER_OF(ids); i++) {
                st = ((A690_PFN_IOMMU_ATTACH)((PULONG64)iface)[3])(dom, pdo, ids[i], 1);
                A690Log2("iommuatt attach id/st", ids[i], (ULONG_PTR)st);
                if (NT_SUCCESS(st)) {
                    st = ((A690_PFN_IOMMU_DETACH)((PULONG64)iface)[4])(dom, pdo, ids[i]);
                    A690Log2("iommuatt detach id/st", ids[i], (ULONG_PTR)st);
                }
            }
            {
                typedef NTSTATUS (NTAPI *A690_PFN_IOMMU_QUERY)(PDEVICE_OBJECT, PVOID, ULONG, PULONG);
                A690_PFN_IOMMU_QUERY fQuery = (A690_PFN_IOMMU_QUERY)((PULONG64)iface)[7];
                ULONG qids[64];
                ULONG rlen = 0;
                if (fQuery) {
                    RtlZeroMemory(qids, sizeof(qids));
                    st = fQuery(pdo, qids, sizeof(qids), &rlen);
                    A690Log2("iommuatt query st/rlen", (ULONG_PTR)st, rlen);
                    if (NT_SUCCESS(st)) {
                        UINT m, n = rlen / sizeof(ULONG);
                        if (n > 8) n = 8;
                        for (m = 0; m < n; m++)
                            A690Log2("iommuatt qid", m, qids[m]);
                        for (m = 0; m < n; m++) {
                            st = ((A690_PFN_IOMMU_ATTACH)((PULONG64)iface)[3])(dom, pdo, qids[m], 1);
                            A690Log2("iommuatt attach2 id/st", qids[m], (ULONG_PTR)st);
                            if (NT_SUCCESS(st))
                                ((A690_PFN_IOMMU_DETACH)((PULONG64)iface)[4])(dom, pdo, qids[m]);
                        }
                    }
                }
            }
            ObDereferenceObject(pdo);
        }
        ObDereferenceObject(file);
    }
    ((A690_PFN_IOMMU_DELETEDOMAIN)((PULONG64)iface)[2])(dom);
    A690LogText("iommuatt probe done\r\n");
}

/* Separate one-shot registry switch: Services\a690kmd\Parameters\IommuAttachProbe=1 */
static VOID A690MaybeIommuAttachProbe(VOID)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG v = 0;

    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = L"IommuAttachProbe";
    q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    if (!NT_SUCCESS(RtlQueryRegistryValues(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            q, NULL, NULL)) || v != 1) {
        return;
    }
    {
        ULONG zero = 0;
        (VOID)RtlWriteRegistryValue(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            L"IommuAttachProbe", REG_DWORD, &zero, sizeof(zero));
    }
    A690Log2("iommuatt flag consumed", v, 0);
    A690IommuAttachProbe();
}

/* ---- IOMMU EX (V2) probe: CreateDevice(ACPI config) + Detach/AttachDeviceEx ---- */
typedef struct _A690_IOMMU_DEV_CFG {
    LIST_ENTRY NextConfiguration;
    ULONG ConfigType; /* 1 = IommuDeviceCreationConfigTypeAcpi */
    union {
        struct { ULONG InputMappingBase; ULONG MappingsCount; } Acpi;
        PVOID DeviceId;
    };
} A690_IOMMU_DEV_CFG;

typedef NTSTATUS (NTAPI *A690_PFN_GET_IOMMU_IFACE_EX)(ULONG Version, ULONGLONG Flags, PVOID InterfaceOut);
typedef NTSTATUS (NTAPI *A690_PFN_CREATEDOMAINEX)(ULONG DomainType, ULONGLONG Flags, PVOID AllocCfg,
                                                  PVOID ReservedRegions, PVOID *DomainOut);
typedef NTSTATUS (NTAPI *A690_PFN_ATTACH_EX)(PVOID Domain, PVOID DmaDevice);
typedef NTSTATUS (NTAPI *A690_PFN_DETACH_EX)(PVOID DmaDevice);
typedef NTSTATUS (NTAPI *A690_PFN_CREATE_DEVICE)(PDEVICE_OBJECT DeviceObject, PVOID DeviceConfig, PVOID *DmaDeviceOut);
typedef NTSTATUS (NTAPI *A690_PFN_DELETE_DEVICE)(PVOID DmaDevice);

static VOID A690IommuExProbe(ULONG stage)
{
    UNICODE_STRING fn;
    A690_PFN_GET_IOMMU_IFACE_EX pfn;
    UCHAR buf[0x100];
    NTSTATUS st;
    PVOID dom = NULL, dmaDev = NULL;
    PFILE_OBJECT file = NULL;
    PDEVICE_OBJECT dev = NULL, pdo = NULL;

    A690LogText("iommuifex probe start\r\n");
    A690Log2("iommuifex stage", stage, 0);
    RtlInitUnicodeString(&fn, L"IoGetIommuInterfaceEx");
    pfn = (A690_PFN_GET_IOMMU_IFACE_EX)MmGetSystemRoutineAddress(&fn);
    A690Log2("iommuifex fn", (ULONG_PTR)pfn, 0);
    if (!pfn)
        return;
    RtlZeroMemory(buf, sizeof(buf));
    *(PULONG64)buf = 0xC0;
    st = pfn(2u, 0, buf);
    A690Log2("iommuifex status/ver", (ULONG_PTR)st, (ULONG_PTR)*(PULONG)(buf + 8));
    if (!NT_SUCCESS(st))
        return;
    A690Log2("iommuifex q[2]/q[3]", ((PULONG64)buf)[2], ((PULONG64)buf)[3]);
    A690Log2("iommuifex q[4]/q[5]", ((PULONG64)buf)[4], ((PULONG64)buf)[5]);
    A690Log2("iommuifex q[22]/q[23]", ((PULONG64)buf)[22], ((PULONG64)buf)[23]);
    if (stage < 2)
        return;

    st = ((A690_PFN_CREATEDOMAINEX)((PULONG64)buf)[2])(0u, 0, NULL, NULL, &dom);
    A690Log2("iommuifex createdomain", (ULONG_PTR)st, (ULONG_PTR)dom);
    if (!NT_SUCCESS(st) || !dom)
        return;
    if (stage < 3) {
        st = ((A690_PFN_IOMMU_DELETEDOMAIN)((PULONG64)buf)[3])(dom);
        A690Log2("iommuifex delete dom", (ULONG_PTR)st, 0);
        return;
    }

    dev = A690FindGpuPdo(&file);
    A690Log2("iommuifex gpu dev", (ULONG_PTR)dev, (ULONG_PTR)file);
    if (dev)
        pdo = IoGetDeviceAttachmentBaseRef(dev);
    A690Log2("iommuifex gpu pdo", (ULONG_PTR)pdo, 0);
    if (!pdo)
        return;

    {
        A690_IOMMU_DEV_CFG cfg;
        RtlZeroMemory(&cfg, sizeof(cfg));
        /* singly-listed config: self-linked head (a NULL Flink made the
         * IOMMU framework treat NULL as the next entry -> fault at +0x10) */
        InitializeListHead(&cfg.NextConfiguration);
        cfg.ConfigType = 1u;
        cfg.Acpi.InputMappingBase = 0x303000cu;
        cfg.Acpi.MappingsCount = 1u;
        st = ((A690_PFN_CREATE_DEVICE)((PULONG64)buf)[22])(pdo, &cfg, &dmaDev);
        A690Log2("iommuifex createdev", (ULONG_PTR)st, (ULONG_PTR)dmaDev);
        if (NT_SUCCESS(st) && dmaDev && stage >= 4) {
            st = ((A690_PFN_ATTACH_EX)((PULONG64)buf)[4])(dom, dmaDev);
            A690Log2("iommuifex attach", (ULONG_PTR)st, 0);
            if (!NT_SUCCESS(st)) {
                st = ((A690_PFN_DETACH_EX)((PULONG64)buf)[5])(dmaDev);
                A690Log2("iommuifex detach", (ULONG_PTR)st, 0);
                if (NT_SUCCESS(st)) {
                    st = ((A690_PFN_ATTACH_EX)((PULONG64)buf)[4])(dom, dmaDev);
                    A690Log2("iommuifex attach2", (ULONG_PTR)st, 0);
                    if (NT_SUCCESS(st)) {
                        st = ((A690_PFN_DETACH_EX)((PULONG64)buf)[5])(dmaDev);
                        A690Log2("iommuifex detach2", (ULONG_PTR)st, 0);
                    }
                }
            }
        }
        if (dmaDev) {
            st = ((A690_PFN_DELETE_DEVICE)((PULONG64)buf)[23])(dmaDev);
            A690Log2("iommuifex delete dev", (ULONG_PTR)st, 0);
        }
    }
    st = ((A690_PFN_IOMMU_DELETEDOMAIN)((PULONG64)buf)[3])(dom);
    A690Log2("iommuifex delete dom", (ULONG_PTR)st, 0);
    if (pdo)
        ObDereferenceObject(pdo);
    if (file)
        ObDereferenceObject(file);
    A690LogText("iommuifex probe done\r\n");
}

/* Separate one-shot registry switch: Services\a690kmd\Parameters\IommuExProbe=1 */
static VOID A690MaybeIommuExProbe(VOID)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG v = 0;

    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = L"IommuExProbe";
    q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    if (!NT_SUCCESS(RtlQueryRegistryValues(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            q, NULL, NULL)) || v == 0) {
        return;
    }
    {
        ULONG zero = 0;
        (VOID)RtlWriteRegistryValue(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            L"IommuExProbe", REG_DWORD, &zero, sizeof(zero));
    }
    A690Log2("iommuifex flag consumed", v, 0);
    A690IommuExProbe(v);
}

/* Separate one-shot registry switch: Services\a690kmd\Parameters\SosiProbe=1 */
static VOID A690MaybeSosiProbe(VOID)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG v = 0;

    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = L"SosiProbe";
    q[0].EntryContext = &v;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    if (!NT_SUCCESS(RtlQueryRegistryValues(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            q, NULL, NULL)) || v != 1) {
        return;
    }
    {
        ULONG zero = 0;
        (VOID)RtlWriteRegistryValue(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            L"SosiProbe", REG_DWORD, &zero, sizeof(zero));
    }
    A690Log2("sosi flag consumed", v, 0);
    A690SosiProbe();
}

static VOID A690ProbeGpu(VOID)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG probe = 0;
    PHYSICAL_ADDRESS pa;
    PUCHAR base;
    BOOLEAN powerOk = FALSE;

    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = L"ProbeGpu";
    q[0].EntryContext = &probe;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    if (!NT_SUCCESS(RtlQueryRegistryValues(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            q, NULL, NULL)) || probe == 0) {
        return;
    }
    if (probe >= 3) {
        /* One-shot: consume the flag BEFORE touching hardware, so a crash or hang
         * cannot re-trigger the bring-up on the next boot (no boot loop). */
        ULONG zero = 0;
        (VOID)RtlWriteRegistryValue(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            L"ProbeGpu", REG_DWORD, &zero, sizeof(zero));
        A690Log2("probe flag consumed", probe, 0);
    }
    if (probe >= 2) {
        powerOk = A690GpuPowerUp();
        A690Log2("gpu powerup ok", powerOk ? 1 : 0, probe);
    }
    if (probe >= 3) {
        /* 3 = SMMU setup only, 4 = SMMU + GMU boot, 5+ = full HFI start */
        ULONG phase = probe - 3u;
        BOOLEAN gmuOk = powerOk ? A690GmuStart(A690Log2, phase) : FALSE;
        A690Log2("gmu start ok", gmuOk ? 1 : 0, phase);
    }

    pa.QuadPart = A690_GPU_REG_PA;
    base = (PUCHAR)MmMapIoSpaceEx(pa, A690_GPU_REG_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (!base) {
        A690Log2("gpu probe map failed", 0, 0);
        return;
    }
    /* a6xx register map: offsets are dword indices (mesa a6xx.xml). */
    A690Log2("gpu probe rbbm_status",
             READ_REGISTER_ULONG((volatile ULONG *)(base + 0x0210u * 4u)),
             READ_REGISTER_ULONG((volatile ULONG *)(base + 0x0201u * 4u)));
    A690Log2("gpu probe vbif_version",
             READ_REGISTER_ULONG((volatile ULONG *)(base + 0x3000u * 4u)),
             READ_REGISTER_ULONG((volatile ULONG *)(base + 0x0211u * 4u)));
    MmUnmapIoSpace(base, A690_GPU_REG_SIZE);
    A690Log2("gpu probe done", 1, 0);
}

/*
 * Read-only display (MDSS/DPU) probe, gated by Parameters\ProbeDpu (one-shot).
 * SC8280XP addresses from sc8280xp.dtsi:
 *   mdss0 0x0AE00000 (0x1000), mdp 0x0AE01000 (0x8f000), vbif 0x0AEB0000 (0x3000)
 * dpu_kms.c reads the DPU hardware revision at mmio + 0x0.
 */
#define A690_DPU_MDSS_PA 0x0AE00000ULL
#define A690_DPU_MDP_PA  0x0AE01000ULL
#define A690_DPU_VBIF_PA 0x0AEB0000ULL
#define A690_DPU_DISPCC_PA 0x0AF00000ULL
#define A690_DPU_GCC_DISP_PA 0x00127000ULL   /* GCC 0x100000 + disp clock page 0x27000 */
#define A690_DPU_DSI0_PA 0x0AE94000ULL       /* dsi0 ctrl 0x0..0x400, phy 0x400, pll 0x900 */
#define A690_DPU_DSI1_PA 0x0AE96000ULL

#define A690_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

typedef struct _A690_REG_ENTRY {
    ULONG Off;
    const char *Name;
} A690_REG_ENTRY;

static VOID A690DumpRegTable(const char *prefix, volatile UCHAR *base,
                             const A690_REG_ENTRY *tbl, ULONG count)
{
    ULONG i;

    for (i = 0; i < count; i++) {
        char buf[160];
        RtlStringCbPrintfA(buf, sizeof(buf), "%s.%s %08x\r\n",
                           prefix, tbl[i].Name, A690Rr(base, tbl[i].Off));
        A690LogText(buf);
    }
}

/* --- read-only register lists (offsets from Linux sc8280xp sources) --- */
static const A690_REG_ENTRY g_A690DispccRegs[] = {
    { 0x3000, "gdscr" }, { 0x3004, "gds_hw" }, { 0x2000, "core_bcr" },
    { 0x200c, "mdp_cbcr" }, { 0x202c, "lut_cbcr" }, { 0x203c, "vsync_cbcr" },
    { 0x20bc, "ahb_cbcr" }, { 0x20f4, "mdp_rcg_cmd" }, { 0x20f8, "mdp_rcg_cfg" },
    { 0x20fc, "mdp_rcg_m" }, { 0x2100, "mdp_rcg_n" }, { 0x2364, "ahb_rcg_cmd" },
    { 0x2368, "ahb_rcg_cfg" }, { 0x2124, "vsync_rcg_cmd" },
    { 0x2128, "vsync_rcg_cfg" },
    { 0x0, "pll0_mode" }, { 0x4, "pll0_l" }, { 0x8, "pll0_cal" },
    { 0xc, "pll0_user" }, { 0x10, "pll0_user_u" }, { 0x14, "pll0_user_u1" },
    { 0x18, "pll0_cfg" }, { 0x30, "pll0_status" }, { 0x38, "pll0_opmode" },
    { 0x40, "pll0_alpha" },
    { 0x1000, "pll1_mode" }, { 0x1004, "pll1_l" }, { 0x100c, "pll1_user" },
    { 0x1030, "pll1_status" }, { 0x1038, "pll1_opmode" },
    { 0xa000, "int2_gdscr" },
    /* DSI clocks: byte0/1(+intf), pclk0/1, esc0/1 */
    { 0x2004, "pclk0_cbcr" }, { 0x2008, "pclk1_cbcr" },
    { 0x2044, "byte0_cbcr" }, { 0x2048, "byte0_intf_cbcr" },
    { 0x204c, "byte1_cbcr" }, { 0x2050, "byte1_intf_cbcr" },
    { 0x2054, "esc0_cbcr" }, { 0x2058, "esc1_cbcr" },
    { 0x20c4, "pclk0_rcg_cmd" }, { 0x20c8, "pclk0_rcg_cfg" },
    { 0x20cc, "pclk0_rcg_m" }, { 0x20d0, "pclk0_rcg_n" },
    { 0x20dc, "pclk1_rcg_cmd" }, { 0x20e0, "pclk1_rcg_cfg" },
    { 0x213c, "byte0_rcg_cmd" }, { 0x2140, "byte0_rcg_cfg" },
    { 0x2154, "byte0_div" }, { 0x2158, "byte1_rcg_cmd" },
    { 0x215c, "byte1_rcg_cfg" }, { 0x2170, "byte1_div" },
    { 0x2174, "esc0_rcg_cmd" }, { 0x2178, "esc0_rcg_cfg" },
    { 0x218c, "esc1_rcg_cmd" }, { 0x2190, "esc1_rcg_cfg" },
};

static const A690_REG_ENTRY g_A690GccDispRegs[] = {
    { 0x04, "disp_ahb" }, { 0x10, "disp_hf_axi" },
    { 0x18, "disp_sf_axi" }, { 0x28, "disp_xo" },
};

static const A690_REG_ENTRY g_A690MdssRegs[] = {
    { 0x0, "hw_version" }, { 0x58, "ubwc_dec_hw_version" },
    { 0x144, "ubwc_static" }, { 0x150, "ubwc_ctrl_2" },
    { 0x154, "ubwc_prediction" },
};

static const A690_REG_ENTRY g_A690MdpTopRegs[] = {
    { 0x004, "disp_intf_sel" }, { 0x010, "intr_en" }, { 0x028, "sspp_spare" },
    { 0x2f4, "split_en" }, { 0x2f8, "split_upper" }, { 0x3f0, "split_lower" },
    { 0x410, "out_ctl_0" }, { 0x450, "dce_sel" },
};

static const A690_REG_ENTRY g_A690CtlRegs[] = {
    { 0x000, "layer0" }, { 0x004, "layer1" }, { 0x008, "layer2" },
    { 0x00c, "layer3" }, { 0x010, "layer4" }, { 0x014, "top" },
    { 0x040, "layer_ext0" }, { 0x044, "layer_ext1" },
    { 0x070, "layer_ext2_0" }, { 0x074, "layer_ext2_1" },
    { 0x0a0, "layer_ext3_0" }, { 0x0a4, "layer_ext3_1" },
    { 0x0b8, "layer_ext4_0" }, { 0x0bc, "layer_ext4_1" },
    { 0x0e4, "m3d_active" }, { 0x0e8, "dsc_active" },
    { 0x0f4, "intf_active" }, { 0x0fc, "fetch_pipe_active" },
    { 0x12c, "pipe_active" },
    { 0x130, "layer_active" }, { 0x134, "intf_master" },
};

static const A690_REG_ENTRY g_A690LmRegs[] = {
    { 0x00, "op_mode" }, { 0x04, "out_size" },
    { 0x20, "blend0_op" }, { 0x24, "blend0_const_alpha" },
    { 0x28, "blend0_fg_alpha" }, { 0x2c, "blend0_bg_alpha" },
    { 0x08, "border_color_0" }, { 0x0c, "border_color_1" },
};

static const A690_REG_ENTRY g_A690PpRegs[] = {
    { 0x00, "tear_check_en" }, { 0x34, "fbc_mode" }, { 0xa0, "dsc_mode" },
};

static const A690_REG_ENTRY g_A690IntfRegs[] = {
    { 0x000, "timing_en" }, { 0x004, "config" }, { 0x008, "hsync_ctl" },
    { 0x00c, "vsync_period_f0" }, { 0x010, "vsync_period_f1" },
    { 0x014, "vsync_pulse_f0" }, { 0x01c, "disp_v_start" },
    { 0x024, "disp_v_end" }, { 0x02c, "active_v_start" },
    { 0x034, "active_v_end" }, { 0x03c, "disp_hctl" },
    { 0x040, "active_hctl" }, { 0x050, "polarity" }, { 0x060, "config2" },
    { 0x090, "panel_format" }, { 0x0a8, "frame_line_count_en" },
    { 0x25c, "intf_mux" },
};

/* DPU 8.0 (mdss_ver >= 7) uses the DSC 1.2 hw block (dpu_hw_dsc_1_2.c):
 * DCE base 0x80000; encoder sub-blocks +0x100 (DSC_0) / +0x200 (DSC_1);
 * control sub-blocks +0xF00 / +0xF80. */
static const A690_REG_ENTRY g_A690DscEncRegs[] = {
    { 0x00, "df_ctrl" }, { 0x04, "general_status" }, { 0x08, "hslice_status" },
    { 0x0c, "out_status" }, { 0x10, "int_stat" }, { 0x14, "int_clr" },
    { 0x18, "int_mask" }, { 0x30, "main_conf" }, { 0x34, "picture_size" },
    { 0x38, "slice_size" }, { 0x3c, "misc_size" }, { 0x40, "hrd_delays" },
    { 0x44, "rc_scale" }, { 0x48, "rc_scale_inc_dec" }, { 0x4c, "rc_offsets_1" },
    { 0x50, "rc_offsets_2" }, { 0x54, "rc_offsets_3" }, { 0x58, "rc_offsets_4" },
    { 0x5c, "flatness_qp" }, { 0x60, "rc_model_size" }, { 0x64, "rc_config" },
    { 0x68, "rc_buf_thresh_0" }, { 0x6c, "rc_buf_thresh_1" },
    { 0x70, "rc_buf_thresh_2" }, { 0x74, "rc_buf_thresh_3" },
    { 0x78, "rc_min_qp_0" }, { 0x7c, "rc_min_qp_1" }, { 0x80, "rc_min_qp_2" },
    { 0x84, "rc_max_qp_0" }, { 0x88, "rc_max_qp_1" }, { 0x8c, "rc_max_qp_2" },
    { 0x90, "rc_bpg_offsets_0" }, { 0x94, "rc_bpg_offsets_1" },
    { 0x98, "rc_bpg_offsets_2" },
};

static const A690_REG_ENTRY g_A690DscCtlRegs[] = {
    { 0x00, "dsc_ctl" }, { 0x04, "dsc_cfg" }, { 0x08, "data_in_swap" },
    { 0x0c, "clk_ctrl" },
};

static const A690_REG_ENTRY g_A690VbifRegs[] = {
    { 0x000, "version" }, { 0x008, "clk_force0" }, { 0x00c, "clk_force1" },
    { 0x020, "qos_remap00" }, { 0x0ac, "write_gather" },
    { 0x0b0, "in_rd_lim0" }, { 0x0d0, "out_rd_lim0" },
    { 0x160, "amemtype0" }, { 0x200, "xin_halt_ctrl0" },
};

static const A690_REG_ENTRY g_A690DsiRegs[] = {
    /* DSI 6G v2.x: registers sit at xml offset + 4 (DSI_6G_REG_SHIFT) */
    { 0x000, "6g_hw_version" }, { 0x004, "ctrl" }, { 0x010, "vid_cfg0" },
    { 0x020, "vid_cfg1" }, { 0x024, "active_h" }, { 0x028, "active_v" },
    { 0x02c, "total" }, { 0x030, "hsync" }, { 0x034, "vsync_hpos" },
    { 0x038, "vsync_vpos" }, { 0x03c, "cmd_dma_ctrl" },
    { 0x040, "cmd_cfg0" }, { 0x044, "cmd_cfg1" }, { 0x084, "trig_ctrl" },
    { 0x0a8, "lane_status" }, { 0x0ac, "lane_ctrl" },
    { 0x0b0, "lane_swap" }, { 0x0c4, "clkout_timing" },
    { 0x0cc, "eot_packet_ctrl" }, { 0x10c, "err_int_mask0" },
    { 0x110, "intr_ctrl" }, { 0x118, "reset" }, { 0x11c, "clk_ctrl" },
    { 0x120, "clk_status" }, { 0x12c, "phy_reset" }, { 0x180, "t_clk_pre_ext" },
    { 0x1b8, "cmd_mdp_ctrl2" }, { 0x1f4, "version" }, { 0x2a0, "vid_comp" },
};

static const A690_REG_ENTRY g_A690DsiPhyRegs[] = {
    { 0x000, "rev0" }, { 0x010, "clk_cfg0" }, { 0x024, "ctrl_0" },
    { 0x034, "lane_cfg0" }, { 0x03c, "pll_cntrl" },
};

static const A690_REG_ENTRY g_A690DsiPllRegs[] = {
    { 0x024, "feedback_divider" }, { 0x028, "system_muxes" },
    { 0x030, "cmode" }, { 0x040, "pll_cntrl" }, { 0x0a8, "outdiv" },
};

typedef struct _A690_MDSS_SET {
    const char *Name;
    ULONG_PTR MdssPa, MdpPa, VbifPa, DispccPa, Dsi0Pa, Dsi1Pa;
} A690_MDSS_SET;

/* SC8280XP has two display subsystems: mdss0 (0x0AE00000) is the one QCDX
 * drives; mdss1 (0x22000000) is power-gated on this machine and reading its
 * registers hangs the SoC (observed hard reset 2026-12-17). Probe mdss0 only. */
static const A690_MDSS_SET g_A690MdssSets[] = {
    { "mdss0", 0x0AE00000ULL, 0x0AE01000ULL, 0x0AEB0000ULL, 0x0AF00000ULL,
      0x0AE94000ULL, 0x0AE96000ULL },
};

static VOID A690DumpMdssSet(const A690_MDSS_SET *set)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *mdp = NULL, *vbif = NULL, *mdss = NULL;
    volatile UCHAR *dispcc = NULL, *dsi0 = NULL, *dsi1 = NULL;
    ULONG i;
    char pfx[32];

    pa.QuadPart = set->MdpPa;
    mdp = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x90000u, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = set->VbifPa;
    vbif = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x3000u, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = set->MdssPa;
    mdss = (volatile UCHAR *)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = set->DispccPa;
    dispcc = (volatile UCHAR *)MmMapIoSpaceEx(pa, 0x20000u, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = set->Dsi0Pa;
    dsi0 = (volatile UCHAR *)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = set->Dsi1Pa;
    dsi1 = (volatile UCHAR *)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    A690Log2("mdss maps", (ULONG_PTR)(mdp != NULL) | ((ULONG_PTR)(vbif != NULL) << 1) |
             ((ULONG_PTR)(mdss != NULL) << 2) | ((ULONG_PTR)(dispcc != NULL) << 3) |
             ((ULONG_PTR)(dsi0 != NULL) << 4) | ((ULONG_PTR)(dsi1 != NULL) << 5), 0);

    if (dispcc) {
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.dispcc", set->Name);
        A690DumpRegTable(pfx, dispcc, g_A690DispccRegs, A690_ARRAY_SIZE(g_A690DispccRegs));
    }
    if (mdss) {
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.mdss", set->Name);
        A690DumpRegTable(pfx, mdss, g_A690MdssRegs, A690_ARRAY_SIZE(g_A690MdssRegs));
    }
    if (mdp) {
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.top", set->Name);
        A690DumpRegTable(pfx, mdp, g_A690MdpTopRegs, A690_ARRAY_SIZE(g_A690MdpTopRegs));
        for (i = 0; i < 6; i++) {
            RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.ctl%u", set->Name, i);
            A690DumpRegTable(pfx, mdp + 0x15000u + i * 0x1000u, g_A690CtlRegs,
                             A690_ARRAY_SIZE(g_A690CtlRegs));
        }
        for (i = 0; i < 6; i++) {
            RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.lm%u", set->Name, i);
            A690DumpRegTable(pfx, mdp + 0x44000u + i * 0x1000u, g_A690LmRegs,
                             A690_ARRAY_SIZE(g_A690LmRegs));
        }
        for (i = 0; i < 6; i++) {
            RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.pp%u", set->Name, i);
            A690DumpRegTable(pfx, mdp + 0x69000u + i * 0x1000u, g_A690PpRegs,
                             A690_ARRAY_SIZE(g_A690PpRegs));
        }
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.intf1", set->Name);
        A690DumpRegTable(pfx, mdp + 0x35000u, g_A690IntfRegs, A690_ARRAY_SIZE(g_A690IntfRegs));
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.intf2", set->Name);
        A690DumpRegTable(pfx, mdp + 0x36000u, g_A690IntfRegs, A690_ARRAY_SIZE(g_A690IntfRegs));
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.dsc0e", set->Name);
        A690DumpRegTable(pfx, mdp + 0x80000u + 0x100u, g_A690DscEncRegs,
                         A690_ARRAY_SIZE(g_A690DscEncRegs));
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.dsc1e", set->Name);
        A690DumpRegTable(pfx, mdp + 0x80000u + 0x200u, g_A690DscEncRegs,
                         A690_ARRAY_SIZE(g_A690DscEncRegs));
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.dsc0c", set->Name);
        A690DumpRegTable(pfx, mdp + 0x80000u + 0xf00u, g_A690DscCtlRegs,
                         A690_ARRAY_SIZE(g_A690DscCtlRegs));
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.dsc1c", set->Name);
        A690DumpRegTable(pfx, mdp + 0x80000u + 0xf80u, g_A690DscCtlRegs,
                         A690_ARRAY_SIZE(g_A690DscCtlRegs));
    }
    if (vbif) {
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.vbif", set->Name);
        A690DumpRegTable(pfx, vbif, g_A690VbifRegs, A690_ARRAY_SIZE(g_A690VbifRegs));
    }
    if (dsi0) {
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.dsi0", set->Name);
        A690DumpRegTable(pfx, dsi0, g_A690DsiRegs, A690_ARRAY_SIZE(g_A690DsiRegs));
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.phy0", set->Name);
        A690DumpRegTable(pfx, dsi0 + 0x400u, g_A690DsiPhyRegs, A690_ARRAY_SIZE(g_A690DsiPhyRegs));
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.pll0", set->Name);
        A690DumpRegTable(pfx, dsi0 + 0x900u, g_A690DsiPllRegs, A690_ARRAY_SIZE(g_A690DsiPllRegs));
    }
    if (dsi1) {
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.dsi1", set->Name);
        A690DumpRegTable(pfx, dsi1, g_A690DsiRegs, A690_ARRAY_SIZE(g_A690DsiRegs));
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.phy1", set->Name);
        A690DumpRegTable(pfx, dsi1 + 0x400u, g_A690DsiPhyRegs, A690_ARRAY_SIZE(g_A690DsiPhyRegs));
        RtlStringCbPrintfA(pfx, sizeof(pfx), "%s.pll1", set->Name);
        A690DumpRegTable(pfx, dsi1 + 0x900u, g_A690DsiPllRegs, A690_ARRAY_SIZE(g_A690DsiPllRegs));
    }

    if (mdp) MmUnmapIoSpace((PVOID)mdp, 0x90000u);
    if (vbif) MmUnmapIoSpace((PVOID)vbif, 0x3000u);
    if (mdss) MmUnmapIoSpace((PVOID)mdss, PAGE_SIZE);
    if (dispcc) MmUnmapIoSpace((PVOID)dispcc, 0x20000u);
    if (dsi0) MmUnmapIoSpace((PVOID)dsi0, PAGE_SIZE);
    if (dsi1) MmUnmapIoSpace((PVOID)dsi1, PAGE_SIZE);
}

static VOID A690ProbeDpuDump(VOID)
{
    PHYSICAL_ADDRESS pa;
    volatile UCHAR *gcc = NULL;
    ULONG i;
    char buf[160];

    pa.QuadPart = A690_DPU_GCC_DISP_PA;
    gcc = (volatile UCHAR *)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (gcc) {
        A690DumpRegTable("gccdisp", gcc, g_A690GccDispRegs,
                         A690_ARRAY_SIZE(g_A690GccDispRegs));
        MmUnmapIoSpace((PVOID)gcc, PAGE_SIZE);
    }
    for (i = 0; i < A690_ARRAY_SIZE(g_A690MdssSets); i++)
        A690DumpMdssSet(&g_A690MdssSets[i]);
    RtlStringCbPrintfA(buf, sizeof(buf), "dpdump done\r\n");
    A690LogText(buf);
}

static VOID A690ProbeDpu(VOID)
{
    RTL_QUERY_REGISTRY_TABLE q[2];
    ULONG probe = 0;
    PHYSICAL_ADDRESS pa;
    PUCHAR mdp = NULL, mdss = NULL;

    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_TYPECHECK;
    q[0].Name = L"ProbeDpu";
    q[0].EntryContext = &probe;
    q[0].DefaultType = (REG_DWORD << RTL_QUERY_REGISTRY_TYPECHECK_SHIFT) | REG_NONE;
    if (!NT_SUCCESS(RtlQueryRegistryValues(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            q, NULL, NULL)) || probe == 0) {
        return;
    }
    /* one-shot: consume the flag BEFORE touching hardware */
    {
        ULONG zero = 0;
        (VOID)RtlWriteRegistryValue(
            RTL_REGISTRY_ABSOLUTE,
            L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\a690kmd\\Parameters",
            L"ProbeDpu", REG_DWORD, &zero, sizeof(zero));
        A690Log2("dpu probe flag consumed", probe, 0);
    }

    pa.QuadPart = A690_DPU_MDP_PA;
    mdp = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (mdp) {
        A690Log2("dpu probe mdp_rev",
                 READ_REGISTER_ULONG((volatile ULONG *)(mdp + 0x0)),
                 READ_REGISTER_ULONG((volatile ULONG *)(mdp + 0x4)));
        MmUnmapIoSpace(mdp, PAGE_SIZE);
    } else {
        A690Log2("dpu probe mdp map failed", 0, 0);
    }

    pa.QuadPart = A690_DPU_MDSS_PA;
    mdss = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (mdss) {
        A690Log2("dpu probe mdss dwords",
                 READ_REGISTER_ULONG((volatile ULONG *)(mdss + 0x0)),
                 READ_REGISTER_ULONG((volatile ULONG *)(mdss + 0x4)));
        MmUnmapIoSpace(mdss, PAGE_SIZE);
    }
    A690Log2("dpu probe done", probe, 0);

    if (probe >= 2)
        A690ProbeDpuDump();

    /* 3 = read-only dry run of the mdss0 power/clock plan, 4 = apply + dump */
    if (probe == 3)
        A690DispPowerUp(FALSE, A690Log2);
    else if (probe == 4)
        A690DispPowerUp(TRUE, A690Log2);

    /* 5 = read-only DPU sub-block plan verify (CTL/LM/INTF/DSC/PP)
     * 6 = write plan (no flush), 7 = write plan + CTL flush/start */
    if (probe == 8)
        A690DpuDumpSspp(A690Log2);
    else if (probe == 12)
        A690DsiDumpPhy(A690Log2);
    else if (probe == 13)
        A690DsiPhyProgram(0, A690Log2);
    else if (probe == 14)
        A690DsiPhyProgram(A690_DSI_PROG_WRITE | A690_DSI_PROG_FORCE, A690Log2);
    else if (probe == 15)
        A690DispDsiClocks(FALSE, A690Log2);
    else if (probe == 16)
        A690DispDsiClocks(TRUE, A690Log2);
    else if (probe == 20)
        A690DisplayBringUp(TRUE, A690Log2);
    else if (probe == 10)
        A690DsiProgram(0, A690Log2);
    else if (probe == 11)
        A690DsiProgram(A690_DSI_PROG_WRITE | A690_DSI_PROG_FORCE, A690Log2);
    else if (probe == 5)
        A690DpuProgram(0, A690Log2);
    else if (probe == 6)
        A690DpuProgram(A690_DPU_PROG_WRITE | A690_DPU_PROG_FORCE, A690Log2);
    else if (probe >= 7) {
        A690DispPowerUp(TRUE, A690Log2);
        A690DpuProgram(A690_DPU_PROG_WRITE | A690_DPU_PROG_FLUSH |
                       A690_DPU_PROG_FORCE, A690Log2);
    } else if (probe >= 4) {
        A690DispPowerUp(TRUE, A690Log2);
    }
}

typedef struct _A690_ADAPTER {
    DXGKRNL_INTERFACE Dxgk;
    DXGK_START_INFO StartInfo;
    PDEVICE_OBJECT Pdo;
    BOOLEAN Started;
    BOOLEAN TrialSkip;   /* too many failed trial boots: skip risky init */
    ULONG TrialAttempt;
} A690_ADAPTER, *PA690_ADAPTER;

typedef struct _A690_DUMMY {
    ULONG Tag;
} A690_DUMMY, *PA690_DUMMY;

static NTSTATUS APIENTRY A690AddDevice(PDEVICE_OBJECT pdo, PVOID *ctx)
{
    A690Log2("AddDevice pdo", (ULONG_PTR)pdo, 0);
    PA690_ADAPTER a = (PA690_ADAPTER)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*a), A690_TAG);
    if (!a)
        return STATUS_NO_MEMORY;
    RtlZeroMemory(a, sizeof(*a));
    a->Pdo = pdo;
    *ctx = a;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690StartDevice(PVOID ctx, PDXGK_START_INFO start,
                                         PDXGKRNL_INTERFACE dxgk,
                                         PULONG sources, PULONG children)
{
    PA690_ADAPTER a = (PA690_ADAPTER)ctx;
    A690Log2("StartDevice ver", dxgk ? dxgk->Version : 0, start ? start->AdapterLuid.LowPart : 0);
    a->StartInfo = *start;
    a->Dxgk = *dxgk;
    *sources = 1;   /* display-capable adapter (1 source, 1 child) */
    *children = 1;
    a->Started = TRUE;

    /* Trial accounting: must run before any hardware work. */
    if (A690TestGetDword(L"PendingRevert", 0) == 1) {
        ULONG att = A690TestGetDword(L"BootAttempts", 0) + 1;
        A690TestSetDword(L"BootAttempts", att);
        A690TestSetDword(L"BootOk", 0);
        a->TrialAttempt = att;
        if (att > A690_TRIAL_MAX_ATTEMPTS) {
            a->TrialSkip = TRUE;
            A690Log2("trial limit reached, skip risky init", att, 0);
        } else {
            A690Log2("trial attempt", att, 0);
        }
    }

    A690ProbeGpu();
    A690ProbeDpu();
    A690MaybeSmmuIfProbe();
    A690MaybeSosiProbe();
    A690MaybeIoctlProbe();
    A690MaybeIommuProbe();
    A690MaybeIommuAttachProbe();
    A690MaybeIommuExProbe();

    /* Real display bring-up when explicitly enabled (trial mode):
     * Parameters\BringUp=1. Skipped when trial attempts were exhausted. */
    if (A690ParamGetDword(L"BringUp", 0) == 1) {
        if (a->TrialSkip) {
            A690Log2("bringup skipped (trial limit)", a->TrialAttempt, 0);
        } else {
            (VOID)A690DisplayBringUp(TRUE, A690Log2);
            if (A690ParamGetDword(L"DpuFlush", 0) == 1) {
                /* VIG0+VIG1 flush bits (CTL_FLUSH bit0/bit1) */
                (VOID)A690DpuFlushStart(0x3u, A690Log2);
            }
            if (A690ParamGetDword(L"SolidFill", 0) == 1) {
                /* left half red, right half blue; alpha=0xff like Linux
                 * _dpu_plane_color_fill: (color & 0xFFFFFF) | (alpha << 24) */
                (VOID)A690DpuSolidFill(0xffff0000u, 0xff0000ffu, A690Log2);
            }
            if (A690ParamGetDword(L"ScanTest", 0) == 1)
                (VOID)A690DpuMemScanTest(A690Log2);
        }
    }
    A690Log2("StartDevice done", a->StartInfo.AdapterLuid.LowPart, 0);
    if (A690TestGetDword(L"PendingRevert", 0) == 1) {
        A690TestSetDword(L"BootOk", 1);
        A690Log2("trial BootOk", a->TrialAttempt, a->TrialSkip);
    }
    DbgPrint("A690KMD: WDDM adapter started (LUID=%08x:%08x)\n",
             start->AdapterLuid.HighPart, start->AdapterLuid.LowPart);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690StopDevice(PVOID ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690RemoveDevice(PVOID ctx)
{
    PA690_ADAPTER a = (PA690_ADAPTER)ctx;
    if (a)
        ExFreePoolWithTag(a, A690_TAG);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690DispatchIoRequest(PVOID ctx, ULONG source,
                                               PVIDEO_REQUEST_PACKET vrp)
{
    UNREFERENCED_PARAMETER(ctx);
    UNREFERENCED_PARAMETER(source);
    UNREFERENCED_PARAMETER(vrp);
    return STATUS_SUCCESS;
}

static BOOLEAN APIENTRY A690InterruptRoutine(PVOID ctx, ULONG message)
{
    UNREFERENCED_PARAMETER(ctx);
    UNREFERENCED_PARAMETER(message);
    return FALSE;
}

static VOID APIENTRY A690DpcRoutine(PVOID ctx)
{
    UNREFERENCED_PARAMETER(ctx);
}

static NTSTATUS APIENTRY A690QueryChildRelations(PVOID ctx,
                                                 PDXGK_CHILD_DESCRIPTOR rel,
                                                 ULONG size)
{
    UNREFERENCED_PARAMETER(ctx);
    A690Log2("QueryChildRelations size", size, 0);
    if (!rel || size < sizeof(DXGK_CHILD_DESCRIPTOR))
        return STATUS_SUCCESS;
    RtlZeroMemory(rel, size);
    rel[0].ChildDeviceType = TypeVideoOutput;
    rel[0].ChildCapabilities.HpdAwareness = HpdAwarenessAlwaysConnected;
    rel[0].ChildCapabilities.Type.VideoOutput.InterfaceTechnology = D3DKMDT_VOT_INTERNAL;
    rel[0].ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;
    rel[0].ChildCapabilities.Type.VideoOutput.SupportsSdtvModes = FALSE;
    rel[0].AcpiUid = 0;
    rel[0].ChildUid = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690QueryChildStatus(PVOID ctx, PDXGK_CHILD_STATUS status,
                                              BOOLEAN nonDestructive)
{
    UNREFERENCED_PARAMETER(ctx);
    UNREFERENCED_PARAMETER(nonDestructive);
    if (!status)
        return STATUS_INVALID_PARAMETER;
    A690Log2("QueryChildStatus type/uid", status->Type, status->ChildUid);
    if (status->Type == StatusConnection) {
        status->HotPlug.Connected = TRUE;
        return STATUS_SUCCESS;
    }
    if (status->Type == StatusRotation) {
        status->Rotation.Angle = 0;
        return STATUS_SUCCESS;
    }
    return STATUS_SUCCESS;
}

/* ---------- minimal display capability: VidPN DDIs ---------- */
#define A690_DISP_W 1920u
#define A690_DISP_H 1200u
#define A690_DISP_HZ 60u

static VOID A690FillSignal(D3DKMDT_VIDEO_SIGNAL_INFO *s)
{
    RtlZeroMemory(s, sizeof(*s));
    s->VideoStandard = D3DKMDT_VSS_OTHER;
    s->TotalSize.cx = A690_DISP_W;
    s->TotalSize.cy = A690_DISP_H;
    s->ActiveSize = s->TotalSize;
    s->VSyncFreq.Numerator = A690_DISP_HZ;
    s->VSyncFreq.Denominator = 1;
    s->HSyncFreq.Numerator = A690_DISP_HZ * A690_DISP_H;
    s->HSyncFreq.Denominator = 1;
    s->PixelRate = (SIZE_T)A690_DISP_W * A690_DISP_H * A690_DISP_HZ;
    s->ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
}

static BOOLEAN A690SourcePinned(const DXGK_VIDPN_INTERFACE *vi, D3DKMDT_HVIDPN vidpn,
                                D3DDDI_VIDEO_PRESENT_SOURCE_ID src)
{
    D3DKMDT_HVIDPNSOURCEMODESET hs;
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *si;
    const D3DKMDT_VIDPN_SOURCE_MODE *pin = NULL;
    BOOLEAN pinned = FALSE;

    if (!NT_SUCCESS(vi->pfnAcquireSourceModeSet(vidpn, src, &hs, &si)))
        return FALSE;
    if (NT_SUCCESS(si->pfnAcquirePinnedModeInfo(hs, &pin)) && pin) {
        pinned = TRUE;
        si->pfnReleaseModeInfo(hs, pin);
    }
    vi->pfnReleaseSourceModeSet(vidpn, hs);
    return pinned;
}

static BOOLEAN A690TargetPinned(const DXGK_VIDPN_INTERFACE *vi, D3DKMDT_HVIDPN vidpn,
                                D3DDDI_VIDEO_PRESENT_TARGET_ID tgt)
{
    D3DKMDT_HVIDPNTARGETMODESET ht;
    const DXGK_VIDPNTARGETMODESET_INTERFACE *ti;
    const D3DKMDT_VIDPN_TARGET_MODE *pin = NULL;
    BOOLEAN pinned = FALSE;

    if (!NT_SUCCESS(vi->pfnAcquireTargetModeSet(vidpn, tgt, &ht, &ti)))
        return FALSE;
    if (NT_SUCCESS(ti->pfnAcquirePinnedModeInfo(ht, &pin)) && pin) {
        pinned = TRUE;
        ti->pfnReleaseModeInfo(ht, pin);
    }
    vi->pfnReleaseTargetModeSet(vidpn, ht);
    return pinned;
}

static NTSTATUS A690AssignSourceMode(const DXGK_VIDPN_INTERFACE *vi, D3DKMDT_HVIDPN vidpn,
                                     D3DDDI_VIDEO_PRESENT_SOURCE_ID src)
{
    D3DKMDT_HVIDPNSOURCEMODESET hs;
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *si;
    D3DKMDT_VIDPN_SOURCE_MODE *m;
    NTSTATUS st;

    st = vi->pfnCreateNewSourceModeSet(vidpn, src, &hs, &si);
    if (!NT_SUCCESS(st))
        return st;
    st = si->pfnCreateNewModeInfo(hs, &m);
    if (!NT_SUCCESS(st)) {
        vi->pfnReleaseSourceModeSet(vidpn, hs);
        return st;
    }
    m->Type = D3DKMDT_RMT_GRAPHICS;
    m->Format.Graphics.PrimSurfSize.cx = A690_DISP_W;
    m->Format.Graphics.PrimSurfSize.cy = A690_DISP_H;
    m->Format.Graphics.VisibleRegionSize = m->Format.Graphics.PrimSurfSize;
    m->Format.Graphics.Stride = A690_DISP_W * 4u;
    m->Format.Graphics.PixelFormat = D3DDDIFMT_A8R8G8B8;
    m->Format.Graphics.ColorBasis = D3DKMDT_CB_SRGB;
    m->Format.Graphics.PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;
    st = si->pfnAddMode(hs, m);
    if (!NT_SUCCESS(st)) {
        si->pfnReleaseModeInfo(hs, m);
        vi->pfnReleaseSourceModeSet(vidpn, hs);
        return st;
    }
    st = vi->pfnAssignSourceModeSet(vidpn, src, hs);
    if (!NT_SUCCESS(st))
        vi->pfnReleaseSourceModeSet(vidpn, hs);
    return st;
}

static NTSTATUS A690AssignTargetMode(const DXGK_VIDPN_INTERFACE *vi, D3DKMDT_HVIDPN vidpn,
                                     D3DDDI_VIDEO_PRESENT_TARGET_ID tgt)
{
    D3DKMDT_HVIDPNTARGETMODESET ht;
    const DXGK_VIDPNTARGETMODESET_INTERFACE *ti;
    D3DKMDT_VIDPN_TARGET_MODE *m;
    NTSTATUS st;

    st = vi->pfnCreateNewTargetModeSet(vidpn, tgt, &ht, &ti);
    if (!NT_SUCCESS(st))
        return st;
    st = ti->pfnCreateNewModeInfo(ht, &m);
    if (!NT_SUCCESS(st)) {
        vi->pfnReleaseTargetModeSet(vidpn, ht);
        return st;
    }
    A690FillSignal(&m->VideoSignalInfo);
    m->Preference = D3DKMDT_MP_PREFERRED;
    st = ti->pfnAddMode(ht, m);
    if (!NT_SUCCESS(st)) {
        ti->pfnReleaseModeInfo(ht, m);
        vi->pfnReleaseTargetModeSet(vidpn, ht);
        return st;
    }
    st = vi->pfnAssignTargetModeSet(vidpn, tgt, ht);
    if (!NT_SUCCESS(st))
        vi->pfnReleaseTargetModeSet(vidpn, ht);
    return st;
}

static NTSTATUS APIENTRY A690IsSupportedVidPn(HANDLE hAdapter, DXGKARG_ISSUPPORTEDVIDPN *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("IsSupportedVidPn", 0, 0);
    p->IsVidPnSupported = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690RecommendFunctionalVidPn(HANDLE hAdapter,
    const DXGKARG_RECOMMENDFUNCTIONALVIDPN *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    A690Log2("RecommendFunctionalVidPn", 0, 0);
    return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}

static NTSTATUS APIENTRY A690EnumVidPnCofuncModality(HANDLE hAdapter,
                                                     const DXGKARG_ENUMVIDPNCOFUNCMODALITY *p)
{
    PA690_ADAPTER a = (PA690_ADAPTER)hAdapter;
    const DXGK_VIDPN_INTERFACE *vi = NULL;
    D3DKMDT_HVIDPNTOPOLOGY ht = NULL;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *ti = NULL;
    const D3DKMDT_VIDPN_PRESENT_PATH *path = NULL, *next = NULL;
    NTSTATUS st;

    A690Log2("EnumVidPnCofuncModality pivot", p->EnumPivotType, 0);
    st = a->Dxgk.DxgkCbQueryVidPnInterface(p->hConstrainingVidPn,
                                           DXGK_VIDPN_INTERFACE_VERSION_V1, &vi);
    if (!NT_SUCCESS(st))
        return st;
    st = vi->pfnGetTopology(p->hConstrainingVidPn, &ht, &ti);
    if (!NT_SUCCESS(st))
        return st;
    st = ti->pfnAcquireFirstPathInfo(ht, &path);
    while (NT_SUCCESS(st) && path) {
        D3DDDI_VIDEO_PRESENT_SOURCE_ID src = path->VidPnSourceId;
        D3DDDI_VIDEO_PRESENT_TARGET_ID tgt = path->VidPnTargetId;
        if (!A690SourcePinned(vi, p->hConstrainingVidPn, src))
            (VOID)A690AssignSourceMode(vi, p->hConstrainingVidPn, src);
        if (!A690TargetPinned(vi, p->hConstrainingVidPn, tgt))
            (VOID)A690AssignTargetMode(vi, p->hConstrainingVidPn, tgt);
        st = ti->pfnAcquireNextPathInfo(ht, path, &next);
        ti->pfnReleasePathInfo(ht, path);
        path = NT_SUCCESS(st) ? next : NULL;
    }
    if (st == STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET ||
        st == STATUS_GRAPHICS_DATASET_IS_EMPTY)
        st = STATUS_SUCCESS;
    if (!NT_SUCCESS(st))
        st = STATUS_SUCCESS;
    return st;
}

static NTSTATUS APIENTRY A690SetVidPnSourceAddress(HANDLE hAdapter,
                                                   const DXGKARG_SETVIDPNSOURCEADDRESS *p)
{
    PA690_ADAPTER a = (PA690_ADAPTER)hAdapter;
    UNREFERENCED_PARAMETER(a);
    A690Log2("SetVidPnSourceAddress addr", (ULONG_PTR)p->PrimaryAddress.QuadPart,
             (ULONG_PTR)p->PrimarySegment);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690SetVidPnSourceVisibility(HANDLE hAdapter,
                                                      const DXGKARG_SETVIDPNSOURCEVISIBILITY *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("SetVidPnSourceVisibility", p->VidPnSourceId, p->Visible);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690CommitVidPn(HANDLE hAdapter,
                                         const DXGKARG_COMMITVIDPN *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("CommitVidPn", p->AffectedVidPnSourceId, (ULONG_PTR)p->hPrimaryAllocation);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690UpdateActiveVidPnPresentPath(HANDLE hAdapter,
    const DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    A690Log2("UpdateActiveVidPnPresentPath", 0, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690RecommendMonitorModes(HANDLE hAdapter,
                                                   const DXGKARG_RECOMMENDMONITORMODES *p)
{
    D3DKMDT_MONITOR_SOURCE_MODE *m;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("RecommendMonitorModes", p->VideoPresentTargetId, 0);
    st = p->pMonitorSourceModeSetInterface->pfnCreateNewModeInfo(p->hMonitorSourceModeSet, &m);
    A690Log2("RecommendMonitorModes create st", (ULONG_PTR)st, (ULONG_PTR)m);
    if (!NT_SUCCESS(st))
        return st;
    A690FillSignal(&m->VideoSignalInfo);
    m->ColorBasis = D3DKMDT_CB_SRGB;
    m->ColorCoeffDynamicRanges.FirstChannel = 8;
    m->ColorCoeffDynamicRanges.SecondChannel = 8;
    m->ColorCoeffDynamicRanges.ThirdChannel = 8;
    m->ColorCoeffDynamicRanges.FourthChannel = 8;
    m->Origin = D3DKMDT_MCO_DRIVER;
    m->Preference = D3DKMDT_MP_PREFERRED;
    st = p->pMonitorSourceModeSetInterface->pfnAddMode(p->hMonitorSourceModeSet, m);
    A690Log2("RecommendMonitorModes add st", (ULONG_PTR)st, 0);
    if (!NT_SUCCESS(st)) {
        p->pMonitorSourceModeSetInterface->pfnReleaseModeInfo(p->hMonitorSourceModeSet, m);
        if (st == STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)
            st = STATUS_SUCCESS;
    }
    return st;
}

static NTSTATUS APIENTRY A690RecommendVidPnTopology(HANDLE hAdapter,
    const DXGKARG_RECOMMENDVIDPNTOPOLOGY *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    A690Log2("RecommendVidPnTopology", 0, 0);
    return STATUS_GRAPHICS_NO_RECOMMENDED_VIDPN_TOPOLOGY;
}

static NTSTATUS APIENTRY A690GetScanLine(HANDLE hAdapter, DXGKARG_GETSCANLINE *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("GetScanLine target", p->VidPnTargetId, 0);
    p->InVerticalBlank = FALSE;
    p->ScanLine = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690QueryVidPnHWCapability(HANDLE hAdapter,
                                                    DXGKARG_QUERYVIDPNHWCAPABILITY *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("QueryVidPnHWCapability", p->SourceId, p->TargetId);
    RtlZeroMemory(&p->VidPnHWCaps, sizeof(p->VidPnHWCaps));
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690SetPointerPosition(HANDLE hAdapter,
                                                const DXGKARG_SETPOINTERPOSITION *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("SetPointerPosition", p->VidPnSourceId, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690SetPointerShape(HANDLE hAdapter,
                                             const DXGKARG_SETPOINTERSHAPE *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("SetPointerShape", p ? (ULONG_PTR)p->Width : 0, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690QueryDeviceDescriptor(PVOID ctx, ULONG childUid,
                                                   PDXGK_DEVICE_DESCRIPTOR desc)
{
    UNREFERENCED_PARAMETER(ctx);
    A690Log2("QueryDeviceDescriptor uid/desc", childUid, (ULONG_PTR)desc);
    return STATUS_MONITOR_NO_DESCRIPTOR;
}

/* WDDM 2.1+ required display DDI: report static per-monitor link capabilities.
 * dxgkrnl's DXGMONITOR::_UpdateLinkInfo calls this during start (via
 * KernelDriver::UpdateMonitorLinkInfo); missing -> STATUS_NOT_SUPPORTED ->
 * DpiFdoInvalidateChildRelations -> DpiFdoCreateRelatedObjectsFailed (reason 11). */
static NTSTATUS APIENTRY A690UpdateMonitorLinkInfo(HANDLE hAdapter,
    DXGKARG_UPDATEMONITORLINKINFO *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("UpdateMonitorLinkInfo target", p ? p->VideoPresentTargetId : 0, 0);
    if (!p)
        return STATUS_INVALID_PARAMETER;
    /* keep OS-provided UsageHints; report no optional capabilities */
    p->MonitorLinkInfo.Capabilities.Value = 0;
    p->MonitorLinkInfo.DitheringSupport.Value = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690SetPowerState(PVOID ctx, ULONG uid,
                                           DEVICE_POWER_STATE state,
                                           POWER_ACTION action)
{
    UNREFERENCED_PARAMETER(ctx);
    UNREFERENCED_PARAMETER(action);
    A690Log2("SetPowerState uid/state", uid, state);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690NotifyAcpiEvent(PVOID ctx, DXGK_EVENT_TYPE type,
                                             ULONG event, PVOID arg,
                                             PULONG req)
{
    UNREFERENCED_PARAMETER(ctx);
    UNREFERENCED_PARAMETER(arg);
    A690Log2("NotifyAcpiEvent type/event", type, event);
    if (req)
        *req = 0;
    return STATUS_SUCCESS;
}

static VOID APIENTRY A690ResetDevice(PVOID ctx)
{
    UNREFERENCED_PARAMETER(ctx);
}

static VOID APIENTRY A690Unload(VOID)
{
}

/* ---- MIPI DSI interface (GUID_DXGK_MIPI_DSI_INTERFACE) stubs ---- */
static VOID A690DsiInterfaceRef(PVOID Context) { UNREFERENCED_PARAMETER(Context); }
static VOID A690DsiInterfaceDeref(PVOID Context) { UNREFERENCED_PARAMETER(Context); }

static NTSTATUS A690DsiCaps(HANDLE Context, D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
                            DXGK_DSI_CAPS *pArgs)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(TargetId);
    if (pArgs)
        RtlZeroMemory(pArgs, sizeof(*pArgs));
    return STATUS_SUCCESS;
}

static NTSTATUS A690DsiTransmission(HANDLE Context,
                                    D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
                                    DXGK_DSI_TRANSMISSION *pArgs)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(TargetId);
    UNREFERENCED_PARAMETER(pArgs);
    return STATUS_SUCCESS;
}

static NTSTATUS A690DsiReset(HANDLE Context, D3DDDI_VIDEO_PRESENT_TARGET_ID TargetId,
                             DXGK_DSI_RESET *pArgs)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(TargetId);
    if (pArgs)
        pArgs->Results = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690QueryInterface(PVOID ctx, PQUERY_INTERFACE qi)
{
    if (qi && qi->InterfaceType) {
        const ULONG *g = (const ULONG *)qi->InterfaceType;
        A690Log2("QueryInterface guid0/1", g[0], g[1]);
        A690Log2("QueryInterface guid2/3", g[2], g[3]);
        A690Log2("QueryInterface size/ver", qi->Size, qi->Version);
        static const GUID dsi_guid =
            { 0x14f9db8b, 0x85e1, 0x4aa5, { 0x8d, 0xaf, 0xff, 0x4a, 0x78, 0x06, 0xd5, 0xe9 } };
        if (RtlEqualMemory(qi->InterfaceType, &dsi_guid, sizeof(GUID)) && qi->Interface) {
            DXGK_MIPI_DSI_INTERFACE *dsi = (DXGK_MIPI_DSI_INTERFACE *)qi->Interface;
            if (qi->Size < sizeof(*dsi))
                return STATUS_BUFFER_TOO_SMALL;
            dsi->Size = qi->Size;
            dsi->Version = qi->Version;
            dsi->Context = ctx;
            dsi->InterfaceReference = A690DsiInterfaceRef;
            dsi->InterfaceDereference = A690DsiInterfaceDeref;
            dsi->DxgkDdiDsiCaps = A690DsiCaps;
            dsi->DxgkDdiDsiTransmission = A690DsiTransmission;
            dsi->DxgkDdiDsiReset = A690DsiReset;
            A690Log2("QueryInterface DSI granted", qi->Size, qi->Version);
            return STATUS_SUCCESS;
        }
    }
    return STATUS_NOT_SUPPORTED;
}

static VOID APIENTRY A690ControlEtwLogging(BOOLEAN enable, ULONG flags, UCHAR level)
{
    UNREFERENCED_PARAMETER(enable);
    UNREFERENCED_PARAMETER(flags);
    UNREFERENCED_PARAMETER(level);
}

static NTSTATUS APIENTRY A690BeginExclusiveAccess(HANDLE hAdapter,
                                                  DXGKARG_BEGINEXCLUSIVEACCESS *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    A690Log2("BeginExclusiveAccess", 0, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690EndExclusiveAccess(HANDLE hAdapter,
                                                DXGKARG_ENDEXCLUSIVEACCESS *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    A690Log2("EndExclusiveAccess", 0, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690QueryAdapterInfo(HANDLE hAdapter,
                                              const DXGKARG_QUERYADAPTERINFO *q)
{
    if (!q)
        return STATUS_INVALID_PARAMETER;
    A690Log2("QAI type", (ULONG_PTR)q->Type, (ULONG_PTR)q->OutputDataSize);

    switch (q->Type) {
    case DXGKQAITYPE_DRIVERCAPS: {
        DXGK_DRIVERCAPS caps;
        if (q->OutputDataSize < FIELD_OFFSET(DXGK_DRIVERCAPS, WDDMVersion) +
                                  sizeof(caps.WDDMVersion))
            return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(&caps, sizeof(caps));
        caps.HighestAcceptableAddress.QuadPart = 0xFFFFFFFFFull; /* 36-bit OAS */
        caps.MaxAllocationListSlotId = 16;
        caps.ApertureSegmentCommitLimit = A690_APERTURE_SIZE;
        caps.PresentationCaps.SupportSoftwareDeviceBitmaps = 1;
        caps.PresentationCaps.NoScreenToScreenBlt = 1;
        caps.PresentationCaps.NoOverlapScreenBlt = 1;
        caps.PresentationCaps.MaxTextureWidthShift = 3;
        caps.PresentationCaps.MaxTextureHeightShift = 3;
        caps.FlipCaps.FlipOnVSyncMmIo = 1;
        caps.SchedulingCaps.MultiEngineAware = 1;
        caps.SchedulingCaps.PreemptionAware = 1;
        caps.SchedulingCaps.CancelCommandAware = 1;
        caps.MemoryManagementCaps.VirtualAddressingSupported = 1;
        caps.MemoryManagementCaps.GpuMmuSupported = 1;
        caps.MemoryManagementCaps.IoMmuSecureModeSupported = 1;
        caps.MemoryManagementCaps.PagingNode = 0;
        caps.GpuEngineTopology.NbAsymetricProcessingNodes = A690_NODE_COUNT;
        caps.WDDMVersion = DXGKDDI_WDDMv3_0;
        caps.PreemptionCaps.GraphicsPreemptionGranularity =
            D3DKMDT_GRAPHICS_PREEMPTION_DMA_BUFFER_BOUNDARY;
        caps.PreemptionCaps.ComputePreemptionGranularity =
            D3DKMDT_COMPUTE_PREEMPTION_DMA_BUFFER_BOUNDARY;
        caps.SupportNonVGA = TRUE;
        caps.SupportPerEngineTDR = TRUE;
        RtlZeroMemory(q->pOutputData, q->OutputDataSize);
        RtlCopyMemory(q->pOutputData, &caps,
                      min(q->OutputDataSize, (UINT)sizeof(caps)));
        A690Log2("QAI caps mm/wddm", caps.MemoryManagementCaps.Value, caps.WDDMVersion);
        A690Log2("QAI caps nodes/slot", caps.GpuEngineTopology.NbAsymetricProcessingNodes, caps.MaxAllocationListSlotId);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_QUERYSEGMENT4: {
        DXGK_QUERYSEGMENTOUT4 *o = (DXGK_QUERYSEGMENTOUT4 *)q->pOutputData;
        DXGK_SEGMENTDESCRIPTOR4 *d;
        if (q->OutputDataSize < sizeof(*o))
            return STATUS_BUFFER_TOO_SMALL;
        if (o->pSegmentDescriptor == NULL) {
            o->NbSegment = 1;
            if (o->SegmentDescriptorStride == 0)
                o->SegmentDescriptorStride = sizeof(DXGK_SEGMENTDESCRIPTOR4);
            return STATUS_SUCCESS;
        }
        if (o->SegmentDescriptorStride < sizeof(DXGK_SEGMENTDESCRIPTOR4))
            return STATUS_BUFFER_TOO_SMALL;
        d = (DXGK_SEGMENTDESCRIPTOR4 *)o->pSegmentDescriptor;
        RtlZeroMemory(d, o->SegmentDescriptorStride);
        d->Flags.Aperture = 1;
        d->BaseAddress.QuadPart = 0;
        d->Size = A690_APERTURE_SIZE;
        d->CommitLimit = A690_APERTURE_SIZE;
        o->NbSegment = 1;
        o->PagingBufferSegmentId = A690_APERTURE_ID;
        o->PagingBufferSize = A690_PAGING_BUF_SIZE;
        o->PagingBufferPrivateDataSize = 0;
        A690Log2("QAI segment stride", o->SegmentDescriptorStride, d->Flags.Value);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_GPUMMUCAPS: {
        DXGK_GPUMMUCAPS caps;
        if (q->OutputDataSize < FIELD_OFFSET(DXGK_GPUMMUCAPS, PageTableLevelCount) +
                                  sizeof(UINT))
            return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(&caps, sizeof(caps));
        caps.ReadOnlyMemorySupported = 1;
        caps.NoExecuteMemorySupported = 1;
        caps.PageTableUpdateMode = DXGK_PAGETABLEUPDATE_CPU_VIRTUAL;
        caps.VirtualAddressBitCount = A690_VA_BITS;
        caps.PageTableLevelCount = A690_LEVELS;
        RtlCopyMemory(q->pOutputData, &caps,
                      min(q->OutputDataSize, (UINT)sizeof(caps)));
        A690Log2("QAI gpummu caps", caps.VirtualAddressBitCount, caps.PageTableLevelCount);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_PAGETABLELEVELDESC: {
        const DXGK_QUERYPAGETABLELEVELDESCIN *in =
            (const DXGK_QUERYPAGETABLELEVELDESCIN *)q->pInputData;
        DXGK_PAGE_TABLE_LEVEL_DESC *d =
            (DXGK_PAGE_TABLE_LEVEL_DESC *)q->pOutputData;
        if (q->OutputDataSize < sizeof(*d) || !in ||
            q->InputDataSize < sizeof(*in) || in->LevelIndex >= A690_LEVELS)
            return STATUS_INVALID_PARAMETER;
        RtlZeroMemory(d, sizeof(*d));
        d->PageTableIndexBitCount = 9;
        d->PageTableSegmentId = A690_APERTURE_ID;
        d->PagingProcessPageTableSegmentId = A690_APERTURE_ID;
        d->PageTableSizeInBytes = 4096;
        d->PageTableAlignmentInBytes = 4096;
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_PHYSICALADAPTERCAPS: {
        PA690_ADAPTER a = (PA690_ADAPTER)hAdapter;
        DXGK_PHYSICALADAPTERCAPS caps;
        if (q->OutputDataSize < FIELD_OFFSET(DXGK_PHYSICALADAPTERCAPS, Flags) +
                                  sizeof(caps.Flags))
            return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(&caps, sizeof(caps));
        caps.NumExecutionNodes = A690_NODE_COUNT;
        caps.PagingNodeIndex = 0;
        caps.DxgkPhysicalAdapterHandle = a ? a->Dxgk.DeviceHandle : NULL;
        caps.Flags.GpuMmuSupported = 1;
        RtlCopyMemory(q->pOutputData, &caps,
                      min(q->OutputDataSize, (UINT)sizeof(caps)));
        A690Log2("QAI phys caps", caps.NumExecutionNodes, caps.DxgkPhysicalAdapterHandle ? 1 : 0);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_NUMPOWERCOMPONENTS:
        if (q->OutputDataSize < sizeof(UINT))
            return STATUS_INVALID_PARAMETER;
        *(UINT *)q->pOutputData = 0;
        return STATUS_SUCCESS;

    case DXGKQAITYPE_HISTORYBUFFERPRECISION: {
        DXGKARG_HISTORYBUFFERPRECISION *p =
            (DXGKARG_HISTORYBUFFERPRECISION *)q->pOutputData;
        UINT i;
        for (i = 0; i < q->OutputDataSize / sizeof(*p); i++)
            p[i].PrecisionBits = 64;
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_64BITONLYCAPS:
        if (q->OutputDataSize < sizeof(UINT))
            return STATUS_BUFFER_TOO_SMALL;
        *(UINT *)q->pOutputData = 0;
        return STATUS_SUCCESS;

    case DXGKQAITYPE_PAGINGPROCESSGPUVASIZE:
        if (q->OutputDataSize < sizeof(UINT))
            return STATUS_BUFFER_TOO_SMALL;
        *(UINT *)q->pOutputData = 1024; /* MB */
        A690Log2("QAI pagingprocessgpuva", 1024, 0);
        return STATUS_SUCCESS;

    case DXGKQAITYPE_GPUVERSION: {
        struct {
            WCHAR Bios[32];
            WCHAR Arch[32];
        } v;
        if (q->OutputDataSize < sizeof(v))
            return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(&v, sizeof(v));
        RtlStringCbCopyW(v.Bios, sizeof(v.Bios), L"0000");
        RtlStringCbCopyW(v.Arch, sizeof(v.Arch), L"A690");
        RtlCopyMemory(q->pOutputData, &v, sizeof(v));
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION: {
        DXGK_DISPLAY_DRIVERCAPS_EXTENSION c;
        if (q->OutputDataSize < sizeof(c))
            return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(&c, sizeof(c));
        RtlCopyMemory(q->pOutputData, &c, sizeof(c));
        A690Log2("QAI displaycapsext", c.Value, 0);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_DISPLAYID_DESCRIPTOR: {
        DXGK_QUERYDISPLAYIDOUT *o = (DXGK_QUERYDISPLAYIDOUT *)q->pOutputData;
        if (q->OutputDataSize < sizeof(*o))
            return STATUS_BUFFER_TOO_SMALL;
        o->Length = 0;
        o->pDescriptor = NULL;
        A690Log2("QAI displayid descriptor", 0, 0);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_WDDMDEVICECAPS: {
        DXGK_WDDMDEVICECAPS c;
        if (q->OutputDataSize < sizeof(c))
            return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(&c, sizeof(c));
        c.WDDMVersion = DXGKDDI_WDDMv3_0;
        RtlCopyMemory(q->pOutputData, &c, sizeof(c));
        A690Log2("QAI wddmdevcaps", (ULONG_PTR)c.WDDMVersion, 0);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_FRAMEBUFFERSAVESIZE: {
        DXGK_FRAMEBUFFERSAVEAREA a;
        if (q->OutputDataSize < sizeof(a))
            return STATUS_BUFFER_TOO_SMALL;
        a.MaximumSize = 0x400000; /* 4 MiB */
        RtlCopyMemory(q->pOutputData, &a, sizeof(a));
        A690Log2("QAI fbsavesize", (ULONG_PTR)a.MaximumSize, 0);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_HARDWARERESERVEDRANGES: {
        DXGK_HARDWARERESERVEDRANGES r;
        if (q->OutputDataSize < sizeof(r))
            return STATUS_BUFFER_TOO_SMALL;
        r.NumRanges = 0;
        r.pPhysicalRanges = NULL;
        RtlCopyMemory(q->pOutputData, &r, sizeof(r));
        A690Log2("QAI hwreservedranges", 0, 0);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_PHYSICAL_MEMORY_CAPS: {
        DXGK_PHYSICAL_MEMORY_CAPS c;
        if (q->OutputDataSize < sizeof(c))
            return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(&c, sizeof(c));
        c.HighestVisibleAddress.QuadPart = 0xFFFFFFFFFULL; /* 36-bit */
        RtlCopyMemory(q->pOutputData, &c, sizeof(c));
        A690Log2("QAI physmemcaps", (ULONG_PTR)c.HighestVisibleAddress.QuadPart, 0);
        return STATUS_SUCCESS;
    }

    case DXGKQAITYPE_IOMMU_CAPS: {
        DXGK_IOMMU_CAPS c;
        if (q->OutputDataSize < sizeof(c))
            return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(&c, sizeof(c));
        c.IommuIsolationSupported = 1;
        c.DmaRemappingSupported = 1;
        RtlCopyMemory(q->pOutputData, &c, sizeof(c));
        A690Log2("QAI iommucaps", (ULONG_PTR)c.Value, 0);
        return STATUS_SUCCESS;
    }

    default:
        /* perf data queries (24..26) are optional: return zeroed data */
        if ((ULONG)q->Type >= 24u && (ULONG)q->Type <= 26u) {
            if (q->pOutputData)
                RtlZeroMemory(q->pOutputData, q->OutputDataSize);
            return STATUS_SUCCESS;
        }
        A690Log2("QAI unsupported", (ULONG_PTR)q->Type, 0);
        return STATUS_NOT_SUPPORTED;
    }
}

static NTSTATUS APIENTRY A690CreateDevice(HANDLE hAdapter, DXGKARG_CREATEDEVICE *a)
{
    PA690_DUMMY d;
    A690Log2("CreateDevice", 0, 0);
    UNREFERENCED_PARAMETER(hAdapter);
    if (!a)
        return STATUS_INVALID_PARAMETER;
    d = (PA690_DUMMY)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d), A690_TAG);
    if (!d)
        return STATUS_NO_MEMORY;
    d->Tag = A690_TAG;
    a->hDevice = d;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690DestroyDevice(HANDLE hDevice)
{
    if (hDevice)
        ExFreePoolWithTag(hDevice, A690_TAG);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690CreateAllocation(HANDLE hAdapter,
                                              DXGKARG_CREATEALLOCATION *a)
{
    UINT i;
    A690Log2("CreateAllocation", a ? a->NumAllocations : 0, 0);
    UNREFERENCED_PARAMETER(hAdapter);
    if (!a)
        return STATUS_INVALID_PARAMETER;
    for (i = 0; i < a->NumAllocations; i++) {
        DXGK_ALLOCATIONINFO *info = &a->pAllocationInfo[i];
        PA690_DUMMY al = (PA690_DUMMY)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*al), A690_TAG);
        if (!al)
            return STATUS_NO_MEMORY;
        al->Tag = A690_TAG;
        info->hAllocation = al;
        info->SupportedReadSegmentSet = 1u << (A690_APERTURE_ID - 1);
        info->SupportedWriteSegmentSet = 1u << (A690_APERTURE_ID - 1);
        info->AllocationPriority = D3DDDI_ALLOCATIONPRIORITY_NORMAL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690DestroyAllocation(HANDLE hAdapter,
                                               const DXGKARG_DESTROYALLOCATION *a)
{
    UINT i;
    UNREFERENCED_PARAMETER(hAdapter);
    if (!a)
        return STATUS_SUCCESS;
    for (i = 0; i < a->NumAllocations; i++)
        if (a->pAllocationList[i])
            ExFreePoolWithTag(a->pAllocationList[i], A690_TAG);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690DescribeAllocation(HANDLE hAdapter,
                                                DXGKARG_DESCRIBEALLOCATION *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    if (!a)
        return STATUS_INVALID_PARAMETER;
    a->Width = 64;
    a->Height = 64;
    a->Format = D3DDDIFMT_A8R8G8B8;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690GetStandardAllocationDriverData(HANDLE hAdapter,
                                                             DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY A690OpenAllocation(HANDLE hDevice,
                                            const DXGKARG_OPENALLOCATION *a)
{
    UNREFERENCED_PARAMETER(hDevice);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690CloseAllocation(HANDLE hDevice,
                                             const DXGKARG_CLOSEALLOCATION *a)
{
    UNREFERENCED_PARAMETER(hDevice);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690CreateContext(HANDLE hDevice, DXGKARG_CREATECONTEXT *a)
{
    PA690_DUMMY c;
    UNREFERENCED_PARAMETER(hDevice);
    if (!a)
        return STATUS_INVALID_PARAMETER;
    c = (PA690_DUMMY)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), A690_TAG);
    if (!c)
        return STATUS_NO_MEMORY;
    c->Tag = A690_TAG;
    a->hContext = c;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690DestroyContext(HANDLE hContext)
{
    if (hContext)
        ExFreePoolWithTag(hContext, A690_TAG);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690Patch(HANDLE hAdapter, const DXGKARG_PATCH *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

/* Dxgkrnl requires that either all render-relevant DDIs are NULL or all of
 * them are non-NULL; a partial set is rejected when ADAPTER_RENDER is created
 * ("Not all the render relevant DDIs are NULL", STATUS_REVISION_MISMATCH).
 * These two complete the table; they are not used until a UMD submits work. */
static NTSTATUS APIENTRY A690Render(HANDLE hContext, DXGKARG_RENDER *a)
{
    UNREFERENCED_PARAMETER(hContext);
    UNREFERENCED_PARAMETER(a);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY A690Present(HANDLE hContext, DXGKARG_PRESENT *a)
{
    UNREFERENCED_PARAMETER(hContext);
    UNREFERENCED_PARAMETER(a);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY A690SubmitCommand(HANDLE hAdapter,
                                           const DXGKARG_SUBMITCOMMAND *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("SubmitCommand", a ? a->SubmissionFenceId : 0, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690SubmitCommandVirtual(HANDLE hAdapter,
                                                  const DXGKARG_SUBMITCOMMANDVIRTUAL *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690PreemptCommand(HANDLE hAdapter,
                                            const DXGKARG_PREEMPTCOMMAND *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690CancelCommand(HANDLE hAdapter,
                                           const DXGKARG_CANCELCOMMAND *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690BuildPagingBuffer(HANDLE hAdapter,
                                               DXGKARG_BUILDPAGINGBUFFER *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690ResetFromTimeout(HANDLE hAdapter)
{
    UNREFERENCED_PARAMETER(hAdapter);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690RestartFromTimeout(HANDLE hAdapter)
{
    UNREFERENCED_PARAMETER(hAdapter);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690Escape(HANDLE hAdapter, const DXGKARG_ESCAPE *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    A690Log2("Escape code", a ? a->Flags.Value : 0, 0);
    UNREFERENCED_PARAMETER(a);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY A690CollectDbgInfo(HANDLE hAdapter,
                                            const DXGKARG_COLLECTDBGINFO *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690QueryCurrentFence(HANDLE hAdapter,
                                               DXGKARG_QUERYCURRENTFENCE *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    if (!a)
        return STATUS_INVALID_PARAMETER;
    a->CurrentFence = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690ControlInterrupt(HANDLE hAdapter,
                                              const DXGK_INTERRUPT_TYPE type,
                                              BOOLEAN enable)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(type);
    UNREFERENCED_PARAMETER(enable);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690CreateProcess(PVOID ctx, DXGKARG_CREATEPROCESS *a)
{
    PA690_DUMMY p;
    UNREFERENCED_PARAMETER(ctx);
    if (!a)
        return STATUS_INVALID_PARAMETER;
    p = (PA690_DUMMY)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), A690_TAG);
    if (!p)
        return STATUS_NO_MEMORY;
    p->Tag = A690_TAG;
    a->hKmdProcess = p;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690DestroyProcess(PVOID ctx, HANDLE hKmdProcess)
{
    UNREFERENCED_PARAMETER(ctx);
    if (hKmdProcess)
        ExFreePoolWithTag(hKmdProcess, A690_TAG);
    return STATUS_SUCCESS;
}

static SIZE_T APIENTRY A690GetRootPageTableSize(HANDLE hAdapter,
                                                DXGKARG_GETROOTPAGETABLESIZE *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    if (!a)
        return 0;
    if (a->NumberOfPte == 0 || a->NumberOfPte > 512)
        a->NumberOfPte = 512;
    return (SIZE_T)a->NumberOfPte * 8u;
}

static VOID APIENTRY A690SetRootPageTable(HANDLE hAdapter,
                                          const DXGKARG_SETROOTPAGETABLE *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
}

static NTSTATUS APIENTRY A690GetNodeMetadata(HANDLE hAdapter, UINT node,
                                             DXGKARG_GETNODEMETADATA *m)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(node);
    if (!m)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(m, sizeof(*m));
    m->EngineType = DXGK_ENGINE_TYPE_3D;
    RtlStringCbCopyW(m->FriendlyName, sizeof(m->FriendlyName),
                     L"Adreno 690 3D");
    m->GpuMmuSupported = TRUE;
    return STATUS_SUCCESS;
}

static VOID APIENTRY A690SetStablePowerState(HANDLE hAdapter,
                                             const DXGKARG_SETSTABLEPOWERSTATE *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
}

static NTSTATUS APIENTRY A690CalibrateGpuClock(HANDLE hAdapter, UINT32 node,
                                               UINT32 engine,
                                               DXGKARG_CALIBRATEGPUCLOCK *c)
{
    LARGE_INTEGER freq, now;
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(node);
    UNREFERENCED_PARAMETER(engine);
    if (!c)
        return STATUS_INVALID_PARAMETER;
    now = KeQueryPerformanceCounter(&freq);
    c->GpuFrequency = (UINT64)freq.QuadPart;
    c->GpuClockCounter = (UINT64)now.QuadPart;
    c->CpuClockCounter = (UINT64)now.QuadPart;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690StopCapture(HANDLE hAdapter,
                                         const DXGKARG_STOPCAPTURE *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690CreateOverlay(HANDLE hAdapter,
                                           DXGKARG_CREATEOVERLAY *p)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(p);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY A690UpdateOverlay(HANDLE hOverlay,
                                           const DXGKARG_UPDATEOVERLAY *p)
{
    UNREFERENCED_PARAMETER(hOverlay);
    UNREFERENCED_PARAMETER(p);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY A690FlipOverlay(HANDLE hOverlay,
                                         const DXGKARG_FLIPOVERLAY *p)
{
    UNREFERENCED_PARAMETER(hOverlay);
    UNREFERENCED_PARAMETER(p);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY A690DestroyOverlay(HANDLE hOverlay)
{
    UNREFERENCED_PARAMETER(hOverlay);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690QueryDependentEngineGroup(HANDLE hAdapter,
                                                       DXGKARG_QUERYDEPENDENTENGINEGROUP *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690QueryEngineStatus(HANDLE hAdapter,
                                               DXGKARG_QUERYENGINESTATUS *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690ResetEngine(HANDLE hAdapter, DXGKARG_RESETENGINE *a)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690SetPowerComponentFState(HANDLE hAdapter, UINT component,
                                                     UINT fstate)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(component);
    UNREFERENCED_PARAMETER(fstate);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY A690PowerRuntimeControlRequest(HANDLE hAdapter, LPCGUID code,
                                                        PVOID in, SIZE_T inSize,
                                                        PVOID out, SIZE_T outSize,
                                                        PSIZE_T written)
{
    UNREFERENCED_PARAMETER(hAdapter);
    UNREFERENCED_PARAMETER(code);
    UNREFERENCED_PARAMETER(in);
    UNREFERENCED_PARAMETER(inSize);
    UNREFERENCED_PARAMETER(out);
    UNREFERENCED_PARAMETER(outSize);
    if (written)
        *written = 0;
    return STATUS_NOT_SUPPORTED;
}

#ifdef __cplusplus
extern "C"
#endif
NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
)
{
    DRIVER_INITIALIZATION_DATA init;
    NTSTATUS status;

    A690LogOpen();
    A690Log2("DriverEntry", (ULONG_PTR)DriverObject, 0);
    RtlZeroMemory(&init, sizeof(init));
    init.Version = DXGKDDI_INTERFACE_VERSION_WDDM3_0;
    init.DxgkDdiAddDevice = A690AddDevice;
    init.DxgkDdiStartDevice = A690StartDevice;
    init.DxgkDdiStopDevice = A690StopDevice;
    init.DxgkDdiRemoveDevice = A690RemoveDevice;
    init.DxgkDdiDispatchIoRequest = A690DispatchIoRequest;
    init.DxgkDdiInterruptRoutine = A690InterruptRoutine;
    init.DxgkDdiDpcRoutine = A690DpcRoutine;
    init.DxgkDdiQueryChildRelations = A690QueryChildRelations;
    init.DxgkDdiIsSupportedVidPn = A690IsSupportedVidPn;
    init.DxgkDdiRecommendFunctionalVidPn = A690RecommendFunctionalVidPn;
    init.DxgkDdiEnumVidPnCofuncModality = A690EnumVidPnCofuncModality;
    init.DxgkDdiSetVidPnSourceAddress = A690SetVidPnSourceAddress;
    init.DxgkDdiSetVidPnSourceVisibility = A690SetVidPnSourceVisibility;
    init.DxgkDdiCommitVidPn = A690CommitVidPn;
    init.DxgkDdiUpdateActiveVidPnPresentPath = A690UpdateActiveVidPnPresentPath;
    init.DxgkDdiRecommendMonitorModes = A690RecommendMonitorModes;
    init.DxgkDdiRecommendVidPnTopology = A690RecommendVidPnTopology;
    init.DxgkDdiGetScanLine = A690GetScanLine;
    init.DxgkDdiQueryVidPnHWCapability = A690QueryVidPnHWCapability;
    init.DxgkDdiSetPointerPosition = A690SetPointerPosition;
    init.DxgkDdiSetPointerShape = A690SetPointerShape;
    init.DxgkDdiQueryChildStatus = A690QueryChildStatus;
    init.DxgkDdiQueryDeviceDescriptor = A690QueryDeviceDescriptor;
    init.DxgkDdiUpdateMonitorLinkInfo = A690UpdateMonitorLinkInfo;
    init.DxgkDdiSetPowerState = A690SetPowerState;
    init.DxgkDdiNotifyAcpiEvent = A690NotifyAcpiEvent;
    init.DxgkDdiResetDevice = A690ResetDevice;
    init.DxgkDdiUnload = A690Unload;
    init.DxgkDdiQueryInterface = A690QueryInterface;
    init.DxgkDdiControlEtwLogging = A690ControlEtwLogging;
    init.DxgkDdiBeginExclusiveAccess = A690BeginExclusiveAccess;
    init.DxgkDdiEndExclusiveAccess = A690EndExclusiveAccess;
    init.DxgkDdiQueryAdapterInfo = A690QueryAdapterInfo;
    init.DxgkDdiCreateDevice = A690CreateDevice;
    init.DxgkDdiDestroyDevice = A690DestroyDevice;
    init.DxgkDdiCreateAllocation = A690CreateAllocation;
    init.DxgkDdiDestroyAllocation = A690DestroyAllocation;
    init.DxgkDdiDescribeAllocation = A690DescribeAllocation;
    init.DxgkDdiGetStandardAllocationDriverData = A690GetStandardAllocationDriverData;
    init.DxgkDdiOpenAllocation = A690OpenAllocation;
    init.DxgkDdiCloseAllocation = A690CloseAllocation;
    init.DxgkDdiCreateContext = A690CreateContext;
    init.DxgkDdiDestroyContext = A690DestroyContext;
    init.DxgkDdiRender = A690Render;
    init.DxgkDdiPresent = A690Present;
    init.DxgkDdiPatch = A690Patch;
    init.DxgkDdiSubmitCommand = A690SubmitCommand;
    init.DxgkDdiSubmitCommandVirtual = A690SubmitCommandVirtual;
    init.DxgkDdiPreemptCommand = A690PreemptCommand;
    init.DxgkDdiCancelCommand = A690CancelCommand;
    init.DxgkDdiBuildPagingBuffer = A690BuildPagingBuffer;
    init.DxgkDdiResetFromTimeout = A690ResetFromTimeout;
    init.DxgkDdiRestartFromTimeout = A690RestartFromTimeout;
    init.DxgkDdiEscape = A690Escape;
    init.DxgkDdiCollectDbgInfo = A690CollectDbgInfo;
    init.DxgkDdiQueryCurrentFence = A690QueryCurrentFence;
    init.DxgkDdiControlInterrupt = A690ControlInterrupt;
    init.DxgkDdiCreateProcess = A690CreateProcess;
    init.DxgkDdiDestroyProcess = A690DestroyProcess;
    init.DxgkDdiGetRootPageTableSize = A690GetRootPageTableSize;
    init.DxgkDdiSetRootPageTable = A690SetRootPageTable;
    init.DxgkDdiGetNodeMetadata = A690GetNodeMetadata;
    init.DxgkDdiCalibrateGpuClock = A690CalibrateGpuClock;
    init.DxgkDdiSetStablePowerState = A690SetStablePowerState;
    init.DxgkDdiStopCapture = A690StopCapture;
    init.DxgkDdiCreateOverlay = A690CreateOverlay;
    init.DxgkDdiUpdateOverlay = A690UpdateOverlay;
    init.DxgkDdiFlipOverlay = A690FlipOverlay;
    init.DxgkDdiDestroyOverlay = A690DestroyOverlay;
    init.DxgkDdiQueryDependentEngineGroup = A690QueryDependentEngineGroup;
    init.DxgkDdiQueryEngineStatus = A690QueryEngineStatus;
    init.DxgkDdiResetEngine = A690ResetEngine;
    init.DxgkDdiSetPowerComponentFState = A690SetPowerComponentFState;
    init.DxgkDdiPowerRuntimeControlRequest = A690PowerRuntimeControlRequest;

    status = DxgkInitialize(DriverObject, RegistryPath, &init);
    A690Log2("DxgkInitialize status", (ULONG_PTR)status, 0);
    DbgPrint("A690KMD: DxgkInitialize status=0x%08X\n", (unsigned)status);
    return status;
}
