// A690 GMU bring-up for SC8280XP (Adreno 690 / a660 GMU firmware).
//
// Reads a660_gmu.bin, builds the GMU SMMU mappings, boots the CM3 firmware
// through FW_INIT_RESULT and runs the non-legacy IHF/HFI start sequence.
#pragma once

#include <ntddk.h>

#include "a690_smmu.h"

#define A690_GMU_BASE          0x03D6A000ULL
#define A690_GMU_SIZE          0x34000u
#define A690_GMU_RSCC_BASE     0x03DE0000ULL
#define A690_GMU_RSCC_SIZE     0x10000u
#define A690_GMU_PDC_BASE      0x0B290000ULL
#define A690_GMU_PDC_SIZE      0x10000u

#define A690_GMU_CHIP_ID       0x06090000u   /* a690: core 6, major 9, minor 0 */
#define A690_GMU_FW_PATH       L"\\SystemRoot\\System32\\drivers\\a690-gpu\\a660_gmu.bin"

BOOLEAN A690GmuStart(A690_LOG_FN Log, ULONG Phase);
