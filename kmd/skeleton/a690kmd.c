// A690 WDDM KMD - Phase 0 skeleton (minimal WDM, hardware-free).
//
// This proves the ARM64 WDK NuGet + MSVC cross-build + test-signing + load/unload
// pipeline. It binds to a root-enumerated test device (ROOT\A690KMD), does NOT
// register with Dxgkrnl and does NOT touch the real GPU/ACPI device.

#include <ntddk.h>

#define A690KMD_TAG 'D69A'

DRIVER_INITIALIZE DriverEntry;
DRIVER_ADD_DEVICE A690KmdAddDevice;

typedef struct _A690KMD_DEVICE_EXTENSION {
    PDEVICE_OBJECT LowerDevice;
} A690KMD_DEVICE_EXTENSION, *PA690KMD_DEVICE_EXTENSION;

static NTSTATUS
A690KmdUnsupported(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS
A690KmdCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS
A690KmdPnP(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PA690KMD_DEVICE_EXTENSION ext =
        (PA690KMD_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);

    switch (stack->MinorFunction) {
    case IRP_MN_START_DEVICE:
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(ext->LowerDevice, Irp);

    case IRP_MN_REMOVE_DEVICE:
        IoSkipCurrentIrpStackLocation(Irp);
        {
            NTSTATUS status = IoCallDriver(ext->LowerDevice, Irp);
            IoDetachDevice(ext->LowerDevice);
            IoDeleteDevice(DeviceObject);
            return status;
        }

    default:
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
}

static VOID
A690KmdUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    DbgPrint("A690KMD: unloaded\n");
}

NTSTATUS
A690KmdAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject
)
{
    PDEVICE_OBJECT fdo = NULL;
    PA690KMD_DEVICE_EXTENSION ext;
    NTSTATUS status;

    status = IoCreateDevice(DriverObject,
                            sizeof(A690KMD_DEVICE_EXTENSION),
                            NULL,
                            FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &fdo);
    if (!NT_SUCCESS(status)) {
        DbgPrint("A690KMD: IoCreateDevice failed: 0x%08X\n", (unsigned int)status);
        return status;
    }

    ext = (PA690KMD_DEVICE_EXTENSION)fdo->DeviceExtension;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(fdo, PhysicalDeviceObject);
    if (!ext->LowerDevice) {
        IoDeleteDevice(fdo);
        return STATUS_NO_SUCH_DEVICE;
    }

    fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    DbgPrint("A690KMD: Phase 0 WDM skeleton attached\n");
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
)
{
    ULONG i;

    UNREFERENCED_PARAMETER(RegistryPath);

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
        DriverObject->MajorFunction[i] = A690KmdUnsupported;

    DriverObject->MajorFunction[IRP_MJ_PNP] = A690KmdPnP;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = A690KmdCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = A690KmdCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = A690KmdCreateClose;
    DriverObject->DriverExtension->AddDevice = A690KmdAddDevice;
    DriverObject->DriverUnload = A690KmdUnload;

    DbgPrint("A690KMD: Phase 0 WDM skeleton loaded (no hardware access)\n");
    return STATUS_SUCCESS;
}
