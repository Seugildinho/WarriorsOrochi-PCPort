#pragma once
// Detector de textura esticada (defeito relatado nos ataques): num grupo de
// triangulos seguidos com a mesma textura, um deles com a borda muito maior que
// a dos vizinhos e maior que a tela. Um modelo ou rastro tem triangulos
// pequenos e parecidos; o chao perto da camera tem todos grandes, entao nao conta.
//
// Fed by the port's GS backend (src/pcsx2_runtime.cpp), only while captures are
// on (OROCHI_GIF_HISTORY). tools/find_spikes.py applies the same rule to a capture.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

class SpikeDetector
{
public:
    static constexpr uint32_t kMinimumTriangles = 8u;  // a group worth judging
    static constexpr float kMinimumEdge = 700.0f;      // pixels: longer than the screen
    static constexpr float kTimesMedian = 25.0f;       // against the group's median edge

    struct Point { float x, y; };
    struct Spike
    {
        uint32_t texture = 0u, target = 0u, primitive = 0u, triangles = 0u, spikes = 0u;
        float median = 0.0f, edge = 0.0f;
        std::array<Point, 3> points{};
    };

    // One triangle, in pixels of its target. True when the group it closes
    // (the previous one) had a spike, described in `found`.
    bool add(uint32_t texture, uint32_t target, uint32_t primitive, const std::array<Point, 3> &points, Spike &found)
    {
        const bool closed = (texture != m_texture || target != m_target || primitive != m_primitive) && finish(found);
        m_texture = texture;
        m_target = target;
        m_primitive = primitive;
        float edge = 0.0f;
        for (int i = 0; i < 3; ++i)
        {
            const Point &a = points[static_cast<size_t>(i)], &b = points[static_cast<size_t>((i + 1) % 3)];
            edge = std::max(edge, std::max(std::fabs(a.x - b.x), std::fabs(a.y - b.y)));
        }
        ++m_count;
        if (edge >= kMinimumEdge)
        {
            ++m_long;
            if (edge > m_longest)
            {
                m_longest = edge;
                m_points = points;
            }
        }
        m_edges[m_stored % m_edges.size()] = edge; // the last 256 give the median
        ++m_stored;
        return closed;
    }

    // Judges and clears the current group.
    bool finish(Spike &found)
    {
        const uint32_t count = m_count, spikes = m_long;
        bool spike = false;
        if (spikes != 0u && count >= kMinimumTriangles && spikes * 4u <= count)
        {
            const size_t stored = std::min<size_t>(m_stored, m_edges.size());
            std::array<float, 256> edges = m_edges;
            std::nth_element(edges.begin(), edges.begin() + static_cast<std::ptrdiff_t>(stored / 2u),
                             edges.begin() + static_cast<std::ptrdiff_t>(stored));
            const float median = std::max(edges[stored / 2u], 1.0f);
            if (m_longest > median * kTimesMedian)
            {
                spike = true;
                found = {m_texture, m_target, m_primitive, count, spikes, median, m_longest, m_points};
            }
        }
        m_count = m_long = 0u;
        m_stored = 0u;
        m_longest = 0.0f;
        return spike;
    }

private:
    std::array<float, 256> m_edges{};
    std::array<Point, 3> m_points{};
    size_t m_stored = 0u;
    uint32_t m_texture = 0u, m_target = 0u, m_primitive = 0u, m_count = 0u, m_long = 0u;
    float m_longest = 0.0f;
};
