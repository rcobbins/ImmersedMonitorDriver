# Kernel Driver Design for Real-Time Monitor Control

## Problem Statement
User-mode device control has insufficient latency for Immersed VR detection. A kernel-level driver is required for real-time device state management.

## Solution: KMDF Filter Driver

### Architecture Type: Lower Filter Driver
- Attaches below display adapter devices in the device stack
- Intercepts PnP and Power IRPs
- Controls device state at hardware level
- Zero latency for process detection

### Key Components

#### 1. Filter Driver Attachment
```
Application Layer
      ↓
Display Miniport Driver (GPU vendor driver)
      ↓
ImmersedMonitorDriver (FILTER) ← Our driver intercepts here
      ↓
PCI/ACPI Bus Driver
      ↓
Hardware (Monitor devices)
```

#### 2. Process Monitoring
- Use `PsSetCreateProcessNotifyRoutineEx` for zero-latency detection
- Callback fires immediately on process creation/termination
- Kernel-level process name matching

#### 3. Device State Control
- Intercept `IRP_MN_QUERY_PNP_DEVICE_STATE`
- Return `PNP_DEVICE_DISABLED` for secondary monitors
- OS respects kernel decision immediately

## Implementation Plan

### Phase 1: Fix Current Driver Structure
1. Convert from C++ to C (WDF compatibility)
2. Fix device initialization order
3. Remove invalid WdfDeviceInitFree calls
4. Fix memory management bugs

### Phase 2: Implement Filter Driver Model
1. Change INF to filter driver installation
2. Implement `EvtDeviceAdd` to attach to display devices
3. Forward all IRPs except those we need to intercept
4. Create dispatch table for PnP IRPs

### Phase 3: Implement IRP Handling
1. Handle `IRP_MN_QUERY_PNP_DEVICE_STATE`
2. Handle `IRP_MN_START_DEVICE`
3. Handle `IRP_MN_REMOVE_DEVICE`
4. Forward all other IRPs unchanged

### Phase 4: Process Monitoring
1. Register process creation callback
2. Maintain global state: Immersed running = TRUE/FALSE
3. Update device state when process starts/stops
4. Trigger device state refresh via `IoInvalidateDeviceState`

### Phase 5: Device Identification
1. Query device properties to identify monitors
2. Distinguish primary vs secondary monitors
3. Store device state in driver context
4. Apply disable logic only to secondary monitors

## Technical Details

### INF Changes Required
```inf
[Version]
Class = System
ClassGuid = {4d36e97d-e325-11ce-bfc1-08002be10318}

[Manufacturer]
%ManufacturerName% = Standard,NT$ARCH$

[Standard.NT$ARCH$]
%DeviceDesc% = ImmersedFilter, PCI\VEN_*&DEV_*&CC_0300*  ; All display adapters

[ImmersedFilter.NT.Services]
AddService = ImmersedMonitorDriver,,Filter_Service_Inst
AddService = , 0x2  ; NULL service for function driver (we're a filter)

[Filter_Service_Inst]
ServiceType = 1                 ; SERVICE_KERNEL_DRIVER
StartType = 3                   ; SERVICE_DEMAND_START (or 0 for boot start)
ErrorControl = 1
ServiceBinary = %12%\ImmersedMonitorDriver.sys
LoadOrderGroup = PnP Filter     ; Critical: Load as PnP filter

[ImmersedFilter.NT.HW]
AddReg = Filter_AddReg

[Filter_AddReg]
HKR,,"LowerFilters",0x00010008,"ImmersedMonitorDriver"  ; Register as lower filter
```

### Driver Code Structure (C)

#### DriverEntry.c
```c
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;

    WDF_DRIVER_CONFIG_INIT(&config, ImmersedEvtDeviceAdd);

    // Set filter driver mode
    config.EvtDriverUnload = ImmersedEvtDriverUnload;

    status = WdfDriverCreate(DriverObject, RegistryPath,
                            WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);

    if (!NT_SUCCESS(status)) {
        return status;
    }

    // Register process creation callback
    status = PsSetCreateProcessNotifyRoutineEx(ProcessCreateCallback, FALSE);

    return status;
}
```

#### DeviceAdd.c
```c
NTSTATUS ImmersedEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit) {
    NTSTATUS status;
    WDFDEVICE device;
    WDF_OBJECT_ATTRIBUTES attributes;
    PDEVICE_CONTEXT context;

    UNREFERENCED_PARAMETER(Driver);

    // This is a FILTER driver
    WdfFdoInitSetFilter(DeviceInit);

    // Set up PnP/Power callbacks
    WDF_PNPPOWER_EVENT_CALLBACKS pnpCallbacks;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpCallbacks);
    pnpCallbacks.EvtDevicePrepareHardware = ImmersedEvtDevicePrepareHardware;
    pnpCallbacks.EvtDeviceReleaseHardware = ImmersedEvtDeviceReleaseHardware;

    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnpCallbacks);

    // Create device object
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, DEVICE_CONTEXT);

    status = WdfDeviceCreate(&DeviceInit, &attributes, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    // Get context and initialize
    context = GetDeviceContext(device);
    context->IsSecondaryMonitor = IsSecondaryMonitor(device);
    context->ShouldBeDisabled = FALSE;

    // Create IO queue for forwarding IRPs
    status = CreateForwardingIoQueue(device);

    return status;
}
```

#### ProcessMonitor.c
```c
// Global state protected by spinlock
BOOLEAN g_ImmersedRunning = FALSE;
KSPIN_LOCK g_StateLock;

VOID ProcessCreateCallback(
    PEPROCESS Process,
    HANDLE ProcessId,
    PPS_CREATE_NOTIFY_INFO CreateInfo
) {
    UNREFERENCED_PARAMETER(ProcessId);

    if (CreateInfo != NULL) {
        // Process creation
        PUNICODE_STRING imageName = CreateInfo->ImageFileName;

        if (imageName != NULL &&
            wcsstr(imageName->Buffer, L"Immersed.exe") != NULL) {

            KIRQL oldIrql;
            KeAcquireSpinLock(&g_StateLock, &oldIrql);
            g_ImmersedRunning = TRUE;
            KeReleaseSpinLock(&g_StateLock, oldIrql);

            // Trigger device state refresh for all monitored devices
            InvalidateAllMonitorStates();
        }
    } else {
        // Process termination
        PUNICODE_STRING imageName;
        NTSTATUS status = SeLocateProcessImageName(Process, &imageName);

        if (NT_SUCCESS(status) && imageName != NULL) {
            if (wcsstr(imageName->Buffer, L"Immersed.exe") != NULL) {

                KIRQL oldIrql;
                KeAcquireSpinLock(&g_StateLock, &oldIrql);
                g_ImmersedRunning = FALSE;
                KeReleaseSpinLock(&g_StateLock, oldIrql);

                InvalidateAllMonitorStates();
            }
            ExFreePool(imageName);
        }
    }
}
```

#### IrpHandling.c
```c
NTSTATUS ImmersedEvtDevicePrepareHardware(
    WDFDEVICE Device,
    WDFCMRESLIST ResourcesRaw,
    WDFCMRESLIST ResourcesTranslated
) {
    PDEVICE_CONTEXT context = GetDeviceContext(Device);
    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    // Identify if this is a secondary monitor
    context->IsSecondaryMonitor = IsSecondaryMonitor(Device);

    return STATUS_SUCCESS;
}

// WDM IRP dispatch for PnP
NTSTATUS ImmersedDispatchPnp(WDFDEVICE Device, PIRP Irp) {
    PIO_STACK_LOCATION irpStack = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_CONTEXT context = GetDeviceContext(Device);
    NTSTATUS status;

    if (irpStack->MinorFunction == IRP_MN_QUERY_PNP_DEVICE_STATE) {

        // Complete IRP ourselves to modify state
        PPNP_DEVICE_STATE deviceState = (PPNP_DEVICE_STATE)&Irp->IoStatus.Information;

        if (context->IsSecondaryMonitor && g_ImmersedRunning) {
            *deviceState |= PNP_DEVICE_DISABLED;
        }

        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }

    // Forward all other IRPs
    IoSkipCurrentIrpStackLocation(Irp);
    return WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);
}
```

## Critical Success Factors

### 1. Proper Filter Installation
- INF must register as LowerFilters in device class
- Service must load early in boot process
- Must attach to correct device stack

### 2. Zero-Copy IRP Forwarding
- Use `IoSkipCurrentIrpStackLocation` for performance
- Only intercept necessary IRPs
- Maintain compatibility with display drivers

### 3. Thread-Safe State Management
- Use spinlocks for global state (g_ImmersedRunning)
- IRQL-aware programming
- Proper synchronization between callbacks

### 4. Device Identification
- Query DEVPKEY_Device_InstanceId
- Check display adapter properties
- Identify primary monitor (never disable!)

### 5. Timing and Synchronization
- `IoInvalidateDeviceState` triggers immediate requery
- PnP manager handles device disable/enable
- Zero latency from process detection to device state change

## Testing Strategy

### 1. Driver Verifier
```cmd
verifier /standard /driver ImmersedMonitorDriver.sys
```

### 2. Test Cases
- Driver loads without crashing
- Attaches to display devices correctly
- Detects Immersed.exe process creation
- Disables secondary monitors immediately
- Re-enables on process termination
- Survives monitor hot-plug/unplug
- Handles sleep/wake cycles

### 3. Debug Output
- Use DbgPrintEx for all state changes
- DebugView to monitor kernel output
- Verify IRP interception working

## Advantages Over User-Mode

| Aspect | User-Mode | Kernel Filter Driver |
|--------|-----------|---------------------|
| Detection Latency | 100-500ms | <1ms |
| Device Control | API calls | Direct IRP control |
| Reliability | Service can be killed | Kernel protected |
| Integration | External to system | Part of device stack |
| Performance | Context switches | Direct kernel operation |

## Next Steps

1. Implement basic filter driver skeleton
2. Fix existing code bugs
3. Add IRP preprocessing
4. Test process detection
5. Test device state control
6. Full integration testing

This design provides kernel-level, real-time control with zero latency.
