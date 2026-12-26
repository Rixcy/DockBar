#pragma once
#include "../src/common.h"

// ---------- What main.cpp normally provides ----------
HINSTANCE gInst;
HWND gCtl;
std::atomic<bool> gOn;
bool gHotkey = true;
void wake() {}
void turnOn() {}
void turnOff() {}
void quitApp() {}
void rebuild() {}
void toggleMacKeys() {}
bool startsWithWindows() { return true; }
void setStartWithWindows(bool) {}
