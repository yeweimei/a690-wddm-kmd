// A690 WDDM KMD - Phase 0 skeleton.
//
// This is intentionally a hardware-free, minimal KMDF driver.  It proves the
// ARM64 WDK NuGet + MSVC cross-build + KMDF link pipeline and can be installed
// on a root-enumerated test device (ROOT\A690KMD) for load/unload checks.
//
// It does NOT register with Dxgkrnl, does NOT bind to the ACPI GPU device and
// does NOT touch any GPU register/firmware.  Real WDDM/GPU work starts in
// Phase 1/2 in separate modules.

#include <ntddk.h>
#include <wdf.h>

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD A690KmdEvtDeviceAdd;

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
)
{
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;

    WDF_DRIVER_CONFIG_INIT(&config, A690KmdEvtDeviceAdd);

    status = WdfDriverCreate(DriverObject,
                             RegistryPath,
                             WDF_NO_OBJECT_ATTRIBUTES,
                             &config,
                             WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        DbgPrint("A690KMD: WdfDriverCreate failed: 0x%08X\n", (unsigned int)status);
        return status;
    }

    DbgPrint("A690KMD: Phase 0 skeleton loaded (no hardware access)\n");
    return STATUS_SUCCESS;
}

NTSTATUS
A690KmdEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
)
{
    WDFDEVICE device;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);

    status = WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &device);
    if (!NT_SUCCESS(status)) {
        DbgPrint("A690KMD: WdfDeviceCreate failed: 0x%08X\n", (unsigned int)status);
        return status;
    }

    return STATUS_SUCCESS;
}
