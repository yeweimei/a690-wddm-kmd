// A690 GPU SMMU-500 setup (SC8280XP, GPU SMMU at 0x03DA0000).
//
// Builds a 3-level stage-1 page table for the GMU stream (SID 5, mask 0xC00)
// and programs one context bank.  All tables and data buffers stay below 4 GB
// because the GMU uses 32-bit addresses.
#pragma once

#include <ntddk.h>

typedef VOID (*A690_LOG_FN)(const char *Tag, ULONG_PTR V1, ULONG_PTR V2);

#define A690_SMMU_BASE        0x03DA0000ULL
#define A690_SMMU_SIZE        0x20000u
#define A690_SMMU_SID_GMU     5u
#define A690_SMMU_SID_MASK    0xC00u
#define A690_SMMU_TABLE_BYTES 0x20000u

typedef struct _A690_SMMU_CONTEXT {
    volatile UCHAR *Mmio;
    ULONG ContextBank;
    ULONG StreamIndex;
    PVOID TableVirtual;
    PHYSICAL_ADDRESS TablePhysical;
    ULONG TableSize;
    ULONG TableUsed;
    BOOLEAN Committed;
    A690_LOG_FN Log;
} A690_SMMU_CONTEXT, *PA690_SMMU_CONTEXT;

BOOLEAN A690SmmuInit(PA690_SMMU_CONTEXT Smmu, A690_LOG_FN Log);
BOOLEAN A690SmmuMap(PA690_SMMU_CONTEXT Smmu, ULONG GmuAddress,
                    PHYSICAL_ADDRESS Physical, ULONG Size);
BOOLEAN A690SmmuCommit(PA690_SMMU_CONTEXT Smmu, ULONG StreamId, ULONG StreamMask);
VOID A690SmmuEnableFaultStall(PA690_SMMU_CONTEXT Smmu);
VOID A690SmmuReportFaults(PA690_SMMU_CONTEXT Smmu);
ULONGLONG A690SmmuTranslate(PA690_SMMU_CONTEXT Smmu, ULONG Va);
VOID A690SmmuTeardown(PA690_SMMU_CONTEXT Smmu);
VOID A690SmmuFree(PA690_SMMU_CONTEXT Smmu);
