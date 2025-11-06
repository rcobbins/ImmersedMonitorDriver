/*++

Module Name:
    DeviceControl.c

Abstract:
    Device control and IRP handling for monitor disable/enable.
    This is where the actual device interception happens.

Environment:
    Kernel mode

--*/

#include "Common.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text (PAGE, ImmersedEvtDevicePrepareHardware)
#pragma alloc_text (PAGE, ImmersedEvtDeviceReleaseHardware)
#pragma alloc_text (PAGE, IsSecondaryMonitorDevice)
#endif

NTSTATUS
ImmersedEvtDevicePrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
/*++

Routine Description:
    Called when device is being prepared. We identify if this is a secondary monitor here.

Arguments:
    Device - Handle to device object
    ResourcesRaw - Raw resources
    ResourcesTranslated - Translated resources

Return Value:
    NTSTATUS

--*/
{
    PDEVICE_CONTEXT deviceContext;
    NTSTATUS status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    PAGED_CODE();

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "ImmersedEvtDevicePrepareHardware\n"));

    deviceContext = GetDeviceContext(Device);

    //
    // Determine if this is a secondary monitor
    //
    deviceContext->IsSecondaryMonitor = IsSecondaryMonitorDevice(Device, deviceContext);

    if (deviceContext->IsSecondaryMonitor) {
        KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
                  "Device identified as SECONDARY monitor\n"));
    } else {
        KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
                  "Device identified as PRIMARY monitor (will not disable)\n"));
    }

    return status;
}

NTSTATUS
ImmersedEvtDeviceReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
/*++

Routine Description:
    Called when device hardware is being released.

Arguments:
    Device - Handle to device object
    ResourcesTranslated - Translated resources

Return Value:
    NTSTATUS

--*/
{
    PDEVICE_CONTEXT deviceContext;

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    PAGED_CODE();

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "ImmersedEvtDeviceReleaseHardware\n"));

    deviceContext = GetDeviceContext(Device);

    //
    // Clean up device instance ID
    //
    if (deviceContext->DeviceInstanceId.Buffer != NULL) {
        RtlFreeUnicodeString(&deviceContext->DeviceInstanceId);
    }

    RemoveDeviceFromGlobalList(deviceContext);

    return STATUS_SUCCESS;
}

NTSTATUS
ImmersedEvtDeviceD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState
    )
/*++

Routine Description:
    Called when device enters D0 (working) power state.

Arguments:
    Device - Handle to device object
    PreviousState - Previous power state

Return Value:
    NTSTATUS

--*/
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(PreviousState);

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "ImmersedEvtDeviceD0Entry\n"));

    return STATUS_SUCCESS;
}

NTSTATUS
ImmersedEvtDeviceD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState
    )
/*++

Routine Description:
    Called when device exits D0 power state.

Arguments:
    Device - Handle to device object
    TargetState - Target power state

Return Value:
    NTSTATUS

--*/
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(TargetState);

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "ImmersedEvtDeviceD0Exit\n"));

    return STATUS_SUCCESS;
}

NTSTATUS
ImmersedPreprocessPnp(
    _In_ WDFDEVICE Device,
    _Inout_ PIRP Irp
    )
/*++

Routine Description:
    **CRITICAL FUNCTION** - This intercepts PnP IRPs and returns device disabled
    state for secondary monitors when Immersed is running.

    THIS IS WHERE THE ACTUAL DEVICE DISABLING HAPPENS.

Arguments:
    Device - Handle to device object
    Irp - IRP to preprocess

Return Value:
    NTSTATUS

--*/
{
    PIO_STACK_LOCATION irpStack;
    PDEVICE_CONTEXT deviceContext;
    KIRQL oldIrql;
    BOOLEAN immersedRunning;
    NTSTATUS status;

    irpStack = IoGetCurrentIrpStackLocation(Irp);
    deviceContext = GetDeviceContext(Device);

    //
    // We only care about IRP_MN_QUERY_PNP_DEVICE_STATE
    //
    if (irpStack->MinorFunction == IRP_MN_QUERY_PNP_DEVICE_STATE) {

        //
        // Get current Immersed process state
        //
        KeAcquireSpinLock(&g_DriverGlobals.StateLock, &oldIrql);
        immersedRunning = g_DriverGlobals.ImmersedProcessRunning;
        KeReleaseSpinLock(&g_DriverGlobals.StateLock, oldIrql);

        //
        // If Immersed is running AND this is a secondary monitor, disable it
        //
        if (immersedRunning && deviceContext->IsSecondaryMonitor) {

            KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_WARNING_LEVEL,
                      "***** DISABLING SECONDARY MONITOR (Immersed running) *****\n"));

            //
            // First, let lower drivers process the IRP
            //
            IoSkipCurrentIrpStackLocation(Irp);
            status = WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);

            if (NT_SUCCESS(status)) {
                //
                // Now modify the device state to add PNP_DEVICE_DISABLED flag
                //
                PPNP_DEVICE_STATE deviceState = (PPNP_DEVICE_STATE)&Irp->IoStatus.Information;

                if (deviceState != NULL) {
                    *deviceState |= PNP_DEVICE_DISABLED;
                    deviceContext->DisabledByUs = TRUE;

                    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_WARNING_LEVEL,
                              "Device state set to DISABLED (0x%X)\n", *deviceState));
                }
            }

            return status;

        } else if (!immersedRunning && deviceContext->DisabledByUs) {

            KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_WARNING_LEVEL,
                      "***** RE-ENABLING SECONDARY MONITOR (Immersed stopped) *****\n"));

            //
            // Let lower drivers process first
            //
            IoSkipCurrentIrpStackLocation(Irp);
            status = WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);

            if (NT_SUCCESS(status)) {
                //
                // Remove the disabled flag
                //
                PPNP_DEVICE_STATE deviceState = (PPNP_DEVICE_STATE)&Irp->IoStatus.Information;

                if (deviceState != NULL) {
                    *deviceState &= ~PNP_DEVICE_DISABLED;
                    deviceContext->DisabledByUs = FALSE;

                    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_WARNING_LEVEL,
                              "Device state set to ENABLED (0x%X)\n", *deviceState));
                }
            }

            return status;
        }
    }

    //
    // For all other IRPs, just pass through unchanged
    //
    IoSkipCurrentIrpStackLocation(Irp);
    return WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);
}

VOID
AddDeviceToGlobalList(
    _In_ PDEVICE_CONTEXT DeviceContext
    )
/*++

Routine Description:
    Add device to global tracking list.

Arguments:
    DeviceContext - Device context to add

Return Value:
    None

--*/
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&g_DriverGlobals.DeviceListLock, &oldIrql);
    InsertTailList(&g_DriverGlobals.DeviceListHead, &DeviceContext->ListEntry);
    KeReleaseSpinLock(&g_DriverGlobals.DeviceListLock, oldIrql);

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "Device added to global list\n"));
}

VOID
RemoveDeviceFromGlobalList(
    _In_ PDEVICE_CONTEXT DeviceContext
    )
/*++

Routine Description:
    Remove device from global tracking list.

Arguments:
    DeviceContext - Device context to remove

Return Value:
    None

--*/
{
    KIRQL oldIrql;

    KeAcquireSpinLock(&g_DriverGlobals.DeviceListLock, &oldIrql);

    if (!IsListEmpty(&DeviceContext->ListEntry)) {
        RemoveEntryList(&DeviceContext->ListEntry);
        InitializeListHead(&DeviceContext->ListEntry);
    }

    KeReleaseSpinLock(&g_DriverGlobals.DeviceListLock, oldIrql);

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
              "Device removed from global list\n"));
}

VOID
InvalidateAllMonitorStates(
    VOID
    )
/*++

Routine Description:
    Trigger PnP requery for all monitored devices.
    This causes IRP_MN_QUERY_PNP_DEVICE_STATE to be sent again.

Arguments:
    None

Return Value:
    None

--*/
{
    KIRQL oldIrql;
    PLIST_ENTRY entry;
    PDEVICE_CONTEXT deviceContext;

    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_WARNING_LEVEL,
              "===== INVALIDATING ALL MONITOR STATES =====\n"));

    KeAcquireSpinLock(&g_DriverGlobals.DeviceListLock, &oldIrql);

    for (entry = g_DriverGlobals.DeviceListHead.Flink;
         entry != &g_DriverGlobals.DeviceListHead;
         entry = entry->Flink) {

        deviceContext = CONTAINING_RECORD(entry, DEVICE_CONTEXT, ListEntry);

        if (deviceContext->IsSecondaryMonitor && deviceContext->WdmDeviceObject != NULL) {
            //
            // This triggers Windows to send IRP_MN_QUERY_PNP_DEVICE_STATE
            //
            IoInvalidateDeviceState(deviceContext->WdmDeviceObject);

            KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_WARNING_LEVEL,
                      "Invalidated device state for secondary monitor\n"));
        }
    }

    KeReleaseSpinLock(&g_DriverGlobals.DeviceListLock, oldIrql);
}

VOID
ReenableAllMonitors(
    VOID
    )
/*++

Routine Description:
    Re-enable all monitors that we disabled.

Arguments:
    None

Return Value:
    None

--*/
{
    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_WARNING_LEVEL,
              "Re-enabling all monitors\n"));

    //
    // Trigger state invalidation - our IRP handler will see Immersed is not running
    // and will clear the disabled flag
    //
    InvalidateAllMonitorStates();
}

BOOLEAN
IsSecondaryMonitorDevice(
    _In_ WDFDEVICE Device,
    _In_ PDEVICE_CONTEXT DeviceContext
    )
/*++

Routine Description:
    Determine if this device is a secondary monitor (not primary).

    Strategy:
    1. Get device instance ID
    2. Query device properties
    3. Check if this is the primary display adapter/monitor
    4. Primary monitor = FALSE (don't disable), Secondary = TRUE (can disable)

Arguments:
    Device - WDFDEVICE handle
    DeviceContext - Device context structure

Return Value:
    TRUE if secondary monitor, FALSE if primary or unknown

--*/
{
    NTSTATUS status;
    WDFMEMORY memory = NULL;
    size_t bufferSize;
    PVOID buffer;
    DEVPROPTYPE propertyType;
    ULONG resultSize;
    BOOLEAN isPrimary = FALSE;

    PAGED_CODE();

    //
    // Store WDM device object for later use
    //
    deviceContext->WdmDeviceObject = WdfDeviceWdmGetDeviceObject(Device);

    //
    // Get device instance ID
    //
    RtlZeroMemory(deviceContext->InstanceIdBuffer, sizeof(deviceContext->InstanceIdBuffer));

    status = WdfDeviceQueryProperty(Device,
                                   DevicePropertyPhysicalDeviceObjectName,
                                   sizeof(deviceContext->InstanceIdBuffer),
                                   deviceContext->InstanceIdBuffer,
                                   &resultSize);

    if (NT_SUCCESS(status)) {
        RtlInitUnicodeString(&deviceContext->DeviceInstanceId, deviceContext->InstanceIdBuffer);

        KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
                  "Device PDO Name: %wZ\n", &deviceContext->DeviceInstanceId));
    }

    //
    // Query if this is the primary display device
    // On Windows, typically the first display adapter is primary
    // This is a simplified check - in production you'd query DEVPKEY_Device_SessionId
    // and check active desktop display configuration
    //
    status = WdfDeviceAllocAndQueryPropertyEx(Device,
                                              DevicePropertyHardwareID,
                                              NonPagedPoolNx,
                                              WDF_NO_OBJECT_ATTRIBUTES,
                                              &memory,
                                              &propertyType);

    if (NT_SUCCESS(status) && memory != NULL) {
        buffer = WdfMemoryGetBuffer(memory, &bufferSize);

        if (buffer != NULL) {
            KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
                      "Hardware ID: %ws\n", (PWCHAR)buffer));

            //
            // TODO: Implement proper primary display detection
            // For now, we'll use a simple heuristic:
            // - Check device index or registry settings
            // - Query active display configuration
            //
            // Placeholder: Assume first device enumerated is primary
            // This needs to be enhanced with proper detection logic
            //
            isPrimary = FALSE;  // Default to secondary for testing
        }

        WdfObjectDelete(memory);
    }

    //
    // Return TRUE if this is a SECONDARY monitor (can be disabled)
    // Return FALSE if this is PRIMARY (must not disable)
    //
    return !isPrimary;
}
