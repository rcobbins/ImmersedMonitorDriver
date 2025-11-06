/*++

Module Name:
    DriverEntry.c

Abstract:
    Main driver entry point for ImmersedMonitorDriver.
    Implements KMDF filter driver for real-time monitor control.

Environment:
    Kernel mode

--*/

#include <ntddk.h>
#include <wdf.h>
#include <ntstrsafe.h>
#include "Common.h"
#include "ProcessMonitor.h"
#include "DeviceControl.h"
#include "Trace.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text (INIT, DriverEntry)
#pragma alloc_text (PAGE, ImmersedEvtDeviceAdd)
#pragma alloc_text (PAGE, ImmersedEvtDriverUnload)
#endif

//
// Global driver context
//
DRIVER_GLOBALS g_DriverGlobals = {0};

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT  DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
/*++

Routine Description:
    DriverEntry initializes the driver and is the first routine called by the
    system after the driver is loaded.

Arguments:
    DriverObject - represents the instance of the function driver that is loaded
        into memory.

    RegistryPath - represents the driver specific path in the Registry.

Return Value:
    NTSTATUS - STATUS_SUCCESS if successful, error code otherwise.

--*/
{
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;
    WDF_OBJECT_ATTRIBUTES attributes;

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
               "ImmersedMonitorDriver: DriverEntry\n"));

    //
    // Initialize driver configuration to specify EvtDeviceAdd callback
    //
    WDF_DRIVER_CONFIG_INIT(&config, ImmersedEvtDeviceAdd);
    config.EvtDriverUnload = ImmersedEvtDriverUnload;

    //
    // Initialize driver attributes
    //
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.EvtCleanupCallback = ImmersedEvtDriverCleanup;

    //
    // Create the driver object
    //
    status = WdfDriverCreate(DriverObject,
                            RegistryPath,
                            &attributes,
                            &config,
                            WDF_NO_HANDLE);

    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                  "WdfDriverCreate failed: 0x%X\n", status));
        return status;
    }

    //
    // Initialize spinlock for global state
    //
    KeInitializeSpinLock(&g_DriverGlobals.StateLock);
    g_DriverGlobals.ImmersedProcessRunning = FALSE;
    InitializeListHead(&g_DriverGlobals.DeviceListHead);

    //
    // Register process creation callback for Immersed.exe monitoring
    //
    status = PsSetCreateProcessNotifyRoutineEx(ProcessCreateCallback, FALSE);

    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                  "PsSetCreateProcessNotifyRoutineEx failed: 0x%X\n", status));
        return status;
    }

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "ImmersedMonitorDriver: DriverEntry completed successfully\n"));

    return STATUS_SUCCESS;
}

NTSTATUS
ImmersedEvtDeviceAdd(
    _In_    WDFDRIVER       Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
/*++

Routine Description:
    EvtDeviceAdd is called by the framework when a device is being added to the system.
    As a filter driver, we attach to display adapter devices.

Arguments:
    Driver - Handle to a framework driver object created in DriverEntry

    DeviceInit - Pointer to a framework-allocated WDFDEVICE_INIT structure.

Return Value:
    NTSTATUS - STATUS_SUCCESS if successful, error code otherwise.

--*/
{
    NTSTATUS status;
    WDFDEVICE device;
    WDF_OBJECT_ATTRIBUTES deviceAttributes;
    WDF_PNPPOWER_EVENT_CALLBACKS pnpPowerCallbacks;
    PDEVICE_CONTEXT deviceContext;
    WDF_IO_QUEUE_CONFIG queueConfig;
    WDFQUEUE queue;

    UNREFERENCED_PARAMETER(Driver);

    PAGED_CODE();

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "ImmersedEvtDeviceAdd\n"));

    //
    // Configure this as a filter driver
    //
    WdfFdoInitSetFilter(DeviceInit);

    //
    // Set up PnP and Power callbacks
    //
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpPowerCallbacks);
    pnpPowerCallbacks.EvtDevicePrepareHardware = ImmersedEvtDevicePrepareHardware;
    pnpPowerCallbacks.EvtDeviceReleaseHardware = ImmersedEvtDeviceReleaseHardware;
    pnpPowerCallbacks.EvtDeviceD0Entry = ImmersedEvtDeviceD0Entry;
    pnpPowerCallbacks.EvtDeviceD0Exit = ImmersedEvtDeviceD0Exit;

    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnpPowerCallbacks);

    //
    // Register for IRP preprocessing to intercept PnP IRPs
    //
    status = WdfDeviceInitAssignWdmIrpPreprocessCallback(
                DeviceInit,
                ImmersedPreprocessPnp,
                IRP_MJ_PNP,
                NULL,  // All minor functions
                0);    // All minor functions

    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                  "WdfDeviceInitAssignWdmIrpPreprocessCallback failed: 0x%X\n", status));
        return status;
    }

    //
    // Set up device attributes with our context structure
    //
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&deviceAttributes, DEVICE_CONTEXT);

    //
    // Create the device object - NOTE: DeviceInit is freed automatically after this call
    // whether it succeeds or fails!
    //
    status = WdfDeviceCreate(&DeviceInit, &deviceAttributes, &device);

    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                  "WdfDeviceCreate failed: 0x%X\n", status));
        // DO NOT call WdfDeviceInitFree here - it's already freed!
        return status;
    }

    //
    // Get the device context and initialize it
    //
    deviceContext = GetDeviceContext(device);
    RtlZeroMemory(deviceContext, sizeof(DEVICE_CONTEXT));

    deviceContext->WdfDevice = device;
    deviceContext->IsSecondaryMonitor = FALSE;  // Will be determined later
    deviceContext->DisabledByUs = FALSE;

    //
    // Create a default I/O queue for forwarding requests
    //
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchParallel);

    queueConfig.EvtIoDeviceControl = ImmersedEvtIoDeviceControl;

    status = WdfIoQueueCreate(device,
                             &queueConfig,
                             WDF_NO_OBJECT_ATTRIBUTES,
                             &queue);

    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                  "WdfIoQueueCreate failed: 0x%X\n", status));
        return status;
    }

    //
    // Add this device to our global list for tracking
    //
    AddDeviceToGlobalList(deviceContext);

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "ImmersedEvtDeviceAdd completed successfully\n"));

    return STATUS_SUCCESS;
}

VOID
ImmersedEvtDriverUnload(
    _In_ WDFDRIVER Driver
    )
/*++

Routine Description:
    Called when the driver is being unloaded.

Arguments:
    Driver - Handle to a framework driver object

Return Value:
    None

--*/
{
    UNREFERENCED_PARAMETER(Driver);

    PAGED_CODE();

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "ImmersedEvtDriverUnload\n"));

    //
    // Unregister process creation callback
    //
    PsSetCreateProcessNotifyRoutineEx(ProcessCreateCallback, TRUE);

    //
    // Re-enable all monitors we may have disabled
    //
    ReenableAllMonitors();

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "ImmersedEvtDriverUnload completed\n"));
}

VOID
ImmersedEvtDriverCleanup(
    _In_ WDFOBJECT Driver
    )
/*++

Routine Description:
    Called when the driver object is being cleaned up.

Arguments:
    Driver - Handle to a framework driver object

Return Value:
    None

--*/
{
    UNREFERENCED_PARAMETER(Driver);

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "ImmersedEvtDriverCleanup\n"));
}

VOID
ImmersedEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode
    )
/*++

Routine Description:
    Handles device control requests.

Arguments:
    Queue - Handle to the framework queue object
    Request - Handle to a framework request object
    OutputBufferLength - Output buffer length
    InputBufferLength - Input buffer length
    IoControlCode - I/O control code

Return Value:
    None

--*/
{
    UNREFERENCED_PARAMETER(Queue);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);
    UNREFERENCED_PARAMETER(IoControlCode);

    //
    // For now, complete all IOCTLs as unsupported
    // Can add manual control IOCTLs later if needed
    //
    WdfRequestComplete(Request, STATUS_NOT_SUPPORTED);
}
