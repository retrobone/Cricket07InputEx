#include "globals.h"
#include "config.h"
#include "input.h"
#include "rumble.h"
#include "ui_icons.h"

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        Config_Load(hModule);
        MH_Initialize();

        Input_InstallHooks();
        Rumble_InstallHooks();
        UIIcons_InstallHooks();

        MH_EnableHook(MH_ALL_HOOKS);
    }
    else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        Input_Shutdown();
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
    }
    return TRUE;
}