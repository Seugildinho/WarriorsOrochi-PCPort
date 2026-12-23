#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// Keeps the game's frames clear of the moment the screen refreshes.
//
// The game makes a frame every 16.667 ms and a 60 Hz screen takes one about as
// often, but each on its own clock. When a frame arrives close to the refresh, a
// millisecond of jitter decides which refresh shows it: one picture stays for two
// refreshes and the next is never seen, again and again until the clocks drift
// apart, which takes minutes. This gives the game's clock a tiny push (at most
// 0.36 %, unheard and unseen) so frames always arrive at the same safe point.
// Only for screens at the game's rate or a multiple of it; on others it does nothing.
//
// Em portugues: evita engasgos quando o jogo e o monitor quase coincidem.
class DisplayPacer
{
public:
    static constexpr double kMaxTrim = 60e-6;        // seconds per frame
    static constexpr double kTolerance = 0.005;      // the screen's rate against the game's
    double target = 0.30;                            // where in the refresh a frame should arrive

    // A frame was handed over at `present`; the screen refreshed at `refresh` and does so
    // every `refreshPeriod`; the game makes a frame every `gamePeriod` (all in seconds).
    // Returns what to add to the game's next period.
    double frame(double present, double refresh, double refreshPeriod, double gamePeriod)
    {
        locked = false;
        if (!(refreshPeriod > 0.001) || !(gamePeriod > 0.001))
            return 0.0;
        const double refreshes = std::max(1.0, std::round(gamePeriod / refreshPeriod));
        // What would be left if nothing were done, corrected once and for all below.
        const double drift = refreshes * refreshPeriod - gamePeriod;
        if (std::fabs(drift) > gamePeriod * kTolerance)
            return 0.0;
        double cycles = (present - refresh) / refreshPeriod;
        phase = cycles - std::floor(cycles);
        double error = target - phase;
        error -= std::round(error); // the short way round
        average += (error - average) * 0.05;
        // A stall puts the frames anywhere: start over from where they are now.
        if (std::fabs(error - average) > 0.25)
            average = error;
        locked = true;
        return std::clamp(drift + average * refreshPeriod * 0.02, -kMaxTrim, kMaxTrim);
    }

    double phase = 0.0, average = 0.0; // last frame's place, smoothed distance to the target
    bool locked = false;               // the screen's rate suits the game's
};

// When the screen refreshes, from a thread that wakes at each refresh: always a
// little late, now and then a lot, or not at all. The earliest wakes are the truth.
class RefreshClock
{
public:
    // The thread woke at `now` (seconds).
    void woke(double now)
    {
        if (m_count == 0u)
        {
            m_first = m_time = now;
            m_count = 1u;
            return;
        }
        if (period == 0.0)
        {
            // A first idea of the period: the middle one of 31 waits.
            m_waits[m_count - 1u] = now - m_time;
            m_time = now;
            if (++m_count > m_waits.size())
            {
                std::nth_element(m_waits.begin(), m_waits.begin() + m_waits.size() / 2u, m_waits.end());
                period = m_waits[m_waits.size() / 2u];
                m_first = now;
                m_refreshes = 0u;
            }
            return;
        }
        // A wake is late, hardly ever early: half a refresh past one belongs to that one.
        const double refreshes = std::floor((now - m_time) / period + 0.15);
        if (refreshes < 1.0)
            return;
        const double error = now - (m_time + refreshes * period);
        if (refreshes > 120.0)
        {
            *this = RefreshClock{}; // asleep for seconds: start over
            return;
        }
        m_time += refreshes * period + error * (error < 0.0 ? 0.5 : 0.02);
        m_refreshes += static_cast<uint64_t>(refreshes);
        if (!settled)
        {
            // The place first; the long measure of the period starts from a good one.
            period += error / refreshes * 0.01;
            if (m_refreshes >= 120u)
            {
                settled = true;
                m_first = m_time;
                m_refreshes = 0u;
            }
        }
        else if (m_refreshes >= 120u)
            period = (m_time - m_first) / static_cast<double>(m_refreshes);
    }

    [[nodiscard]] double last() const { return m_time; }
    double period = 0.0;  // seconds, 0 while unknown
    bool settled = false; // good enough to steer by

private:
    double m_first = 0.0, m_time = 0.0;
    std::array<double, 31> m_waits{};
    uint64_t m_count = 0u, m_refreshes = 0u;
};
