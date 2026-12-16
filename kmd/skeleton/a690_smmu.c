// Independent implementation of the stage-1 translation setup for the GPU
// SMMU-500 on SC8280XP.  Register offsets and LPAE descriptor layout follow the
// Arm SMMUv2 architecture; the stream/context-bank sequence follows the
// reference behavior (S1 translate, S2 bypass, QCOM SID match).
#include <ntddk.h>

#include "a690_smmu.h"

// Global register space 0.
#define SMMU_SCR0             0x000u
#define SMMU_SIDR0            0x020u
#define SMMU_SIDR1            0x024u
#define SMMU_SIDR2            0x028u
#define SMMU_SGFSR            0x048u
#define SMMU_SGFSYNR0         0x050u
#define SMMU_SGFSYNR1         0x054u
#define SMMU_SMR(n)           (0x800u + 4u * (n))
#define SMMU_S2CR(n)          (0xC00u + 4u * (n))
// Global register space 1 (starts one 4 KB page in).
#define SMMU_CBAR(n)          (0x1000u + 4u * (n))
#define SMMU_CBA2R(n)         (0x1800u + 4u * (n))

#define SMMU_SCR0_CLIENTPD    (1u << 0)
#define SMMU_SMR_VALID        (1u << 31)
#define SMMU_SMR_MASK_SHIFT   16u
#define SMMU_S2CR_TYPE_TRANS  (0u << 16)
#define SMMU_CBAR_TYPE_S1_S2_BYPASS (1u << 16)
#define SMMU_CBAR_S1_BPSHCFG_NSH    (3u << 8)
#define SMMU_CBAR_S1_MEMATTR_WB     (0xFu << 12)
#define SMMU_CBA2R_VA64       (1u << 0)

// Per context bank, relative to the start of that bank's 4 KB page.
#define SMMU_CB_SCTLR         0x000u
#define SMMU_CB_TCR2          0x010u
#define SMMU_CB_TTBR0_LO      0x020u
#define SMMU_CB_TTBR0_HI      0x024u
#define SMMU_CB_TCR           0x030u
#define SMMU_CB_CONTEXTIDR    0x034u
#define SMMU_CB_MAIR0         0x038u
#define SMMU_CB_MAIR1         0x03Cu
#define SMMU_CB_PAR           0x050u
#define SMMU_CB_FSR           0x058u
#define SMMU_CB_FAR_LO        0x060u
#define SMMU_CB_FAR_HI        0x064u
#define SMMU_CB_FSYNR0        0x068u
#define SMMU_CB_TLBIALL       0x618u
#define SMMU_CB_TLBSYNC       0x7F0u
#define SMMU_CB_TLBSTATUS     0x7F4u
#define SMMU_CB_ATS1PR        0x800u
#define SMMU_CB_ATSR          0x8F0u

#define SMMU_CB_SCTLR_M       (1u << 0)
#define SMMU_CB_SCTLR_TRE     (1u << 1)
#define SMMU_CB_SCTLR_AFE     (1u << 2)
#define SMMU_CB_SCTLR_CFRE    (1u << 5)
#define SMMU_CB_SCTLR_CFCFG   (1u << 7)

// 32-bit input addresses, 4 KB granule, non-cacheable table walks.
#define SMMU_TCR_T0SZ_32      (32u << 0)
#define SMMU_TCR_EPD1         (1u << 23)
#define SMMU_TCR_IRGN0_NC     (0u << 8)
#define SMMU_TCR_ORGN0_NC     (0u << 10)
#define SMMU_TCR_SH0_NONE     (0u << 12)
#define SMMU_TCR_TG0_4K       (0u << 14)
#define SMMU_TCR2_VALUE       ((7u << 15) | (1u << 4))

// MAIR attribute 0: normal memory, inner and outer non-cacheable.
#define SMMU_MAIR0_VALUE      0x00000044u

#define PTE_VALID             0x1ULL
#define PTE_TABLE             0x3ULL
#define PTE_PAGE              0x3ULL
#define PTE_ATTRINDX(n)       (((ULONGLONG)(n)) << 2)
#define PTE_AP_RW             (0ULL << 6)
#define PTE_SH_NONE           (0ULL << 8)
#define PTE_AF                (1ULL << 10)
#define PTE_ADDR_MASK         0x0000FFFFFFFFF000ULL

#define LEVEL_BITS            9u
#define ENTRIES_PER_TABLE     512u
#define TABLE_BYTES           (ENTRIES_PER_TABLE * sizeof(ULONGLONG))

static VOID SmmuLog(PA690_SMMU_CONTEXT Smmu, const char *Tag, ULONG_PTR V1,
                    ULONG_PTR V2)
{
    if (Smmu != NULL && Smmu->Log != NULL) {
        Smmu->Log(Tag, V1, V2);
    }
}

static ULONG SmmuRead(PA690_SMMU_CONTEXT Smmu, ULONG Reg)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Smmu->Mmio + Reg));
}

static VOID SmmuWrite(PA690_SMMU_CONTEXT Smmu, ULONG Reg, ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Smmu->Mmio + Reg), Value);
}

// Context banks start after the global register pages; sIDR1 encodes how many.
static ULONG SmmuContextBankBase(PA690_SMMU_CONTEXT Smmu)
{
    ULONG Idr1 = SmmuRead(Smmu, SMMU_SIDR1);

    return (1u << (((Idr1 >> 28) & 7u) + 1u)) * PAGE_SIZE;
}

static ULONG SmmuCbReg(PA690_SMMU_CONTEXT Smmu, ULONG Reg)
{
    return SmmuContextBankBase(Smmu) + Smmu->ContextBank * PAGE_SIZE + Reg;
}

// Hand out one zeroed 4 KB table from the contiguous block the caller provided.
static ULONGLONG *SmmuTakeTable(PA690_SMMU_CONTEXT Smmu,
                                PHYSICAL_ADDRESS *Physical)
{
    ULONGLONG *Table;

    if (Smmu->TableUsed + TABLE_BYTES > Smmu->TableSize) {
        return NULL;
    }
    Table = (ULONGLONG *)((UCHAR *)Smmu->TableVirtual + Smmu->TableUsed);
    Physical->QuadPart = Smmu->TablePhysical.QuadPart + Smmu->TableUsed;
    RtlZeroMemory(Table, TABLE_BYTES);
    Smmu->TableUsed += (ULONG)TABLE_BYTES;
    return Table;
}

// Walk down from the level 1 table, creating tables as needed, and write one
// level 3 page entry.
static BOOLEAN SmmuMapPage(PA690_SMMU_CONTEXT Smmu, ULONGLONG *Level1,
                           ULONG Address, ULONGLONG Physical)
{
    ULONGLONG *Table = Level1;
    ULONG Level;

    for (Level = 1; Level < 3; Level++) {
        ULONG Shift = 39u - Level * LEVEL_BITS;
        ULONG Index = (Address >> Shift) & (ENTRIES_PER_TABLE - 1u);
        ULONGLONG Entry = Table[Index];

        if ((Entry & PTE_VALID) == 0) {
            PHYSICAL_ADDRESS Next;
            ULONGLONG *Created = SmmuTakeTable(Smmu, &Next);
            ULONGLONG NextPhysical;

            if (Created == NULL) {
                return FALSE;
            }
            NextPhysical = (ULONGLONG)Next.QuadPart;
            if (NextPhysical >= 0x100000000ULL) {
                SmmuLog(Smmu, "smmu table pa above 4g", (ULONG_PTR)NextPhysical, 0);
                return FALSE;
            }
            Table[Index] = (NextPhysical & PTE_ADDR_MASK) | PTE_TABLE;
            Table = Created;
        } else {
            ULONGLONG NextPhysical = Entry & PTE_ADDR_MASK;
            ULONGLONG Base = (ULONGLONG)Smmu->TablePhysical.QuadPart;

            if (NextPhysical < Base ||
                NextPhysical - Base + TABLE_BYTES > Smmu->TableSize) {
                SmmuLog(Smmu, "smmu bad next table", (ULONG_PTR)NextPhysical, 0);
                return FALSE;
            }
            Table = (ULONGLONG *)((UCHAR *)Smmu->TableVirtual +
                                  (ULONG)(NextPhysical - Base));
        }
    }

    // Privileged read/write, normal non-cacheable attribute 0, access flag set.
    Table[(Address >> 12) & (ENTRIES_PER_TABLE - 1u)] =
        (Physical & PTE_ADDR_MASK) | PTE_PAGE | PTE_ATTRINDX(0) |
        PTE_AP_RW | PTE_SH_NONE | PTE_AF;
    return TRUE;
}

static ULONGLONG *SmmuLevel1(PA690_SMMU_CONTEXT Smmu,
                             PHYSICAL_ADDRESS *Physical)
{
    Physical->QuadPart = Smmu->TablePhysical.QuadPart;
    return (ULONGLONG *)Smmu->TableVirtual;
}

BOOLEAN A690SmmuInit(PA690_SMMU_CONTEXT Smmu, A690_LOG_FN Log)
{
    PHYSICAL_ADDRESS Low, High, Boundary, Pa;
    ULONG Idr0, Idr1, Idr2, Scr0;

    if (Smmu == NULL) {
        return FALSE;
    }
    RtlZeroMemory(Smmu, sizeof(*Smmu));
    Smmu->Log = Log;

    Pa.QuadPart = (LONGLONG)A690_SMMU_BASE;
    Smmu->Mmio = (volatile UCHAR *)MmMapIoSpaceEx(
        Pa, A690_SMMU_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (Smmu->Mmio == NULL) {
        SmmuLog(Smmu, "smmu map failed", 0, 0);
        return FALSE;
    }

    Idr0 = SmmuRead(Smmu, SMMU_SIDR0);
    Idr1 = SmmuRead(Smmu, SMMU_SIDR1);
    Idr2 = SmmuRead(Smmu, SMMU_SIDR2);
    Scr0 = SmmuRead(Smmu, SMMU_SCR0);
    SmmuLog(Smmu, "smmu idr0 (smrs)", Idr0, Idr1);
    SmmuLog(Smmu, "smmu idr2", Idr2, Scr0);
    SmmuLog(Smmu, "smmu ctx bank base", SmmuContextBankBase(Smmu), 0);

    Smmu->ContextBank = 0;
    if (SmmuContextBankBase(Smmu) + PAGE_SIZE > A690_SMMU_SIZE) {
        SmmuLog(Smmu, "smmu ctx bank out of range", SmmuContextBankBase(Smmu), 0);
        goto fail;
    }

    Low.QuadPart = 0;
    High.QuadPart = 0xFFFFFFFFLL;
    Boundary.QuadPart = 0;
    Smmu->TableVirtual = MmAllocateContiguousMemorySpecifyCache(
        A690_SMMU_TABLE_BYTES, Low, High, Boundary, MmNonCached);
    if (Smmu->TableVirtual == NULL) {
        SmmuLog(Smmu, "smmu table alloc failed", A690_SMMU_TABLE_BYTES, 0);
        goto fail;
    }
    RtlZeroMemory(Smmu->TableVirtual, A690_SMMU_TABLE_BYTES);
    Smmu->TablePhysical = MmGetPhysicalAddress(Smmu->TableVirtual);
    Smmu->TableSize = A690_SMMU_TABLE_BYTES;
    Smmu->TableUsed = 0;
    SmmuLog(Smmu, "smmu tables at", (ULONG_PTR)Smmu->TablePhysical.QuadPart,
            Smmu->TableSize);
    if (Smmu->TablePhysical.QuadPart + Smmu->TableSize > 0x100000000LL) {
        SmmuLog(Smmu, "smmu tables above 4g", 0, 0);
        goto fail;
    }
    return TRUE;

fail:
    A690SmmuFree(Smmu);
    return FALSE;
}

BOOLEAN A690SmmuMap(PA690_SMMU_CONTEXT Smmu, ULONG GmuAddress,
                    PHYSICAL_ADDRESS Physical, ULONG Size)
{
    ULONGLONG *Level1;
    PHYSICAL_ADDRESS Level1Physical;
    ULONG Page;

    if (Smmu == NULL || Smmu->TableVirtual == NULL || Smmu->Mmio == NULL ||
        Size == 0 || (Size & (PAGE_SIZE - 1u)) != 0) {
        return FALSE;
    }
    if ((ULONGLONG)GmuAddress + Size > 0x100000000ULL ||
        Physical.QuadPart < 0 ||
        (ULONGLONG)Physical.QuadPart + Size > 0x100000000ULL) {
        SmmuLog(Smmu, "smmu map out of 32-bit range", GmuAddress,
                (ULONG_PTR)Physical.QuadPart);
        return FALSE;
    }
    Level1 = SmmuLevel1(Smmu, &Level1Physical);
    for (Page = 0; Page < Size; Page += PAGE_SIZE) {
        if (!SmmuMapPage(Smmu, Level1, GmuAddress + Page,
                         (ULONGLONG)Physical.QuadPart + Page)) {
            SmmuLog(Smmu, "smmu out of table memory at", GmuAddress + Page, 0);
            return FALSE;
        }
    }
    return TRUE;
}

static BOOLEAN SmmuPickStream(PA690_SMMU_CONTEXT Smmu, ULONG StreamId,
                              ULONG *Index, BOOLEAN *Reused)
{
    ULONG Count = SmmuRead(Smmu, SMMU_SIDR0) & 0xFFu;
    ULONG i;

    if (Count == 0 || Count > 128u) {
        Count = 128u;
    }
    for (i = 0; i < Count; i++) {
        ULONG Smr = SmmuRead(Smmu, SMMU_SMR(i));

        if ((Smr & SMMU_SMR_VALID) != 0 &&
            (Smr & 0xFFFFu) == (StreamId & 0xFFFFu)) {
            *Index = i;
            *Reused = TRUE;
            return TRUE;
        }
    }
    for (i = 0; i < Count; i++) {
        if ((SmmuRead(Smmu, SMMU_SMR(i)) & SMMU_SMR_VALID) == 0) {
            *Index = i;
            *Reused = FALSE;
            return TRUE;
        }
    }
    return FALSE;
}

BOOLEAN A690SmmuCommit(PA690_SMMU_CONTEXT Smmu, ULONG StreamId, ULONG StreamMask)
{
    PHYSICAL_ADDRESS Level1Physical;
    ULONG i, Value;
    BOOLEAN reused = FALSE;

    if (Smmu == NULL || Smmu->Mmio == NULL || Smmu->TableVirtual == NULL) {
        return FALSE;
    }
    (VOID)SmmuLevel1(Smmu, &Level1Physical);
    KeMemoryBarrier();

    if (!SmmuPickStream(Smmu, StreamId, &Smmu->StreamIndex, &reused)) {
        SmmuLog(Smmu, "smmu no free stream register", 0, 0);
        return FALSE;
    }
    SmmuLog(Smmu, "smmu stream index/reused", Smmu->StreamIndex,
            reused ? 1 : 0);
    SmmuLog(Smmu, "smmu cbar before", SmmuRead(Smmu, SMMU_CBAR(Smmu->ContextBank)),
            SmmuRead(Smmu, SMMU_CBA2R(Smmu->ContextBank)));

    // Context bank: stage 1 with stage 2 bypass, 64-bit descriptors.
    SmmuWrite(Smmu, SMMU_CBAR(Smmu->ContextBank),
              SMMU_CBAR_TYPE_S1_S2_BYPASS | SMMU_CBAR_S1_BPSHCFG_NSH |
              SMMU_CBAR_S1_MEMATTR_WB);
    SmmuWrite(Smmu, SMMU_CBA2R(Smmu->ContextBank), SMMU_CBA2R_VA64);

    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_SCTLR), 0);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_TTBR0_HI),
              (ULONG)((ULONGLONG)Level1Physical.QuadPart >> 32));
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_TTBR0_LO),
              (ULONG)((ULONGLONG)Level1Physical.QuadPart & 0xFFFFFFFFULL));
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_TCR),
              SMMU_TCR_T0SZ_32 | SMMU_TCR_EPD1 | SMMU_TCR_IRGN0_NC |
              SMMU_TCR_ORGN0_NC | SMMU_TCR_SH0_NONE | SMMU_TCR_TG0_4K);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_TCR2), SMMU_TCR2_VALUE);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_MAIR0), SMMU_MAIR0_VALUE);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_MAIR1), 0);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_CONTEXTIDR), 0);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_FSR), 0xFFFFFFFFu);

    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_TLBIALL), 0);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_TLBSYNC), 0);
    for (i = 0; i < 100u; i++) {
        if ((SmmuRead(Smmu, SmmuCbReg(Smmu, SMMU_CB_TLBSTATUS)) & 1u) == 0) {
            break;
        }
        KeStallExecutionProcessor(10);
    }

    // Translation on, walk non-cacheable, access flag enable, record and stall
    // on a context fault instead of returning an abort to the GMU.
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_SCTLR),
              SMMU_CB_SCTLR_M | SMMU_CB_SCTLR_TRE | SMMU_CB_SCTLR_AFE |
              SMMU_CB_SCTLR_CFRE | SMMU_CB_SCTLR_CFCFG);
    Value = SmmuRead(Smmu, SmmuCbReg(Smmu, SMMU_CB_SCTLR));
    SmmuLog(Smmu, "smmu cb sctlr", Value, SmmuRead(Smmu, SmmuCbReg(Smmu, SMMU_CB_TCR)));

    // Route the stream to that bank, then make the match valid: order matters,
    // a valid SMR with an unwritten S2CR would route the stream elsewhere.
    SmmuWrite(Smmu, SMMU_S2CR(Smmu->StreamIndex),
              SMMU_S2CR_TYPE_TRANS | (Smmu->ContextBank & 0xFFu));
    KeMemoryBarrier();
    SmmuWrite(Smmu, SMMU_SMR(Smmu->StreamIndex),
              SMMU_SMR_VALID | ((StreamMask & 0x7FFFu) << SMMU_SMR_MASK_SHIFT) |
              (StreamId & 0xFFFFu));
    SmmuLog(Smmu, "smmu smr", SmmuRead(Smmu, SMMU_SMR(Smmu->StreamIndex)),
            SmmuRead(Smmu, SMMU_S2CR(Smmu->StreamIndex)));

    // Enable the client port if firmware left it disabled, preserving the rest
    // of the global configuration.
    Value = SmmuRead(Smmu, SMMU_SCR0);
    SmmuLog(Smmu, "smmu scr0 before", Value, 0);
    SmmuWrite(Smmu, SMMU_SCR0, Value & ~SMMU_SCR0_CLIENTPD);
    SmmuLog(Smmu, "smmu scr0 after", SmmuRead(Smmu, SMMU_SCR0),
            SmmuRead(Smmu, SMMU_SGFSR));
    Smmu->Committed = TRUE;
    return TRUE;
}

VOID A690SmmuEnableFaultStall(PA690_SMMU_CONTEXT Smmu)
{
    if (Smmu == NULL || Smmu->Mmio == NULL) {
        return;
    }
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_SCTLR),
              SMMU_CB_SCTLR_M | SMMU_CB_SCTLR_TRE | SMMU_CB_SCTLR_AFE |
              SMMU_CB_SCTLR_CFRE | SMMU_CB_SCTLR_CFCFG);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_FSR), 0xFFFFFFFFu);
    SmmuLog(Smmu, "smmu stall sctlr",
            SmmuRead(Smmu, SmmuCbReg(Smmu, SMMU_CB_SCTLR)),
            SmmuRead(Smmu, SmmuCbReg(Smmu, SMMU_CB_FSR)));
}

VOID A690SmmuReportFaults(PA690_SMMU_CONTEXT Smmu)
{
    if (Smmu == NULL || Smmu->Mmio == NULL) {
        return;
    }
    SmmuLog(Smmu, "smmu cb fsr", SmmuRead(Smmu, SmmuCbReg(Smmu, SMMU_CB_FSR)),
            SmmuRead(Smmu, SmmuCbReg(Smmu, SMMU_CB_FSYNR0)));
    SmmuLog(Smmu, "smmu cb far lo", SmmuRead(Smmu, SmmuCbReg(Smmu, SMMU_CB_FAR_LO)),
            SmmuRead(Smmu, SmmuCbReg(Smmu, SMMU_CB_FAR_HI)));
    SmmuLog(Smmu, "smmu sgfsr", SmmuRead(Smmu, SMMU_SGFSR),
            SmmuRead(Smmu, SMMU_SGFSYNR0));
    SmmuLog(Smmu, "smmu gfsynr1", SmmuRead(Smmu, SMMU_SGFSYNR1), 0);
}

ULONGLONG A690SmmuTranslate(PA690_SMMU_CONTEXT Smmu, ULONG Va)
{
    ULONG i, Base;

    if (Smmu == NULL || Smmu->Mmio == NULL) {
        return 0xFFFFFFFFFFFFFFFFULL;
    }
    Base = SmmuContextBankBase(Smmu) + Smmu->ContextBank * PAGE_SIZE;
    WRITE_REGISTER_ULONG64(
        (volatile ULONG64 *)(Smmu->Mmio + Base + SMMU_CB_ATS1PR),
        (ULONG64)(Va & ~0xFFFu));
    for (i = 0; i < 1000u; i++) {
        if ((SmmuRead(Smmu, Base + SMMU_CB_ATSR) & 1u) == 0) {
            break;
        }
        KeStallExecutionProcessor(10);
    }
    if (i == 1000u) {
        return 0xFFFFFFFFFFFFFFFFULL;
    }
    return READ_REGISTER_ULONG64(
        (volatile ULONG64 *)(Smmu->Mmio + Base + SMMU_CB_PAR));
}

VOID A690SmmuTeardown(PA690_SMMU_CONTEXT Smmu)
{
    if (Smmu == NULL || Smmu->Mmio == NULL) {
        return;
    }
    SmmuWrite(Smmu, SMMU_SMR(Smmu->StreamIndex), 0);
    SmmuWrite(Smmu, SMMU_S2CR(Smmu->StreamIndex), 0);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_SCTLR), 0);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_TLBIALL), 0);
    SmmuWrite(Smmu, SmmuCbReg(Smmu, SMMU_CB_TLBSYNC), 0);
    Smmu->Committed = FALSE;
}

VOID A690SmmuFree(PA690_SMMU_CONTEXT Smmu)
{
    if (Smmu == NULL) {
        return;
    }
    if (Smmu->Mmio != NULL) {
        if (Smmu->Committed) {
            A690SmmuTeardown(Smmu);
        }
        MmUnmapIoSpace((PVOID)Smmu->Mmio, A690_SMMU_SIZE);
        Smmu->Mmio = NULL;
    }
    if (Smmu->TableVirtual != NULL) {
        MmFreeContiguousMemory(Smmu->TableVirtual);
        Smmu->TableVirtual = NULL;
    }
    Smmu->TableSize = 0;
    Smmu->TableUsed = 0;
}
