#include "screen_rate.h"
#include "runtime/ee_scheduler.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

int orochiScreenRateFor(int current, const std::vector<int> &rates, int gameRate)
{
    // Windows rounds 59.94 down to 59: one less than a multiple is that multiple.
    const auto suits = [gameRate](int rate) { return rate >= gameRate - 1 && (rate % gameRate == 0 || (rate + 1) % gameRate == 0); };
    if (suits(current))
        return 0;
    int best = 0;
    for (const int rate : rates)
        if (suits(rate) && (best == 0 || rate > best))
            best = rate;
    return best;
}

void orochiScreenRateTick(void *handle, bool leaving)
{
    static const bool wanted = [] {
        const char *value = std::getenv("OROCHI_SCREEN_RATE");
        return value && std::strcmp(value, "match") == 0;
    }();
    if (!wanted)
        return;
    static bool looked = false;     // this full screen was dealt with already
    static std::wstring changed;    // the screen whose rate was changed
    const HWND window = static_cast<HWND>(handle);
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    RECT area{};
    const bool covers = !leaving && !IsIconic(window) && GetMonitorInfoW(monitor, &info) && GetWindowRect(window, &area) &&
                        area.left <= info.rcMonitor.left && area.top <= info.rcMonitor.top &&
                        area.right >= info.rcMonitor.right && area.bottom >= info.rcMonitor.bottom;
    if (!covers || (!changed.empty() && changed != info.szDevice))
    {
        looked = false;
        if (!changed.empty())
        {
            ChangeDisplaySettingsExW(changed.c_str(), nullptr, nullptr, 0, nullptr);
            std::printf("[Orochi:screen] rate given back\n");
            std::fflush(stdout);
            changed.clear();
        }
        return;
    }
    if (looked)
        return;
    looked = true;
    DEVMODEW current{};
    current.dmSize = sizeof(current);
    if (!EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &current))
        return;
    std::vector<int> rates;
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    for (DWORD i = 0; EnumDisplaySettingsW(info.szDevice, i, &mode); ++i)
        if (mode.dmPelsWidth == current.dmPelsWidth && mode.dmPelsHeight == current.dmPelsHeight &&
            mode.dmBitsPerPel == current.dmBitsPerPel)
            rates.push_back(static_cast<int>(mode.dmDisplayFrequency));
    const int rate = orochiScreenRateFor(static_cast<int>(current.dmDisplayFrequency), rates, EeScheduler::palVideo() ? 50 : 60);
    if (rate == 0)
        return;
    const int before = static_cast<int>(current.dmDisplayFrequency);
    current.dmDisplayFrequency = static_cast<DWORD>(rate);
    current.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    // The driver is asked first: a refused mode never reaches the screen.
    LONG result = ChangeDisplaySettingsExW(info.szDevice, &current, nullptr, CDS_FULLSCREEN | CDS_TEST, nullptr);
    if (result == DISP_CHANGE_SUCCESSFUL)
        result = ChangeDisplaySettingsExW(info.szDevice, &current, nullptr, CDS_FULLSCREEN, nullptr);
    if (result == DISP_CHANGE_SUCCESSFUL)
        changed = info.szDevice;
    std::printf("[Orochi:screen] %d Hz -> %d Hz: %s\n", before, rate, result == DISP_CHANGE_SUCCESSFUL ? "ok" : "refused");
    std::fflush(stdout);
}
