#include "globals.h"
#include "ui_icons.h"

static StringAssign_t Real_StringAssign = (StringAssign_t)0x0070BB70;
static ControlIcons_t Original_ControlIcons = nullptr;
static FilterIcon_t Original_FilterIcon = nullptr;
static uintptr_t g_pendingBx = 0;

static void __cdecl Hook_ControlIcons(int bitmask, char* outString) {
    Original_ControlIcons(bitmask, outString);

    if (outString && strncmp(outString, "bdgb", 4) == 0) {
        if (g_iconMode == 0) {
            // Keyboard Mode -> changes "bdgb" prefix to "bdkb"
            outString[2] = 'k';
        }
        else if (g_iconMode == 2) {
            // Xbox Mode -> swaps button asset names
            switch (bitmask) {
            case 0x1:    strcpy(outString, "xbbx"); break;        // A
            case 0x2:    strcpy(outString, "xbbsquare"); break;  // X
            case 0x4000: strcpy(outString, "xbbtriang"); break;  // Y
            case 0x8000: strcpy(outString, "xbbcircle"); break;  // B
            case 0x100:  strcpy(outString, "xbbl1"); break;      // LB
            case 0x800:  strcpy(outString, "xbbr1"); break;      // RB
            case 0x200:  strcpy(outString, "xbbl2"); break;      // LT
            case 0x1000: strcpy(outString, "xbbr2"); break;      // RT
            case 0x4:    strcpy(outString, "xbbstart"); break;   // Start
            case 0x2000: strcpy(outString, "xbbselect"); break;  // Back
            }
        }
    }
}

static void __cdecl Hook_FilterIcon(void* param_1, char* param_2) {
    // Capture the UI element pointer
    uintptr_t current_esi;
    __asm { mov current_esi, esi }

    if (!param_2) {
        if (Original_FilterIcon) Original_FilterIcon(param_1, param_2);
        return;
    }

    // Select icon cleanup: If the label right after a 'bx' is $0, wipe the icon
    if (g_pendingBx) {
        if (strcmp(param_2, "$0") == 0 && *(DWORD*)g_pendingBx == 0x007936D8) {
            int** pScreen = ((int** (*)())0x00487930)();
            short screen = (pScreen && *pScreen) ? *(short*)((char*)*pScreen + 4) : -1;

            void* dev = ((void* (*)())0x004ae220)();
            int devCheck = ((int(__fastcall*)(void*, void*))0x004ae490)(dev, nullptr);

            if (screen != 0xa8d && (devCheck == 0 || screen != 1)) {
                Real_StringAssign((void*)(g_pendingBx + 0x70), "trans");
            }
        }
        g_pendingBx = 0; // Always reset immediately
    }

    // Mapping & Tracking
    const char* targetTex = nullptr;

    if (_stricmp(param_2, "bx") == 0) {
        targetTex = "xbbx";
        // Only queue the pointer if it's readable and matches the expected vtable
        g_pendingBx = (!IsBadReadPtr((void*)current_esi, 4) && *(DWORD*)current_esi == 0x007936D8) ? current_esi : 0;
    }
    else if (_stricmp(param_2, "bsquare") == 0) targetTex = "xbbsquare";
    else if (_stricmp(param_2, "btriang") == 0) targetTex = "xbbtriang";
    else if (_stricmp(param_2, "bcircle") == 0) targetTex = "xbbcircle";
    else if (_stricmp(param_2, "bl1") == 0) targetTex = "xbbl1";
    else if (_stricmp(param_2, "br1") == 0) targetTex = "xbbr1";
    else if (_stricmp(param_2, "bl2") == 0) targetTex = "xbbl2";
    else if (_stricmp(param_2, "br2") == 0) targetTex = "xbbr2";
    else if (_stricmp(param_2, "bstart") == 0) targetTex = "xbbstart";
    else if (_stricmp(param_2, "bselect") == 0) targetTex = "xbbselect";

    if (targetTex) {
        if (g_iconMode == 2) Real_StringAssign(param_1, targetTex);       // Xbox
        else if (g_iconMode == 0) Real_StringAssign(param_1, "trans");    // Default behaviour ; PC
        else Real_StringAssign(param_1, param_2);                         // PlayStation
        return;
    }

    if (Original_FilterIcon) Original_FilterIcon(param_1, param_2);
}

void UIIcons_InstallHooks() {
    MH_CreateHook((LPVOID)0x004c8a20, &Hook_FilterIcon, (LPVOID*)&Original_FilterIcon);
    MH_CreateHook((LPVOID)0x004b1cf0, &Hook_ControlIcons, (LPVOID*)&Original_ControlIcons);
}