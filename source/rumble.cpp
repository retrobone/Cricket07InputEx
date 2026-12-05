#include "globals.h"
#include "rumble.h"

struct RumbleStep {
    uint16_t low;    // Left grip heavy motor (0..65535)
    uint16_t high;   // Right grip crisp motor (0..65535)
    uint16_t trig;   // Xbox One/Series impulse triggers (0..65535, safely ignored on 360/XInput clones)
    uint32_t ms;     // Step duration (0 = end)
};

static constexpr int kMaxRumbleSteps = 4;

static constexpr RumbleStep kRumblePatterns[kNumRumbleEvents][kMaxRumbleSteps] = {
    // 0: ball_hitbat_ideal — crisp, noticeable sweet-spot pop (shorter & cleaner than early/late)
    { { 30000, 65535, 32000, 105 }, { 0, 0, 0, 0 } },

    // 1: ball_hitbat_early — dull, jarring handle vibration (heavy left kick -> low rattle)
    { { 62000, 20000,     0,  55 }, { 34000, 12000, 0, 115 }, { 0, 0, 0, 0 } },

    // 2: ball_hitbat_late — sharper edge jar + heavy follow-through
    { { 58000, 52000, 18000,  55 }, { 36000, 22000, 0, 115 }, { 0, 0, 0, 0 } },

    // 3: ball_hitbody — deep hollow chest/rib thud (pure heavy motor, no high buzz)
    { { 65535,     0,     0, 130 }, { 32000,     0, 0, 110 }, { 0, 0, 0, 0 } },

    // 4: ball_hitpads — muffled medium thump (distinctly softer than body/helmet, heavier than bat)
    { { 52000, 24000,     0,  95 }, { 24000, 10000, 0,  85 }, { 0, 0, 0, 0 } },

    // 5: ball_hithelmet — violent shock + ringing fade
    { { 65535, 65535, 50000,  95 }, { 26000, 48000, 22000, 100 }, { 0, 24000, 0, 90 }, { 0, 0, 0, 0 } },

    // 6: pat_bat — short kick-started tap (overcomes Xbox left-motor deadzone without feeling heavy)
    { { 44000,     0,     0,  45 }, { 20000,     0, 0,  40 }, { 0, 0, 0, 0 } },

    // 7: catch_skier — solid sting in the palms
    { { 56000, 46000, 32000,  75 }, { 28000,     0, 0,  85 }, { 0, 0, 0, 0 } },

    // 8: catch_ground — quick light pickup tick
    { {     0, 34000, 16000,  65 }, { 0, 0, 0, 0 } },

    // 9: break_stumps — sharp timber hit -> brief pause -> bail clatter
    { { 48000, 65535, 42000,  70 }, { 0, 0, 0, 50 }, { 22000, 52000, 24000, 85 }, { 0, 0, 0, 0 } },

    // 10: fielder_dive — turf impact -> grass skid fade
    { { 62000, 24000,     0, 105 }, { 36000, 40000, 18000, 115 }, { 16000, 22000, 0, 105 }, { 0, 0, 0, 0 } },

    // 11: wicket_break — bowled: heavier timber thud -> pause -> bail rattle
    { { 62000, 65535, 55000,  80 }, { 0, 0, 0, 55 }, { 28000, 56000, 28000, 95 }, { 0, 0, 0, 0 } },

    // 12: batsman_dive — heaviest ground slam -> longer slide
    { { 65535, 28000,     0, 125 }, { 42000, 44000, 20000, 125 }, { 18000, 24000, 0, 115 }, { 0, 0, 0, 0 } },
};

const char* const kRumbleIniKeys[kNumRumbleEvents] = {
    "BallHitBatIdeal", //  0
    "BallHitBatEarly", //  1
    "BallHitBatLate",  //  2
    "BallHitBody",     //  3
    "BallHitPads",     //  4
    "BallHitHelmet",   //  5
    "PatBat",          //  6
    "CatchSkier",      //  7
    "CatchGround",     //  8
    "BreakStumps",     //  9
    "FielderDive",     // 10
    "WicketBreak",     // 11
    "BatsmanDive",     // 12
};

bool g_rumbleEventEnabled[kNumRumbleEvents] = {
    true, true, true, true, true, true, true,
    true, true, true, true, true, true
};

struct ActiveRumble {
    int eventId = -1;
    int stepIdx = 0;
    Uint64 stepEndMs = 0;
    bool active = false;
};

static ActiveRumble g_RumbleSlots[4];
static void* s_rumblePadPtrs[4] = { nullptr };
static int g_overrideEventId = -1;

// Engine hooks & function pointers
typedef void(__thiscall* SubscribeEvent_t)(void* pListener, int eventId);
static SubscribeEvent_t PC_SubscribeEvent = (SubscribeEvent_t)0x0059ED20;

typedef void* (__fastcall* RumbleListenerCtor_t)(void* pThis, void* edx);
static RumbleListenerCtor_t Original_RumbleListenerCtor = nullptr;

typedef void(__thiscall* RumbleDispatch_t)(void* pThis, DWORD* pEventData);
static RumbleDispatch_t Original_RumbleDispatch = nullptr;

static uint16_t ScaleRumble(uint16_t val) {
    uint32_t scaled = (uint32_t)(val * g_rumbleScale);
    return (uint16_t)(scaled > 65535 ? 65535 : scaled);
}

static void SendStepToSDL(int slot, uint16_t low, uint16_t high, uint16_t trig, uint32_t durMs) {
    if (slot < 0 || slot >= 4) return;
    uint16_t sLow = ScaleRumble(low);
    uint16_t sHigh = ScaleRumble(high);
    uint16_t sTrig = ScaleRumble(trig);
    Uint32 sdlDur = (sLow == 0 && sHigh == 0 && sTrig == 0) ? 0 : durMs;

    if (activePads[slot]) {
        SDL_RumbleGamepad(activePads[slot], sLow, sHigh, sdlDur);
        SDL_RumbleGamepadTriggers(activePads[slot], sTrig, sTrig, sdlDur);
    }
    else if (activeJoys[slot]) {
        SDL_RumbleJoystick(activeJoys[slot], sLow, sHigh, sdlDur);
    }
}


void Rumble_UpdateTimers() {
    Uint64 now = SDL_GetTicks();
    for (int i = 0; i < 4; ++i) {
        auto& r = g_RumbleSlots[i];
        if (!r.active || now < r.stepEndMs) continue;

        r.stepIdx++;
        if (r.eventId >= 0 && r.eventId < kNumRumbleEvents && r.stepIdx < kMaxRumbleSteps) {
            const auto& step = kRumblePatterns[r.eventId][r.stepIdx];
            if (step.ms > 0) {
                SendStepToSDL(i, step.low, step.high, step.trig, step.ms);
                r.stepEndMs = now + step.ms;
                continue;
            }
        }

        SendStepToSDL(i, 0, 0, 0, 0);
        r.active = false;
    }
}

void Rumble_ClearSlot(int slot) {
    if (slot < 0 || slot >= 4) return;
    s_rumblePadPtrs[slot] = nullptr;
    g_RumbleSlots[slot] = {};
}

void Rumble_StopAll() {
    for (int i = 0; i < 4; ++i) {
        if (activePads[i]) {
            SDL_RumbleGamepad(activePads[i], 0, 0, 0);
            SDL_RumbleGamepadTriggers(activePads[i], 0, 0, 0);
        }
        if (activeJoys[i]) {
            SDL_RumbleJoystick(activeJoys[i], 0, 0, 0);
        }
        g_RumbleSlots[i] = {};
    }
}

static int ResolveRumbleSlot(void* pPadDevice, int eventId) {
    if (!pPadDevice) {
        // AI fielding/bowling events pass nullptr; only allow fallback for wicket_break (11)
        // so a human batsman still feels getting bowled out by an AI bowler
        if (eventId == 11) {
            for (int i = 0; i < 4; ++i) {
                if (activePads[i] || activeJoys[i]) return i;
            }
        }
        return -1;
    }

    for (int i = 0; i < 4; ++i) {
        if (s_rumblePadPtrs[i] == pPadDevice) return i;
    }
    for (int i = 0; i < 4; ++i) {
        if (!s_rumblePadPtrs[i] && (activePads[i] || activeJoys[i])) {
            s_rumblePadPtrs[i] = pPadDevice;
            return i;
        }
    }
    return -1;
}

static void __fastcall Hook_RumbleDispatch(void* pThis, void* edx, DWORD* pEventData) {
    if (pEventData) {
        DWORD code = pEventData[0];
        DWORD arg1 = pEventData[1];

        if (code == 0x48 && arg1 != 0) {
            // 0x48 = pat_bat (subscribed on PS2, omitted from PC switch table)
            DWORD mapped[2] = { 0x3B, arg1 };
            g_overrideEventId = 6; // PatBat
            Original_RumbleDispatch(pThis, mapped);
            g_overrideEventId = -1;
            return;
        }
        if (code == 0x3A && arg1 != 0) {
            // 0x3A = ball_hitbody (EA accidentally mapped this to 6/pat_bat)
            DWORD mapped[2] = { 0x3B, arg1 };
            g_overrideEventId = 3; // BallHitBody
            Original_RumbleDispatch(pThis, mapped);
            g_overrideEventId = -1;
            return;
        }
    }
    Original_RumbleDispatch(pThis, pEventData);
}

static void* __fastcall Hook_RumbleListenerCtor(void* pThis, void* edx) {
    void* res = Original_RumbleListenerCtor(pThis, edx);

    memset(s_rumblePadPtrs, 0, sizeof(s_rumblePadPtrs));
    memset(g_RumbleSlots, 0, sizeof(g_RumbleSlots));

    static constexpr int kRumbleEvents[11] = {
        0x34, 0x48, 0x3A, 0x3B, 0x3C, 0x7E, 0x66, 0x52, 0x67, 0x4E, 0x50
    };
    for (int ev : kRumbleEvents) {
        PC_SubscribeEvent(pThis, ev);
    }

    return res;
}

static void __cdecl Hook_TriggerRumble(void* pPadDevice, int eventId) {
    if (!g_enableRumble || g_rumbleScale <= 0.0f) return;
    if (!g_lastInputWasGamepad) return;
    if (g_overrideEventId != -1) eventId = g_overrideEventId;
    if (eventId < 0 || eventId >= kNumRumbleEvents) return;
    if (!g_rumbleEventEnabled[eventId]) return;

    int slot = ResolveRumbleSlot(pPadDevice, eventId);
    if (slot < 0 || slot >= 4) return;

    const auto& step = kRumblePatterns[eventId][0];
    if (step.ms == 0) return;

    Uint64 now = SDL_GetTicks();
    auto& r = g_RumbleSlots[slot];
    r.eventId = eventId;
    r.stepIdx = 0;
    r.stepEndMs = now + step.ms;
    r.active = true;

    SendStepToSDL(slot, step.low, step.high, step.trig, step.ms);
}

void Rumble_InstallHooks() {
    if (!g_enableRumble) return;

    DWORD oldProtect;
    VirtualProtect((LPVOID)0x005D0C09, 2, PAGE_EXECUTE_READWRITE, &oldProtect);
    memset((LPVOID)0x005D0C09, 0x90, 2);
    VirtualProtect((LPVOID)0x005D0C09, 2, oldProtect, &oldProtect);

    MH_CreateHook((LPVOID)0x005D0E00, &Hook_RumbleListenerCtor, (LPVOID*)&Original_RumbleListenerCtor);
    MH_CreateHook((LPVOID)0x005D0C00, &Hook_RumbleDispatch, (LPVOID*)&Original_RumbleDispatch);
    MH_CreateHook((LPVOID)0x005D09B0, &Hook_TriggerRumble, nullptr);
}