# ImmersedMonitorDriver - Technical Analysis

## Executive Summary

This Windows kernel driver project attempts to disable secondary monitors when Immersed VR is running. However, it contains **critical architectural flaws and implementation bugs** that prevent functionality.

## Critical Issues Found

### 1. Driver Initialization Order Failure (DriverEntry.cpp:110-118)
**Issue**: IO queue created before device exists
```cpp
WdfIoQueueCreate(g_Device, ...);  // g_Device is NULL
// ...
WdfDeviceCreate(&pInit, ..., &g_Device);  // Created after queue!
```
**Impact**: Driver load fails immediately

### 2. WDFDEVICE_INIT Misuse (Multiple locations)
**Issue**: `WdfDeviceInitFree(pInit)` called after successful device creation
**Impact**: Double-free causing system crashes

### 3. C++ Object Construction Bug (DriverEntry.cpp:137-146)
**Issue**: `WdfObjectAllocateContext` doesn't call C++ constructors
```cpp
WdfObjectAllocateContext(..., (PVOID*)&g_Monitor);
g_Monitor->Initialize();  // Calling method on unconstructed object!
```
**Impact**: Immediate crash on vtable access

### 4. Broken Process Detection (ProcessMonitor.cpp:119)
**Issue**: Hardcoded to check PID 4 (System process) instead of "Immersed.exe"
**Impact**: Never detects target process

### 5. Non-Functional Device Control (DeviceManager.cpp:22-92)
**Issue**: Custom CM_* APIs that fundamentally don't work
- `IoGetDeviceObjectPointer` expects device path, not instance ID
- `IoInvalidateDeviceState` doesn't disable devices
**Impact**: Cannot disable monitors

### 6. NULL Pointer Dereference (DeviceManager.cpp:241)
**Issue**: `DisabledMonitors` static array never allocated
**Impact**: Crash on first disable attempt

### 7. Use-After-Free (DeviceManager.cpp:207-211)
**Issue**: `GetDeviceInstanceId` returns pointer to freed memory
**Impact**: Heap corruption

### 8. Architectural Flaw: Wrong Driver Type
**Issue**: Root-enumerated software device cannot control display hardware
```inf
Root\ImmersedMonitorDriver  ; Not attached to display stack!
```
**Impact**: Driver has no access to monitor devices

## What the Project Needs to Achieve

**Goal**: Disable secondary monitors when Immersed VR launches, re-enable on exit

**Current Approach**: Standalone kernel driver (doesn't work)

## Recommended Solution: User-Mode Service

### Architecture
```
Immersed.exe → Named Pipe → Windows Service (SYSTEM) → SetupAPI/CfgMgr32 → Disable Monitors
```

### Why This Works
- Uses legitimate Windows APIs: `CM_Disable_DevNode()`, `CM_Enable_DevNode()`
- Same APIs Device Manager uses
- No kernel code required
- No driver signing needed
- Easier to develop and debug

### Implementation Outline

```cpp
// Windows Service (C++)
#include <setupapi.h>
#include <cfgmgr32.h>

class MonitorController {
    std::vector<DEVINST> disabledDevices;

public:
    void DisableSecondaryMonitors() {
        // Enumerate displays
        HDEVINFO devInfo = SetupDiGetClassDevs(&GUID_DEVCLASS_DISPLAY,
                                                NULL, NULL, DIGCF_PRESENT);

        SP_DEVINFO_DATA devInfoData = {sizeof(SP_DEVINFO_DATA)};
        for (DWORD i = 0; SetupDiEnumDeviceInfo(devInfo, i, &devInfoData); i++) {
            if (!IsPrimaryDisplay(devInfoData.DevInst)) {
                // Disable using official API
                CM_Disable_DevNode(devInfoData.DevInst, 0);
                disabledDevices.push_back(devInfoData.DevInst);
            }
        }
        SetupDiDestroyDeviceInfoList(devInfo);
    }

    void EnableSecondaryMonitors() {
        for (auto devInst : disabledDevices) {
            CM_Enable_DevNode(devInst, 0);
        }
        disabledDevices.clear();
    }
};

// Service communicates with Immersed.exe via named pipe
// Monitors process lifecycle and controls devices
```

### Required Libraries
- `setupapi.lib`
- `cfgmgr32.lib`

### Deployment
1. Install as Windows Service with SYSTEM privileges
2. Immersed.exe sends START/STOP commands via IPC
3. Service handles device enable/disable operations

## Alternative Solutions (If Kernel Required)

### Option A: Display Filter Driver
- Implement WDDM miniport filter
- Attach to display adapter stack
- Intercept DxgkDdi* callbacks
- **Complexity**: Very High
- **Requires**: WHQL signing, WDDM expertise

### Option B: Bus Filter Driver
- Filter ACPI/PCI bus for monitor devices
- Handle `IRP_MN_QUERY_PNP_DEVICE_STATE`
- Return `PNP_DEVICE_DISABLED` for secondary monitors
- **Complexity**: High
- **Requires**: Deep PnP knowledge

### Option C: Indirect Display Driver (IDD)
- Create virtual displays using IddCx framework
- Mirror primary to virtual display
- Disable physical secondaries
- **Complexity**: Medium
- **Requires**: Windows 10+ only

## Immediate Action Items

### If Pursuing User-Mode Solution (Recommended)
1. Create Visual Studio Windows Service project
2. Implement device enumeration using SetupAPI
3. Implement CM_Disable/Enable_DevNode calls
4. Add IPC mechanism for Immersed.exe communication
5. Handle service lifecycle properly
6. Add logging and error handling

### If Fixing Kernel Driver (Not Recommended)
1. Change to C (not C++) for WDF compatibility
2. Fix device creation order
3. Switch to `PsSetCreateProcessNotifyRoutineEx` for process monitoring
4. Redesign as bus filter driver
5. Implement proper IRP handling
6. Get code signing certificate
7. Extensive testing with Driver Verifier

## Why User-Mode is Better

| Aspect | Kernel Driver | User-Mode Service |
|--------|---------------|-------------------|
| Development | Very Complex | Moderate |
| Debugging | Difficult | Easy |
| Stability | Crash = BSOD | Crash = Service restart |
| Signing | WHQL required | Standard authenticode |
| APIs | Custom/Complex | Built-in Windows APIs |
| Deployment | Complex | Standard installer |
| Maintenance | Difficult | Easy |
| **Functionality** | **Need filter driver** | **Full access via APIs** |

## Conclusion

The current kernel driver cannot work due to fundamental architectural issues. The **recommended path forward is a user-mode Windows Service** using official Windows APIs.

This approach:
- Achieves the desired functionality
- Avoids kernel complexity
- Uses supported Microsoft APIs
- Is production-ready
- Is maintainable long-term

Contact Windows driver experts if kernel-mode is absolutely required, as the current architecture needs complete redesign as a filter driver.
