#include "display_pacing.h"
#include "display_pacer.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <dxgi1_2.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

// Nanoseconds added to every VBlank's host period (EeScheduler.cpp).
extern std::atomic<int32_t> g_orochiPaceTrimNs;

namespace
{
    bool s_inStep = false; // GS thread only

    double seconds()
    {
        static const double tick = [] {
            LARGE_INTEGER frequency;
            QueryPerformanceFrequency(&frequency);
            return 1.0 / static_cast<double>(frequency.QuadPart);
        }();
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return static_cast<double>(now.QuadPart) * tick;
    }

    // Follows the refreshes of the screen the game is on. (The swap chain's own
    // statistics always describe the main screen, whichever one the window is on.)
    class RefreshWatch
    {
    public:
        // GS thread: `output` is the screen now (null: unknown). Takes the reference.
        void follow(IDXGIOutput *output)
        {
            {
                std::lock_guard lock(m_mutex);
                if (m_next)
                    m_next->Release();
                m_next = output;
                m_changed = true;
                m_clock = {};
            }
            if (!m_started)
            {
                m_started = true;
                std::thread([this] { run(); }).detach(); // lives as long as the game
            }
        }

        RefreshClock clock()
        {
            std::lock_guard lock(m_mutex);
            return m_clock;
        }

    private:
        void run()
        {
            SetThreadDescription(GetCurrentThread(), L"RefreshWatch");
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); // it only takes the time
            IDXGIOutput *output = nullptr;
            for (;;)
            {
                {
                    std::lock_guard lock(m_mutex);
                    if (m_changed)
                    {
                        if (output)
                            output->Release();
                        output = m_next;
                        m_next = nullptr;
                        m_changed = false;
                    }
                }
                if (!output || FAILED(output->WaitForVBlank()))
                {
                    Sleep(100);
                    continue;
                }
                const double now = seconds();
                std::lock_guard lock(m_mutex);
                if (!m_changed)
                    m_clock.woke(now);
            }
        }

        std::mutex m_mutex;
        IDXGIOutput *m_next = nullptr;
        bool m_changed = false, m_started = false;
        RefreshClock m_clock;
    };
}

bool orochiPacingEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("OROCHI_PACING");
        return !value || std::atoi(value) != 0;
    }();
    return enabled;
}

bool orochiScreenInStep()
{
    return s_inStep;
}

void orochiFramePresented(IDXGISwapChain1 *swapChain, double gamePeriod)
{
    static const bool log = std::getenv("OROCHI_PACING_LOG") != nullptr;
    if (!swapChain || (!orochiPacingEnabled() && !log))
        return;
    const double now = seconds();
    static DisplayPacer pacer = [] {
        DisplayPacer made;
        if (const char *target = std::getenv("OROCHI_PACING_TARGET")) // percent of a refresh, for tests
            made.target = std::atoi(target) / 100.0;
        return made;
    }();
    static RefreshWatch watch;

    // The screen the window is on, and its mode, may change at any time (F10, moved,
    // screen_rate.cpp): looked at once a second.
    static double nextLook = 0.0;
    static HMONITOR monitor = nullptr;
    static DWORD rate = 0;
    if (now >= nextLook)
    {
        nextLook = now + 1.0;
        IDXGIOutput *output = nullptr;
        if (SUCCEEDED(swapChain->GetContainingOutput(&output)) && output)
        {
            DXGI_OUTPUT_DESC description{};
            output->GetDesc(&description);
            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            EnumDisplaySettingsW(description.DeviceName, ENUM_CURRENT_SETTINGS, &mode);
            if (description.Monitor != monitor || mode.dmDisplayFrequency != rate)
            {
                monitor = description.Monitor;
                rate = mode.dmDisplayFrequency;
                watch.follow(output);
            }
            else
                output->Release();
        }
    }

    const RefreshClock clock = watch.clock();
    double trim = 0.0;
    if (clock.settled)
        trim = pacer.frame(now, clock.last(), clock.period, gamePeriod);
    s_inStep = orochiPacingEnabled() && clock.settled && pacer.locked;
    g_orochiPaceTrimNs.store(s_inStep ? static_cast<int32_t>(trim * 1e9) : 0, std::memory_order_relaxed);
    if (!log || !clock.settled)
        return;

    // How long each frame will stay: the refreshes between this one and the one before.
    static double before = 0.0;
    static unsigned presents = 0u, longer = 0u, shorter = 0u;
    static double phaseSum = 0.0, phaseSquares = 0.0;
    const int perFrame = std::max(1, static_cast<int>(gamePeriod / clock.period + 0.5));
    if (before != 0.0)
    {
        const double place = std::floor((now - clock.last()) / clock.period), placeBefore = std::floor((before - clock.last()) / clock.period);
        const int stayed = static_cast<int>(place - placeBefore);
        longer += stayed > perFrame ? 1u : 0u;
        shorter += stayed < perFrame ? 1u : 0u;
        const double cycles = (now - clock.last()) / clock.period, phase = cycles - std::floor(cycles);
        phaseSum += phase;
        phaseSquares += phase * phase;
        if (++presents == 300u)
        {
            const double mean = phaseSum / presents;
            std::printf("[Orochi:pacing] frames=%u longer=%u shorter=%u phase=%.2f+-%.2f screen=%.3fHz trim=%.1fus in-step=%d\n", presents, longer, shorter,
                        mean, std::sqrt(std::max(0.0, phaseSquares / presents - mean * mean)), 1.0 / clock.period, trim * 1e6, s_inStep ? 1 : 0);
            std::fflush(stdout);
            presents = longer = shorter = 0u;
            phaseSum = phaseSquares = 0.0;
        }
    }
    before = now;
}
