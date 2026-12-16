// A690 GMU bring-up: firmware load, CM3 boot, RPMh/RSCC/PDC setup and the
// non-legacy a6xx HFI start sequence.  Written from the a6xx GMU/HFI protocol
// description for the Adreno 690 (a660 GMU firmware) on SC8280XP.
#include <ntddk.h>

#include "a690_gmu.h"

#define A690_GMU_TAG 'M69A'

#define R(dword) ((dword) << 2)

// GMU register block, byte offsets relative to A690_GMU_BASE.
#define GMU_CM3_ITCM_START          R(0x0C00u)
#define GMU_CM3_DTCM_START          R(0x1C00u)
#define GMU_ICACHE_CONFIG           R(0x4C00u)
#define GMU_DCACHE_CONFIG           R(0x4C01u)
#define GMU_SYS_BUS_CONFIG          R(0x4C0Fu)
#define GMU_CM3_SYSRESET            R(0x5000u)
#define GMU_CM3_BOOT_CONFIG         R(0x5001u)
#define GMU_CM3_FW_INIT_RESULT      R(0x501Cu)
#define GMU_CM3_CFG                 R(0x502Du)
#define GMU_ALWAYS_ON_COUNTER_L     R(0x5088u)
#define GMU_PWR_COL_INTER_FRAME_CTRL R(0x50C0u)
#define GMU_SPTPRAC_PWR_CLK_STATUS  R(0x50D0u)
#define GMU_RPMH_CTRL               R(0x50E8u)
#define GMU_CX_FAL_INTF             R(0x50F0u)
#define GMU_CX_FALNEXT_INTF         R(0x50F1u)
#define GMU_PWR_COL_CP_MSG          R(0x5100u)
#define GMU_PWR_COL_CP_RESP         R(0x5101u)
#define GMU_HFI_CTRL_STATUS         R(0x5180u)
#define GMU_HFI_VERSION_INFO        R(0x5181u)
#define GMU_HFI_SFR_ADDR            R(0x5182u)
#define GMU_HFI_QTBL_INFO           R(0x5184u)
#define GMU_HFI_QTBL_ADDR           R(0x5185u)
#define GMU_HFI_CTRL_INIT           R(0x5186u)
#define GMU_GMU2HOST_INTR_CLR       R(0x5191u)
#define GMU_GMU2HOST_INTR_INFO      R(0x5192u)
#define GMU_GMU2HOST_INTR_MASK      R(0x5193u)
#define GMU_HOST2GMU_INTR_SET       R(0x5194u)
#define GMU_GENERAL_7               R(0x51CCu)
#define GMU_AO_HOST_INTERRUPT_CLR   R(0x9304u)
#define GMU_AO_HOST_INTERRUPT_MASK  R(0x9306u)
#define GMU_RSCC_CONTROL_REQ        R(0x9307u)
#define GMU_RSCC_CONTROL_ACK        R(0x9308u)
#define GMU_AHB_FENCE_RANGE_0       R(0x9311u)

#define GMU_RPMH_INTERFACE_ENABLE   0x00000001u
#define GMU_RPMH_LLC_VOTE_ENABLE    0x00000010u
#define GMU_RPMH_DDR_VOTE_ENABLE    0x00000100u
#define GMU_RPMH_MX_VOTE_ENABLE     0x00000200u
#define GMU_RPMH_CX_VOTE_ENABLE     0x00000400u
#define GMU_RPMH_GFX_VOTE_ENABLE    0x00000800u

#define GMU_BOOT_CONFIG_VALUE       0x02u
#define GMU_CM3_CFG_VALUE           0x4052u
#define GMU_AHB_FENCE_RANGE_VALUE   ((1u << 31) | (0xAu << 18) | 0xA0u)
#define GMU_PWR_COL_IFC_ACTIVE      0x09C40400u

// RSCC block (A690_GMU_RSCC_BASE), byte offsets.
#define RSCC_RSC_STATUS0_DRV0       R(0x0004u)
#define RSCC_PDC_SEQ_START_ADDR     R(0x0008u)
#define RSCC_PDC_MATCH_VALUE_LO     R(0x0009u)
#define RSCC_PDC_MATCH_VALUE_HI     R(0x000Au)
#define RSCC_PDC_SLAVE_ID_DRV0      R(0x000Bu)
#define RSCC_HIDDEN_TCS_CMD0_ADDR   R(0x000Du)
#define RSCC_HIDDEN_TCS_CMD0_DATA   R(0x000Eu)
#define RSCC_OVERRIDE_START_ADDR    R(0x0100u)
#define RSCC_SEQ_BUSY_DRV0          R(0x0101u)
#define RSCC_SEQ_MEM_0_DRV0         R(0x0180u)

// PDC block (A690_GMU_PDC_BASE), byte offsets.
#define PDC_GPU_ENABLE_PDC          R(0x1140u)
#define PDC_GPU_SEQ_START_ADDR      R(0x1148u)

#define RSCC_STATUS_SDE_CG_OFF      (1u << 24)
#define RSCC_STATUS_RSC_OFF         (1u << 16)
#define GMU_RSCC_REQ_WAKE           (1u << 1)
#define GMU_RSCC_REQ_SLEEP          (1u << 0)
#define GMU_PDC_ENABLE_VALUE        0x80000001u

// FW_INIT_RESULT expected values; DTCM + 0xFF8 dwords selects the format.
#define GMU_FW_VERSION_AT_DTCM      R(0xFF8u)
#define GMU_FW_VERSION_OLD_MAX      0x20010004u
#define GMU_FW_READY_OLD            0xBABEFACEu
#define GMU_FW_READY_NEW            0x100u
#define GMU_FW_READY_NEW_MASK       0x1FFu

#define GMU_INTR_INFO_MSGQ          0x00000001u
#define GMU_INTR_INFO_OOB_GPU_ACK   (1u << 31)
#define GMU_HOST2GMU_OOB_GPU_SET    (1u << 30)

#define A690_ITCM_BASE              0x00000000u
#define A690_ITCM_SIZE              0x4000u
#define A690_DTCM_BASE              0x10004000u
#define A690_DTCM_SIZE              0x4000u

// GMU address space layout (a660/a690 family).
#define GMU_ICACHE_ADDRESS          0x00004000u
#define GMU_ICACHE_SIZE             (0x1000000u - 0x4000u)
#define GMU_DUMMY_ADDRESS           0x60000000u
#define GMU_DUMMY_SIZE              0x4000u
#define GMU_LOG_ADDRESS             0x60004000u
#define GMU_LOG_SIZE                0x4000u
#define GMU_HFI_ADDRESS             0x60008000u
#define GMU_HFI_SIZE                0x4000u
#define GMU_DEBUG_ADDRESS           0x60400000u
#define GMU_DEBUG_SIZE              0x7000u

#define GMU_POLL_US                 100u
#define GMU_POLL_COUNT              100u
#define GMU_INIT_POLL_COUNT         2000u
#define GMU_HFI_QUEUE_COUNT         3u
#define GMU_HFI_QUEUE_DWORDS        (0x1000u / 4u)
#define GMU_HFI_QUEUE_STRIDE        0x1000u

#define HFI_MSG_CMD                 0u
#define HFI_H2F_MSG_BW_TABLE        3u
#define HFI_H2F_MSG_PERF_TABLE      4u
#define HFI_H2F_MSG_START           10u
#define HFI_H2F_MSG_CORE_FW_START   14u
#define HFI_H2F_MSG_GX_BW_PERF_VOTE 30u
#define HFI_F2H_MSG_ERROR           100u
#define HFI_RESPONSE_DWORDS         19u

#define HFI_HEADER_ID(h)            ((h) & 0xFFu)
#define HFI_HEADER_SIZE(h)          (((h) >> 8) & 0xFFu)
#define HFI_HEADER_SEQNUM(h)        (((h) >> 20) & 0xFFFu)

#pragma pack(push, 4)
typedef struct _A690_HFI_TABLE_HEADER {
    ULONG Version;
    ULONG Size;
    ULONG Qhdr0Offset;
    ULONG QhdrSize;
    ULONG NumQueues;
    ULONG ActiveQueues;
} A690_HFI_TABLE_HEADER;

typedef struct _A690_HFI_QUEUE_HEADER {
    ULONG Status;
    ULONG Iova;
    ULONG Type;
    ULONG Size;
    ULONG MsgSize;
    ULONG Dropped;
    ULONG RxWatermark;
    ULONG TxWatermark;
    ULONG RxRequest;
    ULONG TxRequest;
    ULONG ReadIndex;
    ULONG WriteIndex;
} A690_HFI_QUEUE_HEADER;

typedef struct _A690_HFI_PERF_GX_LEVEL {
    ULONG Vote;
    ULONG Acd;
    ULONG Freq;
} A690_HFI_PERF_GX_LEVEL;

typedef struct _A690_HFI_PERF_LEVEL {
    ULONG Vote;
    ULONG Freq;
} A690_HFI_PERF_LEVEL;

typedef struct _A690_HFI_PERF_TABLE {
    ULONG Header;
    ULONG NumGpuLevels;
    ULONG NumGmuLevels;
    A690_HFI_PERF_GX_LEVEL GxVotes[16];
    A690_HFI_PERF_LEVEL CxVotes[4];
} A690_HFI_PERF_TABLE;

typedef struct _A690_HFI_BW_TABLE {
    ULONG Header;
    ULONG BwLevelNum;
    ULONG CnocCmdsNum;
    ULONG DdrCmdsNum;
    ULONG CnocWaitBitmask;
    ULONG DdrWaitBitmask;
    ULONG CnocCmdsAddrs[6];
    ULONG CnocCmdsData[2][6];
    ULONG DdrCmdsAddrs[8];
    ULONG DdrCmdsData[16][8];
} A690_HFI_BW_TABLE;

typedef struct _A690_HFI_CORE_START {
    ULONG Header;
    ULONG Handle;
} A690_HFI_CORE_START;

typedef struct _A690_HFI_VOTE {
    ULONG Header;
    ULONG AckType;
    ULONG Freq;
    ULONG Bw;
} A690_HFI_VOTE;

typedef struct _A690_FW_BLOCK_HEADER {
    ULONG Address;
    ULONG Size;
    ULONG Type;
    ULONG Value;
} A690_FW_BLOCK_HEADER;
#pragma pack(pop)

typedef struct _A690_GMU_BO {
    PMDL Mdl;
    PVOID Virtual;
    ULONG Size;
    ULONG GmuAddress;
} A690_GMU_BO;

typedef struct _A690_HFI_CHANNEL {
    volatile A690_HFI_TABLE_HEADER *Table;
    volatile A690_HFI_QUEUE_HEADER *Headers;
    volatile ULONG *Command;
    volatile ULONG *Response;
    ULONG Seqnum;
} A690_HFI_CHANNEL;

typedef struct _A690_GMU_RUN {
    A690_LOG_FN Log;
    volatile UCHAR *Mmio;
    volatile UCHAR *Rscc;
    volatile UCHAR *Pdc;
    A690_SMMU_CONTEXT Smmu;
    A690_GMU_BO Icache;
    A690_GMU_BO Dummy;
    A690_GMU_BO Debug;
    A690_GMU_BO LogBuf;
    A690_GMU_BO Hfi;
    A690_HFI_CHANNEL HfiChannel;
    UCHAR *Image;
    ULONG ImageSize;
} A690_GMU_RUN;

typedef struct _A690_FW_LOAD {
    A690_GMU_RUN *Run;
    ULONG Written;
    ULONG Unmatched;
    ULONG Mismatched;
    ULONG Prealloc;
    ULONG FirstMismatch;
    ULONG FirstUnmatched;
} A690_FW_LOAD;

static A690_GMU_RUN g_GmuRun;
static BOOLEAN g_GmuAttempted = FALSE;
static BOOLEAN g_GmuSucceeded = FALSE;

static VOID GmuLog(A690_GMU_RUN *Run, const char *Tag, ULONG_PTR V1, ULONG_PTR V2)
{
    if (Run != NULL && Run->Log != NULL) {
        Run->Log(Tag, V1, V2);
    }
}

static ULONG GmuRead(volatile UCHAR *Base, ULONG Reg)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + Reg));
}

static VOID GmuWrite(volatile UCHAR *Base, ULONG Reg, ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Base + Reg), Value);
}

static BOOLEAN GmuPoll(volatile UCHAR *Base, ULONG Reg, ULONG Mask, ULONG Want,
                       ULONG Count, ULONG *Last)
{
    ULONG i, Value = 0;

    for (i = 0; i < Count; i++) {
        Value = GmuRead(Base, Reg);
        if ((Value & Mask) == Want) {
            *Last = Value;
            return TRUE;
        }
        KeStallExecutionProcessor(GMU_POLL_US);
    }
    *Last = Value;
    return FALSE;
}

static BOOLEAN GmuAllocBo(A690_GMU_RUN *Run, A690_GMU_BO *Bo, ULONG GmuAddress,
                          ULONG Size)
{
    PHYSICAL_ADDRESS Low, High, Skip;

    Low.QuadPart = 0;
    High.QuadPart = 0xFFFFFFFFLL;
    Skip.QuadPart = 0;
    Bo->GmuAddress = GmuAddress;
    Bo->Size = Size;
    if (Size == 0 || (Size & (PAGE_SIZE - 1u)) != 0) {
        GmuLog(Run, "gmu alloc bad size", Size, GmuAddress);
        return FALSE;
    }
    Bo->Mdl = MmAllocatePagesForMdlEx(Low, High, Skip, Size, MmNonCached,
                                      MM_ALLOCATE_FULLY_REQUIRED);
    if (Bo->Mdl == NULL) {
        GmuLog(Run, "gmu pages alloc failed", GmuAddress, Size);
        return FALSE;
    }
    Bo->Virtual = MmMapLockedPagesSpecifyCache(Bo->Mdl, KernelMode, MmNonCached,
                                               NULL, FALSE, NormalPagePriority);
    if (Bo->Virtual == NULL) {
        GmuLog(Run, "gmu map pages failed", GmuAddress, Size);
        MmFreePagesFromMdl(Bo->Mdl);
        ExFreePool(Bo->Mdl);
        Bo->Mdl = NULL;
        return FALSE;
    }
    RtlZeroMemory(Bo->Virtual, Size);
    return TRUE;
}

static VOID GmuFreeBo(A690_GMU_BO *Bo)
{
    if (Bo->Mdl == NULL) {
        return;
    }
    if (Bo->Virtual != NULL) {
        MmUnmapLockedPages(Bo->Virtual, Bo->Mdl);
        Bo->Virtual = NULL;
    }
    MmFreePagesFromMdl(Bo->Mdl);
    ExFreePool(Bo->Mdl);
    Bo->Mdl = NULL;
}

static BOOLEAN GmuMapBo(A690_GMU_RUN *Run, A690_GMU_BO *Bo)
{
    PPFN_NUMBER Pfn;
    ULONG Pages, i;

    if (Bo->Mdl == NULL || Bo->Virtual == NULL) {
        return FALSE;
    }
    Pfn = MmGetMdlPfnArray(Bo->Mdl);
    Pages = Bo->Size / PAGE_SIZE;
    for (i = 0; i < Pages; i++) {
        ULONGLONG Physical = ((ULONGLONG)Pfn[i]) << PAGE_SHIFT;
        PHYSICAL_ADDRESS Pa;

        if (Physical + PAGE_SIZE > 0x100000000ULL) {
            GmuLog(Run, "gmu bo page above 4g", Bo->GmuAddress + i * PAGE_SIZE,
                   (ULONG_PTR)Physical);
            return FALSE;
        }
        Pa.QuadPart = (LONGLONG)Physical;
        if (!A690SmmuMap(&Run->Smmu, Bo->GmuAddress + i * PAGE_SIZE, Pa, PAGE_SIZE)) {
            GmuLog(Run, "gmu smmu map failed", Bo->GmuAddress + i * PAGE_SIZE, 0);
            return FALSE;
        }
    }
    return TRUE;
}

static VOID GmuFreeBos(A690_GMU_RUN *Run)
{
    GmuFreeBo(&Run->Hfi);
    GmuFreeBo(&Run->LogBuf);
    GmuFreeBo(&Run->Debug);
    GmuFreeBo(&Run->Dummy);
    GmuFreeBo(&Run->Icache);
}

// ---------------------------------------------------------------------------
// Firmware image parser and loader (a660_gmu.bin block format).
// ---------------------------------------------------------------------------

static BOOLEAN GmuReadFirmware(A690_GMU_RUN *Run, UCHAR **Image, ULONG *Length)
{
    static const UNICODE_STRING path = RTL_CONSTANT_STRING(
        L"\\SystemRoot\\System32\\drivers\\a690-gpu\\a660_gmu.bin");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    FILE_STANDARD_INFORMATION info;
    HANDLE file;
    NTSTATUS status;
    UCHAR *buffer;
    ULONG len;

    InitializeObjectAttributes(&oa, (PUNICODE_STRING)&path,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    status = ZwCreateFile(&file, GENERIC_READ | SYNCHRONIZE, &oa, &io, NULL,
                          FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL, 0);
    if (!NT_SUCCESS(status)) {
        GmuLog(Run, "gmu fw open failed", (ULONG_PTR)status, 0);
        return FALSE;
    }
    RtlZeroMemory(&info, sizeof(info));
    status = ZwQueryInformationFile(file, &io, &info, (ULONG)sizeof(info),
                                    FileStandardInformation);
    if (!NT_SUCCESS(status) || info.EndOfFile.QuadPart <= 0 ||
        info.EndOfFile.QuadPart > 0x100000) {
        GmuLog(Run, "gmu fw size rejected", (ULONG_PTR)status,
               (ULONG_PTR)info.EndOfFile.QuadPart);
        ZwClose(file);
        return FALSE;
    }
    len = (ULONG)info.EndOfFile.QuadPart;
    buffer = (UCHAR *)ExAllocatePool2(POOL_FLAG_NON_PAGED, len, A690_GMU_TAG);
    if (buffer == NULL) {
        GmuLog(Run, "gmu fw alloc failed", len, 0);
        ZwClose(file);
        return FALSE;
    }
    status = ZwReadFile(file, NULL, NULL, NULL, &io, buffer, len, NULL, NULL);
    ZwClose(file);
    if (!NT_SUCCESS(status) || (ULONG)io.Information != len) {
        GmuLog(Run, "gmu fw read failed", (ULONG_PTR)status,
               (ULONG_PTR)io.Information);
        ExFreePoolWithTag(buffer, A690_GMU_TAG);
        return FALSE;
    }
    GmuLog(Run, "gmu fw bytes", len, 0);
    *Image = buffer;
    *Length = len;
    return TRUE;
}

static BOOLEAN GmuInRegion(ULONG Address, ULONG Size, ULONG Base, ULONG RegionSize)
{
    return Address >= Base &&
           Address - Base < RegionSize &&
           Size <= RegionSize - (Address - Base);
}

static UCHAR *GmuFwFindMemory(A690_GMU_RUN *Run, ULONG Address, ULONG Size)
{
    A690_GMU_BO *regions[5];
    ULONG i;

    regions[0] = &Run->Icache;
    regions[1] = &Run->Dummy;
    regions[2] = &Run->Debug;
    regions[3] = &Run->LogBuf;
    regions[4] = &Run->Hfi;
    for (i = 0; i < (ULONG)RTL_NUMBER_OF(regions); i++) {
        A690_GMU_BO *bo = regions[i];

        if (GmuInRegion(Address, Size, bo->GmuAddress, bo->Size)) {
            return (UCHAR *)bo->Virtual + (Address - bo->GmuAddress);
        }
    }
    return NULL;
}

static VOID GmuFwPlaceBlock(A690_FW_LOAD *Load, ULONG Address, ULONG Size,
                            const UCHAR *Data)
{
    A690_GMU_RUN *Run = Load->Run;
    ULONG RegBase, Offset, i;

    if (GmuInRegion(Address, Size, A690_ITCM_BASE, A690_ITCM_SIZE) ||
        GmuInRegion(Address, Size, A690_DTCM_BASE, A690_DTCM_SIZE)) {
        if (Address < A690_ITCM_BASE + A690_ITCM_SIZE) {
            Offset = Address - A690_ITCM_BASE;
            RegBase = GMU_CM3_ITCM_START + Offset;
        } else {
            Offset = Address - A690_DTCM_BASE;
            RegBase = GMU_CM3_DTCM_START + Offset;
        }
        for (i = 0; i + 4u <= Size; i += 4u) {
            ULONG word;

            RtlCopyMemory(&word, Data + i, sizeof(word));
            GmuWrite(Run->Mmio, RegBase + i, word);
        }
        KeMemoryBarrier();
        for (i = 0; i + 4u <= Size; i += 4u) {
            ULONG word;

            RtlCopyMemory(&word, Data + i, sizeof(word));
            if (GmuRead(Run->Mmio, RegBase + i) != word) {
                if (Load->Mismatched == 0) {
                    Load->Mismatched = 1;
                    Load->FirstMismatch = Address + i;
                } else {
                    Load->Mismatched++;
                }
            }
        }
        Load->Written += Size;
        return;
    }

    {
        UCHAR *dest = GmuFwFindMemory(Run, Address, Size);

        if (dest != NULL) {
            RtlCopyMemory(dest, Data, Size);
            Load->Written += Size;
            return;
        }
    }
    if (Load->Unmatched == 0) {
        Load->FirstUnmatched = Address;
    }
    Load->Unmatched++;
}

static BOOLEAN GmuLoadFirmware(A690_GMU_RUN *Run, const UCHAR *Image, ULONG Length)
{
    A690_FW_LOAD load;
    ULONG offset = 0;

    RtlZeroMemory(&load, sizeof(load));
    load.Run = Run;

    while (offset + (ULONG)sizeof(A690_FW_BLOCK_HEADER) <= Length) {
        A690_FW_BLOCK_HEADER header;

        RtlCopyMemory(&header, Image + offset, sizeof(header));
        offset += (ULONG)sizeof(header);
        if (header.Size > Length - offset) {
            GmuLog(Run, "gmu fw malformed at", offset, header.Size);
            return FALSE;
        }
        if (header.Size != 0) {
            GmuFwPlaceBlock(&load, header.Address, header.Size, Image + offset);
        } else {
            load.Prealloc++;
        }
        offset += header.Size;
    }
    if (offset != Length) {
        GmuLog(Run, "gmu fw trailing bytes", offset, Length);
        return FALSE;
    }
    GmuLog(Run, "gmu fw written/mismatch", load.Written, load.Mismatched);
    GmuLog(Run, "gmu fw unmatched/prealloc", load.Unmatched, load.Prealloc);
    if (load.Mismatched != 0) {
        GmuLog(Run, "gmu fw mismatch at", load.FirstMismatch, 0);
        return FALSE;
    }
    if (load.Unmatched != 0) {
        GmuLog(Run, "gmu fw unplaced at", load.FirstUnmatched, 0);
        return FALSE;
    }
    return TRUE;
}

// ---------------------------------------------------------------------------
// RPMh / RSCC / PDC and CM3 boot.
// ---------------------------------------------------------------------------

static VOID GmuRpmhInit(A690_GMU_RUN *Run)
{
    volatile UCHAR *rscc = Run->Rscc;
    ULONG value = 0;

    GmuLog(Run, "gmu rpmh init", 0, 0);
    GmuWrite(rscc, RSCC_RSC_STATUS0_DRV0, RSCC_STATUS_SDE_CG_OFF);
    GmuWrite(rscc, RSCC_PDC_SLAVE_ID_DRV0, 1);
    GmuWrite(rscc, RSCC_HIDDEN_TCS_CMD0_DATA, 0);
    GmuWrite(rscc, RSCC_HIDDEN_TCS_CMD0_ADDR, 0);
    GmuWrite(rscc, RSCC_HIDDEN_TCS_CMD0_DATA + R(2), 0);
    GmuWrite(rscc, RSCC_HIDDEN_TCS_CMD0_ADDR + R(2), 0);
    GmuWrite(rscc, RSCC_HIDDEN_TCS_CMD0_DATA + R(4), 0x80000000u);
    GmuWrite(rscc, RSCC_HIDDEN_TCS_CMD0_ADDR + R(4), 0);
    GmuWrite(rscc, RSCC_OVERRIDE_START_ADDR, 0);
    GmuWrite(rscc, RSCC_PDC_SEQ_START_ADDR, 0x4520u);
    GmuWrite(rscc, RSCC_PDC_MATCH_VALUE_LO, 0x4510u);
    GmuWrite(rscc, RSCC_PDC_MATCH_VALUE_HI, 0x4514u);

    GmuWrite(rscc, RSCC_SEQ_MEM_0_DRV0 + R(0), 0xEAAAE5A0u);
    GmuWrite(rscc, RSCC_SEQ_MEM_0_DRV0 + R(1), 0xE1A1EBABu);
    GmuWrite(rscc, RSCC_SEQ_MEM_0_DRV0 + R(2), 0xA2E0A581u);
    GmuWrite(rscc, RSCC_SEQ_MEM_0_DRV0 + R(3), 0xECAC82E2u);
    GmuWrite(rscc, RSCC_SEQ_MEM_0_DRV0 + R(4), 0x0020EDADu);

    // a660/a690 family: the PDC sequence lives in the AOP, only the PDC
    // enable/start registers are programmed here.
    GmuWrite(Run->Pdc, PDC_GPU_SEQ_START_ADDR, 0);
    GmuWrite(Run->Pdc, PDC_GPU_ENABLE_PDC, GMU_PDC_ENABLE_VALUE);
    KeMemoryBarrier();

    // Leave the RSC parked until the wake handshake.
    GmuWrite(Run->Mmio, GMU_RSCC_CONTROL_REQ, GMU_RSCC_REQ_SLEEP);
    if (!GmuPoll(rscc, RSCC_RSC_STATUS0_DRV0, RSCC_STATUS_RSC_OFF,
                 RSCC_STATUS_RSC_OFF, GMU_POLL_COUNT, &value)) {
        GmuLog(Run, "gmu rsc park timeout, status", value, 0);
    } else {
        GmuLog(Run, "gmu rsc parked, status", value, 0);
    }
    GmuWrite(Run->Mmio, GMU_RSCC_CONTROL_REQ, 0);
}

static BOOLEAN GmuRpmhStart(A690_GMU_RUN *Run)
{
    ULONG value = 0;

    GmuLog(Run, "gmu rpmh start", 0, 0);
    GmuWrite(Run->Mmio, GMU_RSCC_CONTROL_REQ, GMU_RSCC_REQ_WAKE);
    KeMemoryBarrier();
    if (!GmuPoll(Run->Mmio, GMU_RSCC_CONTROL_ACK, GMU_RSCC_REQ_WAKE,
                 GMU_RSCC_REQ_WAKE, GMU_POLL_COUNT, &value)) {
        GmuLog(Run, "gmu rsc wake not acked, ack", value, 0);
        return FALSE;
    }
    if (!GmuPoll(Run->Rscc, RSCC_SEQ_BUSY_DRV0, 0xFFFFFFFFu, 0, GMU_POLL_COUNT,
                 &value)) {
        GmuLog(Run, "gmu rsc sequence stuck, busy", value, 0);
        return FALSE;
    }
    GmuWrite(Run->Mmio, GMU_RSCC_CONTROL_REQ, 0);
    GmuLog(Run, "gmu rpmh started", 0, 0);
    return TRUE;
}

static BOOLEAN GmuBoot(A690_GMU_RUN *Run, const UCHAR *Image, ULONG Length)
{
    ULONG value, want, mask;

    GmuLog(Run, "gmu sysreset at entry", GmuRead(Run->Mmio, GMU_CM3_SYSRESET), 0);
    GmuWrite(Run->Mmio, GMU_CM3_SYSRESET, 1);

    GmuRpmhInit(Run);

    GmuWrite(Run->Mmio, GMU_AO_HOST_INTERRUPT_CLR, 0xFFFFFFFFu);
    GmuWrite(Run->Mmio, GMU_AO_HOST_INTERRUPT_MASK, 0xFFFFFFFFu);

    GmuWrite(Run->Mmio, GMU_CX_FALNEXT_INTF, 1);
    GmuWrite(Run->Mmio, GMU_CX_FAL_INTF, 1);
    GmuWrite(Run->Mmio, GMU_GENERAL_7, 1);

    if (!GmuRpmhStart(Run)) {
        return FALSE;
    }

    GmuLog(Run, "gmu fw load", Length, 0);
    if (!GmuLoadFirmware(Run, Image, Length)) {
        return FALSE;
    }

    GmuWrite(Run->Mmio, GMU_CM3_FW_INIT_RESULT, 0);
    GmuWrite(Run->Mmio, GMU_CM3_BOOT_CONFIG, GMU_BOOT_CONFIG_VALUE);
    GmuWrite(Run->Mmio, GMU_HFI_QTBL_ADDR, GMU_HFI_ADDRESS);
    GmuWrite(Run->Mmio, GMU_HFI_QTBL_INFO, 1);
    GmuWrite(Run->Mmio, GMU_AHB_FENCE_RANGE_0, GMU_AHB_FENCE_RANGE_VALUE);
    GmuWrite(Run->Mmio, GMU_CM3_CFG, GMU_CM3_CFG_VALUE);
    GmuWrite(Run->Mmio, GMU_HFI_SFR_ADDR, A690_GMU_CHIP_ID);
    GmuWrite(Run->Mmio, GMU_PWR_COL_CP_MSG,
             GMU_LOG_ADDRESS | (GMU_LOG_SIZE / PAGE_SIZE - 1u));

    GmuWrite(Run->Mmio, GMU_SYS_BUS_CONFIG, 1);
    GmuWrite(Run->Mmio, GMU_ICACHE_CONFIG, 1);
    GmuWrite(Run->Mmio, GMU_DCACHE_CONFIG, 1);
    GmuWrite(Run->Mmio, GMU_PWR_COL_INTER_FRAME_CTRL, GMU_PWR_COL_IFC_ACTIVE);
    value = GmuRead(Run->Mmio, GMU_RPMH_CTRL);
    GmuWrite(Run->Mmio, GMU_RPMH_CTRL,
             value | GMU_RPMH_INTERFACE_ENABLE | GMU_RPMH_LLC_VOTE_ENABLE |
             GMU_RPMH_DDR_VOTE_ENABLE | GMU_RPMH_MX_VOTE_ENABLE |
             GMU_RPMH_CX_VOTE_ENABLE | GMU_RPMH_GFX_VOTE_ENABLE);

    value = GmuRead(Run->Mmio, GMU_CM3_DTCM_START + GMU_FW_VERSION_AT_DTCM);
    GmuLog(Run, "gmu fw version word", value, 0);
    if (value <= GMU_FW_VERSION_OLD_MAX) {
        mask = 0xFFFFFFFFu;
        want = GMU_FW_READY_OLD;
    } else {
        mask = GMU_FW_READY_NEW_MASK;
        want = GMU_FW_READY_NEW;
    }

    GmuLog(Run, "gmu release reset, expecting", want, mask);
    GmuLog(Run, "gmu counter before release",
           GmuRead(Run->Mmio, GMU_ALWAYS_ON_COUNTER_L), 0);
    GmuLog(Run, "gmu sptprac status",
           GmuRead(Run->Mmio, GMU_SPTPRAC_PWR_CLK_STATUS), 0);
    GmuLog(Run, "gmu boot config readback",
           GmuRead(Run->Mmio, GMU_CM3_BOOT_CONFIG),
           GmuRead(Run->Mmio, GMU_HFI_QTBL_ADDR));
    GmuLog(Run, "gmu cm3 cfg readback",
           GmuRead(Run->Mmio, GMU_CM3_CFG), 0);

    GmuWrite(Run->Mmio, GMU_CM3_SYSRESET, 1);
    GmuWrite(Run->Mmio, GMU_PWR_COL_CP_RESP, 0);
    GmuWrite(Run->Mmio, GMU_CM3_SYSRESET, 0);

    if (!GmuPoll(Run->Mmio, GMU_CM3_FW_INIT_RESULT, mask, want,
                 GMU_INIT_POLL_COUNT, &value)) {
        GmuLog(Run, "gmu fw init timeout, result", value, 0);
        GmuLog(Run, "gmu counter after timeout",
               GmuRead(Run->Mmio, GMU_ALWAYS_ON_COUNTER_L), 0);
        GmuLog(Run, "gmu sysreset readback",
               GmuRead(Run->Mmio, GMU_CM3_SYSRESET), 0);
        GmuLog(Run, "gmu hfi ctrl status/version",
               GmuRead(Run->Mmio, GMU_HFI_CTRL_STATUS),
               GmuRead(Run->Mmio, GMU_HFI_VERSION_INFO));
        GmuLog(Run, "gmu rscc status",
               GmuRead(Run->Rscc, RSCC_RSC_STATUS0_DRV0),
               GmuRead(Run->Mmio, GMU_HFI_VERSION_INFO));
        return FALSE;
    }
    GmuLog(Run, "gmu fw init result", value, 0);
    GmuLog(Run, "gmu counter after init",
           GmuRead(Run->Mmio, GMU_ALWAYS_ON_COUNTER_L), 0);
    return TRUE;
}

// ---------------------------------------------------------------------------
// HFI shared queues and non-legacy start sequence.
// ---------------------------------------------------------------------------

static VOID GmuHfiPrepare(A690_GMU_RUN *Run)
{
    UCHAR *base = (UCHAR *)Run->Hfi.Virtual;
    volatile A690_HFI_TABLE_HEADER *table;
    volatile A690_HFI_QUEUE_HEADER *headers;
    ULONG i;

    RtlZeroMemory(base, GMU_HFI_SIZE);
    table = (volatile A690_HFI_TABLE_HEADER *)base;
    headers = (volatile A690_HFI_QUEUE_HEADER *)(base + sizeof(*table));
    Run->HfiChannel.Table = table;
    Run->HfiChannel.Headers = headers;
    Run->HfiChannel.Command = (volatile ULONG *)(base + GMU_HFI_QUEUE_STRIDE);
    Run->HfiChannel.Response =
        (volatile ULONG *)(base + 2u * GMU_HFI_QUEUE_STRIDE);
    Run->HfiChannel.Seqnum = 0;

    table->Version = 0;
    // Linux mainline writes the byte size here; the firmware only uses the
    // queue header offsets, but match the Linux value for a660/a690.
    table->Size = (ULONG)(sizeof(*table) +
                          GMU_HFI_QUEUE_COUNT * sizeof(A690_HFI_QUEUE_HEADER));
    table->Qhdr0Offset = (ULONG)(sizeof(*table) / sizeof(ULONG));
    table->QhdrSize = (ULONG)(sizeof(A690_HFI_QUEUE_HEADER) / sizeof(ULONG));
    table->NumQueues = GMU_HFI_QUEUE_COUNT;
    table->ActiveQueues = GMU_HFI_QUEUE_COUNT;

    for (i = 0; i < GMU_HFI_QUEUE_COUNT; i++) {
        volatile A690_HFI_QUEUE_HEADER *h = &headers[i];

        h->Status = 1;
        h->Iova = GMU_HFI_ADDRESS + (i + 1u) * GMU_HFI_QUEUE_STRIDE;
        h->Type = (10u << 8) | i;
        h->Size = GMU_HFI_QUEUE_DWORDS;
        h->MsgSize = 0;
        h->Dropped = 0;
        h->RxWatermark = 1;
        h->TxWatermark = 1;
        h->RxRequest = 1;
        h->TxRequest = 0;
        h->ReadIndex = 0;
        h->WriteIndex = 0;
    }
    KeMemoryBarrier();
    GmuLog(Run, "hfi table laid out at", GMU_HFI_ADDRESS, table->Size);
    GmuLog(Run, "hfi qhdr iova0/iova1", headers[0].Iova, headers[1].Iova);
}

static BOOLEAN GmuHfiSend(A690_GMU_RUN *Run, ULONG Id, ULONG *Message,
                          ULONG Dwords, ULONG *Payload, ULONG PayloadDwords)
{
    A690_HFI_CHANNEL *hfi = &Run->HfiChannel;
    volatile A690_HFI_QUEUE_HEADER *cmd = &hfi->Headers[0];
    volatile A690_HFI_QUEUE_HEADER *rsp = &hfi->Headers[1];
    ULONG seqnum;
    ULONG index, space, i, waited;
    ULONG response[HFI_RESPONSE_DWORDS];
    ULONG info = 0;
    BOOLEAN got = FALSE;

    if (Message == NULL || Dwords == 0 || Dwords > GMU_HFI_QUEUE_DWORDS / 2u) {
        return FALSE;
    }
    hfi->Seqnum = (hfi->Seqnum + 1u) % 0xFFFu;
    seqnum = hfi->Seqnum;
    Message[0] = (seqnum << 20) | (HFI_MSG_CMD << 16) |
                 ((Dwords & 0xFFu) << 8) | (Id & 0xFFu);
    GmuLog(Run, "hfi send id", Id, Dwords);

    index = cmd->WriteIndex;
    space = (cmd->ReadIndex - index - 1u) % GMU_HFI_QUEUE_DWORDS;
    if (space < Dwords) {
        cmd->Dropped++;
        GmuLog(Run, "hfi command queue full", index, cmd->ReadIndex);
        return FALSE;
    }
    for (i = 0; i < Dwords; i++) {
        hfi->Command[index] = Message[i];
        index = (index + 1u) % GMU_HFI_QUEUE_DWORDS;
    }
    while ((index % 4u) != 0) {
        hfi->Command[index] = 0xFAFAFAFAu;
        index = (index + 1u) % GMU_HFI_QUEUE_DWORDS;
    }
    cmd->WriteIndex = index;
    KeMemoryBarrier();
    GmuWrite(Run->Mmio, GMU_HOST2GMU_INTR_SET, 0x01u);

    for (waited = 0; waited < 2000u; waited++) {
        info = GmuRead(Run->Mmio, GMU_GMU2HOST_INTR_INFO);
        if ((info & GMU_INTR_INFO_MSGQ) != 0) {
            got = TRUE;
            break;
        }
        if (rsp->WriteIndex != rsp->ReadIndex) {
            GmuLog(Run, "hfi answer without interrupt", waited, info);
            got = TRUE;
            break;
        }
        KeStallExecutionProcessor(100);
    }
    if (!got) {
        GmuLog(Run, "hfi no answer, intr info", info,
               GmuRead(Run->Mmio, GMU_GMU2HOST_INTR_INFO));
        GmuLog(Run, "hfi cmd rd/wr", cmd->ReadIndex, cmd->WriteIndex);
        GmuLog(Run, "hfi cmd status/dropped", cmd->Status, cmd->Dropped);
        GmuLog(Run, "hfi rsp rd/wr", rsp->ReadIndex, rsp->WriteIndex);
        GmuLog(Run, "hfi ctrl status/version",
               GmuRead(Run->Mmio, GMU_HFI_CTRL_STATUS),
               GmuRead(Run->Mmio, GMU_HFI_VERSION_INFO));
        GmuLog(Run, "hfi fw init result",
               GmuRead(Run->Mmio, GMU_CM3_FW_INIT_RESULT), 0);
        return FALSE;
    }
    if ((info & GMU_INTR_INFO_MSGQ) != 0) {
        GmuWrite(Run->Mmio, GMU_GMU2HOST_INTR_CLR, GMU_INTR_INFO_MSGQ);
    }

    for (i = 0; i < 8u; i++) {
        ULONG ridx, widx, hdr, size, j;

        if (rsp->ReadIndex == rsp->WriteIndex) {
            GmuLog(Run, "hfi response queue empty", i, 0);
            return FALSE;
        }
        ridx = rsp->ReadIndex;
        widx = rsp->WriteIndex;
        hdr = hfi->Response[ridx];
        size = HFI_HEADER_SIZE(hdr);
        if (size < 3u || size > HFI_RESPONSE_DWORDS) {
            GmuLog(Run, "hfi bad response size", size, hdr);
            rsp->ReadIndex = widx;
            return FALSE;
        }
        for (j = 0; j < size; j++) {
            response[j] = hfi->Response[ridx];
            ridx = (ridx + 1u) % GMU_HFI_QUEUE_DWORDS;
        }
        ridx = (ridx + 3u) & ~3u;
        ridx %= GMU_HFI_QUEUE_DWORDS;
        KeMemoryBarrier();
        rsp->ReadIndex = ridx;

        if (HFI_HEADER_ID(response[0]) == HFI_F2H_MSG_ERROR) {
            GmuLog(Run, "hfi gmu error code", response[1], response[2]);
            continue;
        }
        if (HFI_HEADER_SEQNUM(response[1]) != seqnum) {
            GmuLog(Run, "hfi unexpected response", response[0], response[1]);
            continue;
        }
        if (response[2] != 0) {
            GmuLog(Run, "hfi message error", Id, response[2]);
            return FALSE;
        }
        if (Payload != NULL && PayloadDwords != 0) {
            ULONG copy = size - 3u;

            if (copy > PayloadDwords) {
                copy = PayloadDwords;
            }
            RtlCopyMemory(Payload, &response[3], copy * sizeof(ULONG));
        }
        GmuLog(Run, "hfi acked id", Id, seqnum);
        return TRUE;
    }
    GmuLog(Run, "hfi no matching answer", seqnum, 0);
    return FALSE;
}

// Approximate SC8280XP RPMh level lists; TODO: verify against a cmd-db dump.
static const USHORT g_GfxArcLevels[] = {
    0, 48, 64, 128, 144, 192, 224, 256, 320, 384, 416
};
static const USHORT g_CxArcLevels[] = {
    0, 16, 64, 128, 192, 256, 320, 384, 416
};
static const USHORT g_MxArcLevels[] = {
    0, 16, 128, 192, 224, 256, 320, 384, 416
};

typedef struct _A690_OPP {
    ULONG FreqKhz;
    ULONG Level;
} A690_OPP;

// SC8280XP GPU/GMU OPP levels from sc8280xp.dtsi (RPMH_REGULATOR_LEVEL_*).
static const A690_OPP g_GpuOpps[] = {
    { 0, 0 },
    { 270000, 64 },     /* LOW_SVS */
    { 410000, 128 },    /* SVS */
    { 500000, 192 },    /* SVS_L1 */
    { 547000, 224 },    /* SVS_L2 */
    { 606000, 256 },    /* NOM */
    { 640000, 320 },    /* NOM_L1 */
    { 655000, 384 },    /* TURBO */
    { 690000, 416 },    /* TURBO_L1 */
};
static const A690_OPP g_GmuOpps[] = {
    { 0, 0 },
    { 200000, 48 },     /* MIN_SVS */
    { 500000, 128 },    /* SVS */
};

static ULONG GmuArcVote(const USHORT *Primary, ULONG PrimaryCount, ULONG Level)
{
    ULONG pindex = 0, sindex = 0, j;
    ULONG selected;

    for (j = 0; j < PrimaryCount; j++) {
        if (Primary[j] >= Level) {
            pindex = j;
            break;
        }
        pindex = j;
    }
    if (j == PrimaryCount) {
        pindex = PrimaryCount - 1u;
    }
    selected = Primary[pindex];
    sindex = (ULONG)RTL_NUMBER_OF(g_MxArcLevels) - 1u;
    for (j = 0; j < (ULONG)RTL_NUMBER_OF(g_MxArcLevels); j++) {
        if (g_MxArcLevels[j] >= selected) {
            sindex = j;
            break;
        }
    }
    return ((ULONG)selected << 16) | ((sindex & 0xFFu) << 8) | (pindex & 0xFFu);
}

static BOOLEAN GmuHfiSendPerfTable(A690_GMU_RUN *Run)
{
    A690_HFI_PERF_TABLE msg;
    ULONG i;

    RtlZeroMemory(&msg, sizeof(msg));
    msg.NumGpuLevels = (ULONG)RTL_NUMBER_OF(g_GpuOpps);
    msg.NumGmuLevels = (ULONG)RTL_NUMBER_OF(g_GmuOpps);
    for (i = 0; i < (ULONG)RTL_NUMBER_OF(g_GpuOpps); i++) {
        msg.GxVotes[i].Vote = GmuArcVote(g_GfxArcLevels,
                                         (ULONG)RTL_NUMBER_OF(g_GfxArcLevels),
                                         g_GpuOpps[i].Level);
        msg.GxVotes[i].Acd = 0xFFFFFFFFu;
        msg.GxVotes[i].Freq = g_GpuOpps[i].FreqKhz;
    }
    for (i = 0; i < (ULONG)RTL_NUMBER_OF(g_GmuOpps); i++) {
        msg.CxVotes[i].Vote = GmuArcVote(g_CxArcLevels,
                                         (ULONG)RTL_NUMBER_OF(g_CxArcLevels),
                                         g_GmuOpps[i].Level);
        msg.CxVotes[i].Freq = g_GmuOpps[i].FreqKhz;
    }
    GmuLog(Run, "hfi perf gpu/gmu levels", msg.NumGpuLevels, msg.NumGmuLevels);
    return GmuHfiSend(Run, HFI_H2F_MSG_PERF_TABLE, (ULONG *)&msg,
                      (ULONG)(sizeof(msg) / sizeof(ULONG)), NULL, 0);
}

static BOOLEAN GmuHfiSendBwTable(A690_GMU_RUN *Run)
{
    A690_HFI_BW_TABLE msg;

    RtlZeroMemory(&msg, sizeof(msg));
    msg.BwLevelNum = 1;
    msg.DdrCmdsNum = 3;
    msg.DdrWaitBitmask = 0x01u;
    msg.DdrCmdsAddrs[0] = 0x50004u;
    msg.DdrCmdsAddrs[1] = 0x50000u;
    msg.DdrCmdsAddrs[2] = 0x500acu;
    msg.DdrCmdsData[0][0] = 0x40000000u;
    msg.DdrCmdsData[0][1] = 0x40000000u;
    msg.DdrCmdsData[0][2] = 0x40000000u;
    msg.CnocCmdsNum = 1;
    msg.CnocWaitBitmask = 0x01u;
    msg.CnocCmdsAddrs[0] = 0x5003cu;
    msg.CnocCmdsData[0][0] = 0x40000000u;
    msg.CnocCmdsData[1][0] = 0x60000001u;
    return GmuHfiSend(Run, HFI_H2F_MSG_BW_TABLE, (ULONG *)&msg,
                      (ULONG)(sizeof(msg) / sizeof(ULONG)), NULL, 0);
}

static VOID GmuHfiSendVote(A690_GMU_RUN *Run)
{
    A690_HFI_VOTE msg;

    RtlZeroMemory(&msg, sizeof(msg));
    msg.AckType = 1;
    msg.Freq = 1;       /* lowest non-off GPU OPP: 270 MHz */
    msg.Bw = 0;
    if (GmuHfiSend(Run, HFI_H2F_MSG_GX_BW_PERF_VOTE, (ULONG *)&msg,
                   (ULONG)(sizeof(msg) / sizeof(ULONG)), NULL, 0)) {
        GmuLog(Run, "hfi gx vote ok, index", msg.Freq, 0);
    } else {
        GmuLog(Run, "hfi gx vote failed", msg.Freq, 0);
    }
}

static BOOLEAN GmuHfiStart(A690_GMU_RUN *Run)
{
    A690_HFI_CORE_START core;
    ULONG value = 0;

    GmuWrite(Run->Mmio, GMU_GMU2HOST_INTR_CLR, 0xFFFFFFFFu);
    GmuWrite(Run->Mmio, GMU_GMU2HOST_INTR_MASK, 0);
    GmuLog(Run, "hfi unmasked, mask now",
           GmuRead(Run->Mmio, GMU_GMU2HOST_INTR_MASK), 0);

    GmuWrite(Run->Mmio, GMU_HFI_CTRL_INIT, 1);
    if (!GmuPoll(Run->Mmio, GMU_HFI_CTRL_STATUS, 1u, 1u, GMU_POLL_COUNT, &value)) {
        GmuLog(Run, "hfi ctrl init timeout", value, 0);
        return FALSE;
    }
    GmuLog(Run, "hfi ctrl status", value, 0);
    GmuLog(Run, "hfi intr info before send",
           GmuRead(Run->Mmio, GMU_GMU2HOST_INTR_INFO), 0);

    if (!GmuHfiSendPerfTable(Run)) {
        GmuLog(Run, "hfi perf table failed", 0, 0);
        return FALSE;
    }
    if (!GmuHfiSendBwTable(Run)) {
        GmuLog(Run, "hfi bw table failed", 0, 0);
        return FALSE;
    }
    RtlZeroMemory(&core, sizeof(core));
    if (!GmuHfiSend(Run, HFI_H2F_MSG_CORE_FW_START, (ULONG *)&core,
                    (ULONG)(sizeof(core) / sizeof(ULONG)), NULL, 0)) {
        GmuLog(Run, "hfi core fw start failed", 0, 0);
        return FALSE;
    }
    RtlZeroMemory(&core, sizeof(core));
    if (!GmuHfiSend(Run, HFI_H2F_MSG_START, (ULONG *)&core, 1u, NULL, 0)) {
        GmuLog(Run, "hfi start failed", 0, 0);
        return FALSE;
    }
    GmuLog(Run, "hfi sequence complete, version",
           GmuRead(Run->Mmio, GMU_HFI_VERSION_INFO), 0);
    GmuLog(Run, "hfi ctrl status after", GmuRead(Run->Mmio, GMU_HFI_CTRL_STATUS),
           GmuRead(Run->Mmio, GMU_CM3_FW_INIT_RESULT));
    return TRUE;
}

// Ask the GMU for GX rail power (new-style OOB GPU_SET: request bit 30, ack 31).
static BOOLEAN GmuOobGpuSet(A690_GMU_RUN *Run)
{
    ULONG value = 0, waited;

    GmuWrite(Run->Mmio, GMU_HOST2GMU_INTR_SET, GMU_HOST2GMU_OOB_GPU_SET);
    for (waited = 0; waited < 1000u; waited++) {
        value = GmuRead(Run->Mmio, GMU_GMU2HOST_INTR_INFO);
        if ((value & GMU_INTR_INFO_OOB_GPU_ACK) != 0) {
            break;
        }
        KeStallExecutionProcessor(100);
    }
    GmuLog(Run, "oob gpu set waits/info", waited, value);
    if ((value & GMU_INTR_INFO_OOB_GPU_ACK) == 0) {
        return FALSE;
    }
    GmuWrite(Run->Mmio, GMU_GMU2HOST_INTR_CLR, GMU_INTR_INFO_OOB_GPU_ACK);
    return TRUE;
}

// Build the 3-queue non-legacy HFI table before the GMU reads it at boot.
static BOOLEAN GmuSetupSmmu(A690_GMU_RUN *Run)
{
    ULONGLONG par;

    if (!A690SmmuInit(&Run->Smmu, Run->Log)) {
        GmuLog(Run, "gmu smmu init failed", 0, 0);
        return FALSE;
    }
    GmuLog(Run, "gmu smmu init ok", 0, 0);

    if (!GmuAllocBo(Run, &Run->Icache, GMU_ICACHE_ADDRESS, GMU_ICACHE_SIZE) ||
        !GmuAllocBo(Run, &Run->Dummy, GMU_DUMMY_ADDRESS, GMU_DUMMY_SIZE) ||
        !GmuAllocBo(Run, &Run->Debug, GMU_DEBUG_ADDRESS, GMU_DEBUG_SIZE) ||
        !GmuAllocBo(Run, &Run->LogBuf, GMU_LOG_ADDRESS, GMU_LOG_SIZE) ||
        !GmuAllocBo(Run, &Run->Hfi, GMU_HFI_ADDRESS, GMU_HFI_SIZE)) {
        return FALSE;
    }
    GmuLog(Run, "gmu buffers allocated", GMU_ICACHE_SIZE,
           GMU_DUMMY_SIZE + GMU_DEBUG_SIZE + GMU_LOG_SIZE + GMU_HFI_SIZE);

    if (!GmuMapBo(Run, &Run->Icache) ||
        !GmuMapBo(Run, &Run->Dummy) ||
        !GmuMapBo(Run, &Run->Debug) ||
        !GmuMapBo(Run, &Run->LogBuf) ||
        !GmuMapBo(Run, &Run->Hfi)) {
        return FALSE;
    }
    GmuLog(Run, "gmu smmu mapped, table bytes used", Run->Smmu.TableUsed, 0);

    if (!A690SmmuCommit(&Run->Smmu, A690_SMMU_SID_GMU, A690_SMMU_SID_MASK)) {
        GmuLog(Run, "gmu smmu commit failed", 0, 0);
        return FALSE;
    }
    GmuLog(Run, "gmu smmu committed, sid/mask", A690_SMMU_SID_GMU,
           A690_SMMU_SID_MASK);

    // Let the SMMU itself translate representative GMU addresses.
    par = A690SmmuTranslate(&Run->Smmu, GMU_ICACHE_ADDRESS);
    GmuLog(Run, "smmu xlate icache lo/hi", (ULONG_PTR)par,
           (ULONG_PTR)(par >> 32));
    par = A690SmmuTranslate(&Run->Smmu, GMU_HFI_ADDRESS);
    GmuLog(Run, "smmu xlate hfi lo/hi", (ULONG_PTR)par,
           (ULONG_PTR)(par >> 32));
    A690SmmuEnableFaultStall(&Run->Smmu);
    return TRUE;
}

static ULONG GmuCountNonZero(const VOID *Virtual, ULONG Size, ULONG *FirstWord)
{
    const ULONG *words = (const ULONG *)Virtual;
    ULONG count = Size / 4u;
    ULONG nonzero = 0, i;

    if (FirstWord != NULL) {
        *FirstWord = 0;
    }
    for (i = 0; i < count; i++) {
        if (words[i] != 0) {
            if (nonzero == 0 && FirstWord != NULL) {
                *FirstWord = words[i];
            }
            nonzero++;
        }
    }
    return nonzero;
}

static BOOLEAN GmuRun(A690_LOG_FN Log, ULONG Phase)
{
    A690_GMU_RUN *run = &g_GmuRun;
    PHYSICAL_ADDRESS pa;
    BOOLEAN ok = FALSE;

    RtlZeroMemory(run, sizeof(*run));
    run->Log = Log;

    pa.QuadPart = (LONGLONG)A690_GMU_BASE;
    run->Mmio = (volatile UCHAR *)MmMapIoSpaceEx(
        pa, A690_GMU_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)A690_GMU_RSCC_BASE;
    run->Rscc = (volatile UCHAR *)MmMapIoSpaceEx(
        pa, A690_GMU_RSCC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)A690_GMU_PDC_BASE;
    run->Pdc = (volatile UCHAR *)MmMapIoSpaceEx(
        pa, A690_GMU_PDC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (run->Mmio == NULL || run->Rscc == NULL || run->Pdc == NULL) {
        GmuLog(run, "gmu register map failed", (ULONG_PTR)run->Mmio,
               (ULONG_PTR)run->Rscc);
        goto out;
    }
    GmuLog(run, "gmu registers mapped", 0, 0);

    if (!GmuSetupSmmu(run)) {
        goto out;
    }
    if (Phase == 0u) {
        GmuLog(run, "gmu phase stop after smmu", 0, 0);
        A690SmmuReportFaults(&run->Smmu);
        ok = TRUE;
        goto out;
    }
    GmuHfiPrepare(run);

    if (!GmuReadFirmware(run, &run->Image, &run->ImageSize)) {
        goto out;
    }
    ok = GmuBoot(run, run->Image, run->ImageSize);
    GmuLog(run, "gmu boot returned", ok ? 1 : 0, 0);
    A690SmmuReportFaults(&run->Smmu);
    if (Phase == 1u) {
        GmuLog(run, "gmu phase stop after boot", ok ? 1 : 0, 0);
        goto out;
    }

    if (ok) {
        ok = GmuHfiStart(run);
        GmuLog(run, "gmu hfi start returned", ok ? 1 : 0, 0);
        if (ok) {
            GmuHfiSendVote(run);
            GmuLog(run, "oob gpu set result", GmuOobGpuSet(run) ? 1 : 0, 0);
            {
                ULONG firstLog = 0, firstRsp = 0;
                ULONG logWords = GmuCountNonZero(run->LogBuf.Virtual,
                                                  GMU_LOG_SIZE, &firstLog);
                ULONG rspWords = GmuCountNonZero(
                    (UCHAR *)run->Hfi.Virtual + 2u * GMU_HFI_QUEUE_STRIDE,
                    GMU_HFI_QUEUE_STRIDE, &firstRsp);

                GmuLog(run, "gmu log nonzero/first", logWords, firstLog);
                GmuLog(run, "hfi rsp nonzero/first", rspWords, firstRsp);
            }
        }
    }
    GmuLog(run, "gmu final fw init/hfi ver",
           GmuRead(run->Mmio, GMU_CM3_FW_INIT_RESULT),
           GmuRead(run->Mmio, GMU_HFI_VERSION_INFO));
    GmuLog(run, "gmu final counter/ctrl",
           GmuRead(run->Mmio, GMU_ALWAYS_ON_COUNTER_L),
           GmuRead(run->Mmio, GMU_HFI_CTRL_STATUS));
    A690SmmuReportFaults(&run->Smmu);

out:
    if (run->Image != NULL) {
        ExFreePoolWithTag(run->Image, A690_GMU_TAG);
        run->Image = NULL;
        run->ImageSize = 0;
    }
    if (!run->Smmu.Committed) {
        GmuFreeBos(run);
        A690SmmuFree(&run->Smmu);
    } else {
        GmuLog(run, "gmu state retained, smmu committed",
               run->Smmu.TableUsed, 0);
    }
    if (run->Pdc != NULL) {
        MmUnmapIoSpace((PVOID)run->Pdc, A690_GMU_PDC_SIZE);
        run->Pdc = NULL;
    }
    if (run->Rscc != NULL) {
        MmUnmapIoSpace((PVOID)run->Rscc, A690_GMU_RSCC_SIZE);
        run->Rscc = NULL;
    }
    if (run->Mmio != NULL) {
        MmUnmapIoSpace((PVOID)run->Mmio, A690_GMU_SIZE);
        run->Mmio = NULL;
    }
    return ok;
}

BOOLEAN A690GmuStart(A690_LOG_FN Log, ULONG Phase)
{
    if (g_GmuAttempted) {
        if (Log != NULL) {
            Log("gmu already attempted, result", g_GmuSucceeded ? 1 : 0, 0);
        }
        return g_GmuSucceeded;
    }
    g_GmuAttempted = TRUE;
    if (Phase > 2u) {
        Phase = 2u;
    }
    g_GmuSucceeded = GmuRun(Log, Phase);
    return g_GmuSucceeded;
}
