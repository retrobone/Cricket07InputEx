#include "globals.h"
#include "input.h"
#include "hotplug.h"
#include "rumble.h"
#include <cstring>

static PushEvent_t PushEvent = (PushEvent_t)0x006efa00;

static CControl_Update_t Original_CControl_Update = nullptr;
static LoadConfig_t      Original_LoadConfig = nullptr;

bool g_lastInputWasGamepad = false;

static inline void SetAxisFloat(int* pControl, int offsetIndex, float value) {
    pControl[offsetIndex] = *(int*)&value;
}

static inline float NormalizeAxis(Sint16 raw, bool invert) {
    if (abs(raw) <= 4900) return 0.0f;
    float v = raw / 32767.0f;
    return invert ? -v : v;
}

// DIRECTINPUT7 PROXY
#pragma comment(linker, "/EXPORT:DirectInputCreateA=_DirectInputCreateA@16")
typedef HRESULT(__stdcall* DirectInputCreateA_t)(HINSTANCE, DWORD, LPVOID*, LPUNKNOWN);
static DirectInputCreateA_t Real_DirectInputCreateA = nullptr;

extern "C" HRESULT __stdcall DirectInputCreateA(HINSTANCE hinst, DWORD dwVersion, LPVOID* ppDI, LPUNKNOWN punkOuter) {
    if (!Real_DirectInputCreateA) {
        char syspath[MAX_PATH];
        GetSystemDirectoryA(syspath, MAX_PATH);
        strcat_s(syspath, MAX_PATH, "\\dinput.dll");
        HMODULE hMod = LoadLibraryA(syspath);
        if (hMod) {
            Real_DirectInputCreateA = (DirectInputCreateA_t)GetProcAddress(hMod, "DirectInputCreateA");
        }
    }
    return Real_DirectInputCreateA ? Real_DirectInputCreateA(hinst, dwVersion, ppDI, punkOuter) : 0x80004005;
}

// INPUT INJECTORS
static void InjectGamepad(int* pControl, SDL_Gamepad* pad) {
    float lX = NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX), false);
    float lY = NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY), true);
    SetAxisFloat(pControl, 2, lX);
    SetAxisFloat(pControl, 3, lY);

    bool dpadUp = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP) || (lY > 0.5f);
    bool dpadDown = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN) || (lY < -0.5f);
    bool dpadLeft = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || (lX < -0.5f);
    bool dpadRight = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || (lX > 0.5f);

    bool bN = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_NORTH);
    bool bW = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_WEST);
    bool bE = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST);
    bool bS = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH);
    bool bLB = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    bool bRB = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    bool bLT = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16000;
    bool bRT = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16000;
    bool bStart = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START);
    bool bBack = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK);

    PushEvent(pControl, dpadUp ? 1 : 0, 6, 0x10);
    PushEvent(pControl, dpadDown ? 1 : 0, 7, 0x20);
    PushEvent(pControl, dpadLeft ? 1 : 0, 8, 0x40);
    PushEvent(pControl, dpadRight ? 1 : 0, 9, 0x80);

    PushEvent(pControl, bN ? 1 : 0, 2, 0x4000);
    PushEvent(pControl, bW ? 1 : 0, 1, 0x2);
    PushEvent(pControl, bE ? 1 : 0, 0, 0x8000);
    PushEvent(pControl, bS ? 1 : 0, 3, 0x1);
    PushEvent(pControl, bLB ? 1 : 0, 10, 0x100);
    PushEvent(pControl, bRB ? 1 : 0, 13, 0x800);
    PushEvent(pControl, bLT ? 1 : 0, 11, 0x200);
    PushEvent(pControl, bRT ? 1 : 0, 14, 0x1000);
    PushEvent(pControl, bStart ? 1 : 0, 4, 4);
    PushEvent(pControl, bBack ? 1 : 0, 15, 0x2000);

    float rX = NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX), false);
    float rY = NormalizeAxis(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY), true);
    SetAxisFloat(pControl, 4, rX);
    SetAxisFloat(pControl, 5, rY);

    PushEvent(pControl, (rX < -0.5f) ? 1 : 0, 16, 0x10000);
    PushEvent(pControl, (rX > 0.5f) ? 1 : 0, 17, 0x20000);
    PushEvent(pControl, (rY > 0.5f) ? 1 : 0, 18, 0x40000);
    PushEvent(pControl, (rY < -0.5f) ? 1 : 0, 19, 0x80000);

    if (dpadUp || dpadDown || dpadLeft || dpadRight ||
        bN || bW || bE || bS || bLB || bRB || bLT || bRT || bStart || bBack ||
        lX != 0.0f || lY != 0.0f || rX != 0.0f || rY != 0.0f) {
        g_lastInputWasGamepad = true;
    }
}

static void InjectJoystick(int* pControl, SDL_Joystick* joy) {
    float lX = NormalizeAxis(SDL_GetJoystickAxis(joy, 0), false);
    float lY = NormalizeAxis(SDL_GetJoystickAxis(joy, 1), true);
    SetAxisFloat(pControl, 2, lX);
    SetAxisFloat(pControl, 3, lY);

    Uint8 hat = SDL_GetJoystickHat(joy, 0);
    bool dpadUp = (hat & SDL_HAT_UP) || (lY > 0.5f);
    bool dpadDown = (hat & SDL_HAT_DOWN) || (lY < -0.5f);
    bool dpadLeft = (hat & SDL_HAT_LEFT) || (lX < -0.5f);
    bool dpadRight = (hat & SDL_HAT_RIGHT) || (lX > 0.5f);

    bool b0 = SDL_GetJoystickButton(joy, 0);
    bool b1 = SDL_GetJoystickButton(joy, 1);
    bool b2 = SDL_GetJoystickButton(joy, 2);
    bool b3 = SDL_GetJoystickButton(joy, 3);
    bool b4 = SDL_GetJoystickButton(joy, 4);
    bool b5 = SDL_GetJoystickButton(joy, 5);
    bool b6 = SDL_GetJoystickButton(joy, 6);
    bool b7 = SDL_GetJoystickButton(joy, 7);
    bool b8 = SDL_GetJoystickButton(joy, 8);
    bool b9 = SDL_GetJoystickButton(joy, 9);

    PushEvent(pControl, dpadUp ? 1 : 0, 6, 0x10);
    PushEvent(pControl, dpadDown ? 1 : 0, 7, 0x20);
    PushEvent(pControl, dpadLeft ? 1 : 0, 8, 0x40);
    PushEvent(pControl, dpadRight ? 1 : 0, 9, 0x80);

    PushEvent(pControl, b0 ? 1 : 0, 2, 0x4000); // Triangle
    PushEvent(pControl, b3 ? 1 : 0, 1, 0x2);    // Square
    PushEvent(pControl, b1 ? 1 : 0, 0, 0x8000); // Circle
    PushEvent(pControl, b2 ? 1 : 0, 3, 0x1);    // Cross
    PushEvent(pControl, b4 ? 1 : 0, 10, 0x100); // L1
    PushEvent(pControl, b5 ? 1 : 0, 13, 0x800); // R1
    PushEvent(pControl, b6 ? 1 : 0, 11, 0x200); // L2
    PushEvent(pControl, b7 ? 1 : 0, 14, 0x1000);// R2
    PushEvent(pControl, b9 ? 1 : 0, 4, 4);      // Start
    PushEvent(pControl, b8 ? 1 : 0, 15, 0x2000);// Select

    float rX = NormalizeAxis(SDL_GetJoystickAxis(joy, 2), false);
    float rY = NormalizeAxis(SDL_GetJoystickAxis(joy, 3), true);
    SetAxisFloat(pControl, 4, rX);
    SetAxisFloat(pControl, 5, rY);

    PushEvent(pControl, (rX < -0.5f) ? 1 : 0, 16, 0x10000);
    PushEvent(pControl, (rX > 0.5f) ? 1 : 0, 17, 0x20000);
    PushEvent(pControl, (rY > 0.5f) ? 1 : 0, 18, 0x40000);
    PushEvent(pControl, (rY < -0.5f) ? 1 : 0, 19, 0x80000);

    if (dpadUp || dpadDown || dpadLeft || dpadRight ||
        b0 || b1 || b2 || b3 || b4 || b5 || b6 || b7 || b8 || b9 ||
        lX != 0.0f || lY != 0.0f || rX != 0.0f || rY != 0.0f) {
        g_lastInputWasGamepad = true;
    }
}

static void InjectKeyboard(int* pControl) {
    auto keyDown = [](int vk) -> bool { return (GetAsyncKeyState(vk) & 0x8000) != 0; };

    bool kS = keyDown('S'), kW = keyDown('W'), kA = keyDown('A'), kD = keyDown('D');
    bool kEsc = keyDown(VK_ESCAPE), kRet = keyDown(VK_RETURN);
    bool kShift = keyDown(VK_SHIFT), kSpace = keyDown(VK_SPACE);
    bool kX = keyDown('X'), kLAlt = keyDown(VK_LMENU), kRAlt = keyDown(VK_RMENU);
    bool kUp = keyDown(VK_UP), kDown = keyDown(VK_DOWN), kLeft = keyDown(VK_LEFT), kRight = keyDown(VK_RIGHT);

    PushEvent(pControl, kS ? 1 : 0, 0, 0x1);
    PushEvent(pControl, kW ? 1 : 0, 1, 0x4000);
    PushEvent(pControl, kA ? 1 : 0, 2, 0x2);
    PushEvent(pControl, kD ? 1 : 0, 3, 0x8000);

    PushEvent(pControl, kEsc ? 1 : 0, 4, 4);
    PushEvent(pControl, kRet ? 1 : 0, 5, 8);
    PushEvent(pControl, kShift ? 1 : 0, 11, 0x100);
    PushEvent(pControl, kSpace ? 1 : 0, 13, 0x800);
    PushEvent(pControl, kX ? 1 : 0, 15, 0x2000);
    PushEvent(pControl, kLAlt ? 1 : 0, 11, 0x200);
    PushEvent(pControl, kRAlt ? 1 : 0, 14, 0x1000);

    PushEvent(pControl, kUp ? 1 : 0, 6, 0x10);
    PushEvent(pControl, kDown ? 1 : 0, 7, 0x20);
    PushEvent(pControl, kLeft ? 1 : 0, 8, 0x40);
    PushEvent(pControl, kRight ? 1 : 0, 9, 0x80);

    float kbAxisX = (kRight ? 1.0f : 0.0f) - (kLeft ? 1.0f : 0.0f);
    float kbAxisY = (kUp ? 1.0f : 0.0f) - (kDown ? 1.0f : 0.0f);
    SetAxisFloat(pControl, 2, kbAxisX);
    SetAxisFloat(pControl, 3, kbAxisY);

    if (kS || kW || kA || kD || kEsc || kRet || kShift || kSpace || kX ||
        kLAlt || kRAlt || kUp || kDown || kLeft || kRight) {
        g_lastInputWasGamepad = false;
    }
}

// HOOKS
static void __fastcall Hook_CControl_Update(int* pControl, void* edx) {
    if (!pControl) return;

    int deviceType = pControl[0x2570 / 4];
    if (deviceType != 5 && deviceType != 1 && deviceType != 8) {
        Original_CControl_Update(pControl, edx);
        return;
    }

    Hotplug_Update();
    Rumble_UpdateTimers();

    if (deviceType == 5 || deviceType == 1) {
        int padIndex = Hotplug_GetPadIndex(pControl);
        if (padIndex >= 0 && padIndex < 4) {
            if (activePads[padIndex])      InjectGamepad(pControl, activePads[padIndex]);
            else if (activeJoys[padIndex]) InjectJoystick(pControl, activeJoys[padIndex]);
        }
    }
    else if (deviceType == 8) {
        InjectKeyboard(pControl);
    }
}

static DWORD __fastcall Hook_LoadConfig(void* pThis, void* edx, char* file, char* devName) {
    DWORD f_dual = Original_LoadConfig(pThis, edx, file, devName);

    // 3 = generic template (no dual sticks)
    if (devName && strncmp(devName, "___", 3) != 0 && *(int*)((char*)pThis + 0x25d0) == 3) {
        DWORD f_dual2 = Original_LoadConfig(pThis, edx, file, (char*)"Logitech Dual Action USB");
        if (f_dual2 && *(int*)((char*)pThis + 0x25d0) != 3)
            return f_dual2;
    }
    return f_dual;
}

void Input_InstallHooks() {
    Hotplug_InstallHooks();
    MH_CreateHook((LPVOID)0x006fa2f0, &Hook_CControl_Update, (LPVOID*)&Original_CControl_Update);
    MH_CreateHook((LPVOID)0x006fc1f0, &Hook_LoadConfig, (LPVOID*)&Original_LoadConfig);
}

void Input_Shutdown() {
    Rumble_StopAll();
    Hotplug_Shutdown();
}