#pragma once

static constexpr int kNumRumbleEvents = 13;

extern const char* const kRumbleIniKeys[kNumRumbleEvents];
extern bool g_rumbleEventEnabled[kNumRumbleEvents];

void Rumble_InstallHooks();
void Rumble_UpdateTimers();
void Rumble_ClearSlot(int slot);
void Rumble_StopAll();