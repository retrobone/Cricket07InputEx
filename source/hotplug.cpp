#include "globals.h"
#include "hotplug.h"
#include "rumble.h"
#include <cstdint>
#include <cstring>

// MEMORY ADDRESSES
static DWORD* ENGINE_DEVICE_COUNT = (DWORD*)0x00A3A670;
static void* ENGINE_DEVICE_TABLE = (void*)0x00A384F0;
static PushEvent_t PushEvent = (PushEvent_t)0x006efa00;

typedef void* (__cdecl* GetAppHost_t)();
typedef void* (__thiscall* GetCtrlMgr_t)(void* pHost);
typedef void(__thiscall* SetCtrlSide_t)(void* pControl, const char* side);
typedef void(__thiscall* SetCtrlActive_t)(void* pControl, BYTE active);
typedef void(__cdecl* ClearDeviceSlot_t)(DWORD ctrlId);
typedef DWORD* (__cdecl* INPUT_getstate_t)(int devIdx, DWORD cmd);

static GetAppHost_t      Engine_GetAppHost = (GetAppHost_t)0x0040bad0;
static GetCtrlMgr_t      Engine_GetCtrlMgr = (GetCtrlMgr_t)0x006e5c40;
static SetCtrlSide_t     Engine_SetCtrlSide = (SetCtrlSide_t)0x006eec50;
static SetCtrlActive_t   Engine_SetCtrlActive = (SetCtrlActive_t)0x006efdc0;
static ClearDeviceSlot_t Engine_ClearDeviceSlot = (ClearDeviceSlot_t)0x00487d90;

// HOOK POINTERS
static INPUT_init_t     Original_INPUT_init = nullptr;
static INPUT_getstate_t Original_INPUT_getstate = nullptr;

// SHARED SDL STATE (extern'd by input.cpp & rumble.cpp)
SDL_Gamepad* activePads[4] = { nullptr };
SDL_Joystick* activeJoys[4] = { nullptr };
bool          s_sdlInitialized = false;

// INTERNAL SLOT TRACKING
static int* s_padControls[4] = { nullptr };
static bool      s_slotWasActive[4] = { false, false, false, false };
static bool      s_sanitized[4] = { false, false, false, false };
static ULONGLONG s_slotOpenedMs[4] = { 0, 0, 0, 0 };
static ULONGLONG s_lastHotplugScanMs = 0;

// VIRTUAL DEVICE INFO BUFFERS (returned by Hook_INPUT_getstate for cmd == 2 & 6)
static bool s_virtualInfoReady = false;
static BYTE s_virtualDevInfo[4][0x220];
static BYTE s_virtualPollState[0x10C];

static void InitVirtualDeviceInfo() {
    if (s_virtualInfoReady) return;
    memset(s_virtualDevInfo, 0, sizeof(s_virtualDevInfo));
    memset(s_virtualPollState, 0, sizeof(s_virtualPollState));

    *(DWORD*)(s_virtualPollState + 0x00) = 4; // Gamepad type

    for (int i = 0; i < 4; ++i) {
        BYTE* info = s_virtualDevInfo[i];
        *(DWORD*)(info + 0x00) = 4;    // Gamepad class -> CControl +0x2570 = 5
        *(DWORD*)(info + 0x04) = 1;    // Present flag  -> CControl +0x257C |= 0x02
        *(DWORD*)(info + 0x08) = 0x37; // X, Y, Z, Rx/Rz caps
        strcpy_s((char*)(info + 0x14), 0x14, "N");
        strcpy_s((char*)(info + 0x118), 0x100, "Logitech Dual Action USB");
    }
    s_virtualInfoReady = true;
}

static void ClearPadState(int* pControl) {
    float zero = 0.0f;
    int zeroBits = *(int*)&zero;
    pControl[2] = zeroBits;
    pControl[3] = zeroBits;
    pControl[4] = zeroBits;
    pControl[5] = zeroBits;

    struct BtnMap { int id; DWORD mask; };
    static constexpr BtnMap kAllButtons[] = {
        { 6, 0x10 },{ 7, 0x20 },{ 8, 0x40 },{ 9, 0x80 },
        { 2, 0x4000 },{ 1, 0x2 },{ 0, 0x8000 },{ 3, 0x1 },
        { 10, 0x100 },{ 13, 0x800 },{ 11, 0x200 },{ 14, 0x1000 },
        { 4, 0x4 },{ 15, 0x2000 },
        { 16, 0x10000 },{ 17, 0x20000 },{ 18, 0x40000 },{ 19, 0x80000 }
    };
    for (const auto& b : kAllButtons) {
        PushEvent(pControl, 0, b.id, b.mask);
    }
}

static bool IsDeviceAlreadyOpen(SDL_JoystickID id) {
    for (int i = 0; i < 4; ++i) {
        if (activePads[i] && SDL_GetGamepadID(activePads[i]) == id) return true;
        if (activeJoys[i] && SDL_GetJoystickID(activeJoys[i]) == id) return true;
    }
    return false;
}

static void HandleSlotRemoved(int freedSlot) {
    Rumble_ClearSlot(freedSlot);
    s_slotOpenedMs[freedSlot] = 0;

    // Promote a higher slot opened within 8s (handles BT -> USB overlap without shifting P2 -> P3)
    ULONGLONG now = GetTickCount64();
    for (int j = freedSlot + 1; j < 4; ++j) {
        if ((activePads[j] || activeJoys[j]) &&
            s_slotOpenedMs[j] != 0 &&
            (now - s_slotOpenedMs[j]) <= 8000) {
            activePads[freedSlot] = activePads[j];
            activeJoys[freedSlot] = activeJoys[j];
            s_slotOpenedMs[freedSlot] = s_slotOpenedMs[j];

            activePads[j] = nullptr;
            activeJoys[j] = nullptr;
            s_slotOpenedMs[j] = 0;
            Rumble_ClearSlot(j);
            break;
        }
    }
}

static void PruneDisconnectedSlots() {
    for (int i = 0; i < 4; ++i) {
        if (activePads[i] && !SDL_GamepadConnected(activePads[i])) {
            SDL_CloseGamepad(activePads[i]);
            activePads[i] = nullptr;
            HandleSlotRemoved(i);
        }
        else if (activeJoys[i] && !SDL_JoystickConnected(activeJoys[i])) {
            SDL_CloseJoystick(activeJoys[i]);
            activeJoys[i] = nullptr;
            HandleSlotRemoved(i);
        }
    }
}

static void OpenDeviceIntoFreeSlot(SDL_JoystickID id, bool forceRawJoystick) {
    PruneDisconnectedSlots();
    if (IsDeviceAlreadyOpen(id)) return;

    for (int i = 0; i < 4; ++i) {
        if (!activePads[i] && !activeJoys[i]) {
            if (!forceRawJoystick && SDL_IsGamepad(id)) {
                activePads[i] = SDL_OpenGamepad(id);
            }
            else if (forceRawJoystick || !SDL_IsGamepad(id)) {
                activeJoys[i] = SDL_OpenJoystick(id);
            }
            if (activePads[i] || activeJoys[i]) {
                s_slotOpenedMs[i] = GetTickCount64();
            }
            break;
        }
    }
}

static void SyncEngineGamepadSlots() {
    void* host = Engine_GetAppHost();
    void* mgr = host ? Engine_GetCtrlMgr(host) : nullptr;
    if (!mgr) return;

    uint32_t count = *(uint32_t*)((char*)mgr + 0x0C);
    int** arr = *(int***)((char*)mgr + 0x1C);
    if (!arr || count == 0 || count > 16) return;

    int padSlot = 0;
    for (uint32_t i = 0; i < count; ++i) {
        int* ctrl = arr[i];
        if (!ctrl) continue;

        int devType = ctrl[0x2570 / 4];
        if (devType != 5 && devType != 1) continue;

        if (padSlot < 4) {
            BYTE* pFlags = (BYTE*)((char*)ctrl + 0x257C);
            DWORD* pConnected = (DWORD*)((char*)ctrl + 0x25EC);
            DWORD  ctrlId = *(DWORD*)((char*)ctrl + 0x256C);
            char* sideStr = (char*)ctrl + 0x2558;

            if (!s_sanitized[padSlot]) {
                *pFlags &= 0x23; // Strip uninitialized heap bits left by CControl ctor
                s_sanitized[padSlot] = true;
            }

            s_padControls[padSlot] = ctrl;
            bool hasPad = (activePads[padSlot] != nullptr) || (activeJoys[padSlot] != nullptr);

            if (hasPad) {
                *pFlags |= 0x02;
                *pConnected = 1;
                if (sideStr[0] == 'H' || sideStr[0] == 'A') {
                    Engine_SetCtrlActive(ctrl, 1);
                }
                s_slotWasActive[padSlot] = true;
            }
            else {
                *pFlags &= ~(0x01 | 0x02);
                *pConnected = 0;
                if (s_slotWasActive[padSlot]) {
                    ClearPadState(ctrl);
                    Engine_ClearDeviceSlot(ctrlId);
                    Engine_SetCtrlSide(ctrl, "N");
                    Engine_SetCtrlActive(ctrl, 0);
                    s_slotWasActive[padSlot] = false;
                }
            }
        }
        padSlot++;
    }
}

// ENGINE HOOKS
static int __fastcall Hook_INPUT_init(void* ecx, void* edx) {
    int result = Original_INPUT_init(ecx, edx);
    InitVirtualDeviceInfo();

    DWORD realCount = *ENGINE_DEVICE_COUNT;
    DWORD oldProtect;
    VirtualProtect(ENGINE_DEVICE_TABLE, 32 * 0x10C, PAGE_READWRITE, &oldProtect);

    int existingPads = 0;
    for (DWORD i = 0; i < realCount && i < 32; ++i) {
        DWORD* rec = (DWORD*)((uintptr_t)ENGINE_DEVICE_TABLE + (i * 0x10C));
        if (rec[0] != 0 && (rec[2] & 0xFF) == 4) {
            existingPads++;
        }
    }

    // Append virtual gamepad slots after real DirectInput devices (max 32 table slots)
    DWORD newCount = realCount;
    while (existingPads < 3 && newCount < 32) {
        DWORD* padRecord = (DWORD*)((uintptr_t)ENGINE_DEVICE_TABLE + (newCount * 0x10C));
        memset(padRecord, 0, 0x10C);
        padRecord[2] = 4; // Gamepad class; padRecord[0] stays 0 so shutdown never releases a fake COM ptr
        newCount++;
        existingPads++;
    }

    *ENGINE_DEVICE_COUNT = newCount;
    VirtualProtect(ENGINE_DEVICE_TABLE, 32 * 0x10C, oldProtect, &oldProtect);
    return result;
}

static DWORD* __cdecl Hook_INPUT_getstate(int devIdx, DWORD cmd) {
    InitVirtualDeviceInfo();

    DWORD totalCount = *ENGINE_DEVICE_COUNT;
    if (cmd == 1) {
        return (DWORD*)(uintptr_t)totalCount;
    }

    if (devIdx >= 0 && (DWORD)devIdx < totalCount) {
        DWORD* padRecord = (DWORD*)((uintptr_t)ENGINE_DEVICE_TABLE + (devIdx * 0x10C));
        if (padRecord[0] == 0) {
            if (cmd == 2) return (DWORD*)s_virtualDevInfo[devIdx & 3];
            if (cmd == 6) return (DWORD*)s_virtualPollState;
            return nullptr;
        }
    }

    return Original_INPUT_getstate(devIdx, cmd);
}

// PUBLIC API
void Hotplug_InstallHooks() {
    MH_CreateHook((LPVOID)0x0076cb30, &Hook_INPUT_init, (LPVOID*)&Original_INPUT_init);
    MH_CreateHook((LPVOID)0x0076ca20, &Hook_INPUT_getstate, (LPVOID*)&Original_INPUT_getstate);
}

void Hotplug_Update() {
    if (!s_sdlInitialized) {
        SDL_SetHint(SDL_HINT_JOYSTICK_ENHANCED_REPORTS, "1");
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
        SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK | SDL_INIT_EVENTS);
        s_sdlInitialized = true;
    }

    SDL_UpdateGamepads();
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
            OpenDeviceIntoFreeSlot(event.gdevice.which, false);
        }
        else if (event.type == SDL_EVENT_JOYSTICK_ADDED) {
            if (!SDL_IsGamepad(event.jdevice.which)) {
                OpenDeviceIntoFreeSlot(event.jdevice.which, true);
            }
        }
        else if (event.type == SDL_EVENT_GAMEPAD_REMOVED) {
            for (int i = 0; i < 4; ++i) {
                if (activePads[i] && SDL_GetGamepadID(activePads[i]) == event.gdevice.which) {
                    SDL_CloseGamepad(activePads[i]);
                    activePads[i] = nullptr;
                    HandleSlotRemoved(i);
                    break;
                }
            }
        }
        else if (event.type == SDL_EVENT_JOYSTICK_REMOVED) {
            for (int i = 0; i < 4; ++i) {
                if (activeJoys[i] && SDL_GetJoystickID(activeJoys[i]) == event.jdevice.which) {
                    SDL_CloseJoystick(activeJoys[i]);
                    activeJoys[i] = nullptr;
                    HandleSlotRemoved(i);
                    break;
                }
            }
        }
    }

    PruneDisconnectedSlots();

    // 1-second fallback scan in case a Win32 device change message is dropped
    ULONGLONG nowMs = GetTickCount64();
    if (nowMs - s_lastHotplugScanMs >= 1000) {
        s_lastHotplugScanMs = nowMs;

        int padCount = 0;
        SDL_JoystickID* padIds = SDL_GetGamepads(&padCount);
        if (padIds) {
            for (int k = 0; k < padCount; ++k) OpenDeviceIntoFreeSlot(padIds[k], false);
            SDL_free(padIds);
        }

        int joyCount = 0;
        SDL_JoystickID* joyIds = SDL_GetJoysticks(&joyCount);
        if (joyIds) {
            for (int k = 0; k < joyCount; ++k) {
                if (!SDL_IsGamepad(joyIds[k])) OpenDeviceIntoFreeSlot(joyIds[k], true);
            }
            SDL_free(joyIds);
        }
    }

    SyncEngineGamepadSlots();
}

int Hotplug_GetPadIndex(int* pControl) {
    for (int i = 0; i < 4; ++i) {
        if (s_padControls[i] == pControl) return i;
    }
    return -1;
}

void Hotplug_Shutdown() {
    if (!s_sdlInitialized) return;
    for (int i = 0; i < 4; ++i) {
        if (activePads[i]) { SDL_CloseGamepad(activePads[i]); activePads[i] = nullptr; }
        if (activeJoys[i]) { SDL_CloseJoystick(activeJoys[i]); activeJoys[i] = nullptr; }
    }
    SDL_Quit();
    s_sdlInitialized = false;
}