#include "globals.h"
#include "config.h"
#include "rumble.h"

int g_iconMode = 0;
int g_enableRumble = 1;
float g_rumbleScale = 1.0f;

void Config_Load(HMODULE hModule) {
    char iniPath[MAX_PATH];
    GetModuleFileNameA(hModule, iniPath, MAX_PATH);

    char* slash = strrchr(iniPath, '\\');
    if (slash) {
        strcpy_s(slash + 1, MAX_PATH - (slash + 1 - iniPath), "Cricket07InputEx.ini");
    }

    g_iconMode = GetPrivateProfileIntA("Controller", "IconMode", 0, iniPath);
    if (g_iconMode < 0 || g_iconMode > 2) g_iconMode = 0;

    g_enableRumble = GetPrivateProfileIntA("Controller", "Rumble", 1, iniPath);

    int strength = GetPrivateProfileIntA("Controller", "RumbleStrength", 100, iniPath);
    if (strength < 0) strength = 0;
    if (strength > 200) strength = 200;
    g_rumbleScale = strength / 100.0f;

    for (int i = 0; i < kNumRumbleEvents; ++i) {
        int val = GetPrivateProfileIntA("Rumble", kRumbleIniKeys[i], 1, iniPath);
        g_rumbleEventEnabled[i] = (val != 0);
    }
}