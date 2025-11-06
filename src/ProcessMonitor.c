/*++

Module Name:
    ProcessMonitor.c

Abstract:
    Process creation monitoring for Immersed.exe detection.
    Uses PsSetCreateProcessNotifyRoutineEx for real-time callbacks.

Environment:
    Kernel mode

--*/

#include "Common.h"

VOID
ProcessCreateCallback(
    _In_ PEPROCESS Process,
    _In_ HANDLE ProcessId,
    _In_opt_ PPS_CREATE_NOTIFY_INFO CreateInfo
    )
/*++

Routine Description:
    **CRITICAL CALLBACK** - Called by Windows when ANY process is created or terminated.

    We monitor for Immersed.exe:
    - When created: Set global flag and disable all secondary monitors
    - When terminated: Clear flag and re-enable monitors

Arguments:
    Process - Pointer to EPROCESS structure
    ProcessId - Process ID
    CreateInfo - Non-NULL on creation, NULL on termination

Return Value:
    None

--*/
{
    KIRQL oldIrql;
    BOOLEAN wasRunning;
    PUNICODE_STRING imageName = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(ProcessId);

    if (CreateInfo != NULL) {
        //
        // Process Creation
        //
        imageName = CreateInfo->ImageFileName;

        if (imageName != NULL && imageName->Buffer != NULL) {

            KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
                      "Process created: %wZ\n", imageName));

            //
            // Check if this is Immersed.exe (case-insensitive)
            //
            if (wcsstr(imageName->Buffer, L"Immersed.exe") != NULL ||
                wcsstr(imageName->Buffer, L"immersed.exe") != NULL ||
                wcsstr(imageName->Buffer, L"IMMERSED.EXE") != NULL) {

                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                          "\n"));
                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                          "╔════════════════════════════════════════════════════╗\n"));
                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                          "║  IMMERSED.EXE DETECTED - DISABLING MONITORS       ║\n"));
                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                          "╚════════════════════════════════════════════════════╝\n"));
                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                          "\n"));

                //
                // Set global flag
                //
                KeAcquireSpinLock(&g_DriverGlobals.StateLock, &oldIrql);
                wasRunning = g_DriverGlobals.ImmersedProcessRunning;
                g_DriverGlobals.ImmersedProcessRunning = TRUE;
                KeReleaseSpinLock(&g_DriverGlobals.StateLock, oldIrql);

                //
                // If we just transitioned to running, invalidate all monitor states
                // This will trigger IRP_MN_QUERY_PNP_DEVICE_STATE for all devices
                //
                if (!wasRunning) {
                    InvalidateAllMonitorStates();
                }
            }
        }

    } else {
        //
        // Process Termination
        //
        // On termination, CreateInfo is NULL, so we need to get the image name differently
        //
        status = SeLocateProcessImageName(Process, &imageName);

        if (NT_SUCCESS(status) && imageName != NULL) {

            KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL,
                      "Process terminated: %wZ\n", imageName));

            //
            // Check if this is Immersed.exe
            //
            if (wcsstr(imageName->Buffer, L"Immersed.exe") != NULL ||
                wcsstr(imageName->Buffer, L"immersed.exe") != NULL ||
                wcsstr(imageName->Buffer, L"IMMERSED.EXE") != NULL) {

                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                          "\n"));
                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                          "╔════════════════════════════════════════════════════╗\n"));
                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                          "║  IMMERSED.EXE TERMINATED - RE-ENABLING MONITORS   ║\n"));
                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                          "╚════════════════════════════════════════════════════╝\n"));
                KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                          "\n"));

                //
                // Clear global flag
                //
                KeAcquireSpinLock(&g_DriverGlobals.StateLock, &oldIrql);
                wasRunning = g_DriverGlobals.ImmersedProcessRunning;
                g_DriverGlobals.ImmersedProcessRunning = FALSE;
                KeReleaseSpinLock(&g_DriverGlobals.StateLock, oldIrql);

                //
                // If we just transitioned to not running, invalidate all monitor states
                //
                if (wasRunning) {
                    InvalidateAllMonitorStates();
                }
            }

            //
            // Free the image name buffer allocated by SeLocateProcessImageName
            //
            ExFreePool(imageName);
        }
    }
}
