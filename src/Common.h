/*++

Module Name:
    Common.h

Abstract:
    Common header file with data structures and function prototypes.

Environment:
    Kernel mode

--*/

#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <ntstrsafe.h>
#include <initguid.h>
#include <devpkey.h>

//
// Pool tag for memory allocations
//
#define IMMERSED_POOL_TAG 'rmmI'

//
// Device context structure
//
typedef struct _DEVICE_CONTEXT {
    WDFDEVICE WdfDevice;
    PDEVICE_OBJECT WdmDeviceObject;
    PDEVICE_OBJECT LowerDeviceObject;
    BOOLEAN IsSecondaryMonitor;
    BOOLEAN DisabledByUs;
    LIST_ENTRY ListEntry;
    UNICODE_STRING DeviceInstanceId;
    WCHAR InstanceIdBuffer[256];
} DEVICE_CONTEXT, *PDEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, GetDeviceContext)

//
// Global driver state
//
typedef struct _DRIVER_GLOBALS {
    BOOLEAN ImmersedProcessRunning;
    KSPIN_LOCK StateLock;
    LIST_ENTRY DeviceListHead;
    KSPIN_LOCK DeviceListLock;
} DRIVER_GLOBALS, *PDRIVER_GLOBALS;

extern DRIVER_GLOBALS g_DriverGlobals;

//
// DriverEntry.c
//
DRIVER_INITIALIZE DriverEntry;

EVT_WDF_DRIVER_DEVICE_ADD ImmersedEvtDeviceAdd;
EVT_WDF_DRIVER_UNLOAD ImmersedEvtDriverUnload;
EVT_WDF_OBJECT_CONTEXT_CLEANUP ImmersedEvtDriverCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL ImmersedEvtIoDeviceControl;

//
// DeviceControl.c
//
EVT_WDF_DEVICE_PREPARE_HARDWARE ImmersedEvtDevicePrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE ImmersedEvtDeviceReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY ImmersedEvtDeviceD0Entry;
EVT_WDF_DEVICE_D0_EXIT ImmersedEvtDeviceD0Exit;

NTSTATUS
ImmersedPreprocessPnp(
    _In_ WDFDEVICE Device,
    _Inout_ PIRP Irp
    );

VOID
AddDeviceToGlobalList(
    _In_ PDEVICE_CONTEXT DeviceContext
    );

VOID
RemoveDeviceFromGlobalList(
    _In_ PDEVICE_CONTEXT DeviceContext
    );

VOID
InvalidateAllMonitorStates(
    VOID
    );

VOID
ReenableAllMonitors(
    VOID
    );

BOOLEAN
IsSecondaryMonitorDevice(
    _In_ WDFDEVICE Device,
    _In_ PDEVICE_CONTEXT DeviceContext
    );

//
// ProcessMonitor.c
//
VOID
ProcessCreateCallback(
    _In_ PEPROCESS Process,
    _In_ HANDLE ProcessId,
    _In_opt_ PPS_CREATE_NOTIFY_INFO CreateInfo
    );

//
// Monitor device interface GUID
// {E6F07B5F-EE97-4a90-B076-33F57BF4EAA7}
//
DEFINE_GUID(GUID_DEVINTERFACE_MONITOR,
    0xE6F07B5F, 0xEE97, 0x4a90, 0xB0, 0x76, 0x33, 0xF5, 0x7B, 0xF4, 0xEA, 0xA7);

//
// Display adapter class GUID
// {4D36E968-E325-11CE-BFC1-08002BE10318}
//
DEFINE_GUID(GUID_DEVCLASS_DISPLAY,
    0x4D36E968, 0xE325, 0x11CE, 0xBF, 0xC1, 0x08, 0x00, 0x2B, 0xE1, 0x03, 0x18);
