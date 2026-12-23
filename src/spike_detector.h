#pragma once
// Detector de textura esticada (defeito relatado nos ataques): num grupo de
// triangulos seguidos com a mesma textura, um deles com a borda muito maior que
// a dos vizinhos e maior que a tela. Um modelo ou rastro tem triangulos
// pequenos e parecidos; o chao perto da camera tem todos grandes, entao nao conta.
// Tamanho na tela nao basta: um pedaco de chao ou folha encostado na camera fica
// enorme sem defeito nenhum (foram as 6 gravacoes do teste de 22/12). Por isso a
// borda tambem e medida no mundo (tela x distancia, a distancia vem do Q do
// vertice): de perto ou de longe, um triangulo normal tem o tamanho dos vizinhos.
// Poeira quase transparente nao conta, nem o que esta fora da tela: ninguem ve.
//
// Fed by the port's GS backend (src/pcsx2_runtime.cpp), only while captures are
// on (OROCHI_SPIKES=1 with OROCHI_GIF_HISTORY). tools/find_spikes.py applies the same rule to a capture.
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
    static constexpr float kTimesWorld = 6.0f;         // the same in the world: models and ground
    static constexpr float kTimesWorldFlat = 25.0f;    // and particles (facing the camera, any size)
    static constexpr float kWidth = 512.0f, kHeight = 448.0f; // the game's largest picture
    static constexpr float kFocal = 600.0f;            // pixels; only ratios matter, so roughly

    struct Point { float x, y, q = 1.0f; };
    struct Spike
    {
        uint32_t texture = 0u, target = 0u, primitive = 0u, triangles = 0u, spikes = 0u;
        float median = 0.0f, edge = 0.0f;
        std::array<Point, 3> points{};
    };

    // One triangle, in pixels of its target, with each vertex's Q (1/distance; 1 when
    // it has none). flat: the three vertices at one depth. visible: it changes the
    // picture enough to be seen. True when the group it closes (the previous one)
    // had a spike, described in `found`.
    bool add(uint32_t texture, uint32_t target, uint32_t primitive, const std::array<Point, 3> &points, bool flat,
             bool visible, Spike &found)
    {
        const bool closed = (texture != m_texture || target != m_target || primitive != m_primitive) && finish(found);
        m_texture = texture;
        m_target = target;
        m_primitive = primitive;
        float edge = 0.0f, world = 0.0f;
        bool behind = false; // a vertex behind the camera turns the triangle inside out
        std::array<std::array<float, 3>, 3> place{};
        for (size_t i = 0; i < 3u; ++i)
        {
            behind |= !(points[i].q > 0.0f);
            const float distance = 1.0f / std::max(std::fabs(points[i].q), 1e-12f);
            place[i] = {(points[i].x - 256.0f) * distance / kFocal, (points[i].y - 112.0f) * 2.0f * distance / kFocal, distance};
        }
        for (size_t i = 0; i < 3u; ++i)
        {
            const size_t j = (i + 1u) % 3u;
            edge = std::max(edge, std::max(std::fabs(points[i].x - points[j].x), std::fabs(points[i].y - points[j].y)));
            world = std::max(world, std::hypot(place[i][0] - place[j][0], place[i][1] - place[j][1], place[i][2] - place[j][2]));
        }
        ++m_count;
        const auto [left, right] = std::minmax({points[0].x, points[1].x, points[2].x});
        const auto [top, bottom] = std::minmax({points[0].y, points[1].y, points[2].y});
        const bool onScreen = right > 0.0f && left < kWidth && bottom > 0.0f && top < kHeight;
        if (edge >= kMinimumEdge && visible && onScreen)
        {
            ++m_long;
            // The worst one: behind the camera first, then by its size in the world.
            const float badness = behind ? kBehind : world / (flat ? kTimesWorldFlat : kTimesWorld);
            if (badness > m_badness)
            {
                m_badness = badness;
                m_longest = edge;
                m_points = points;
            }
        }
        m_edges[m_stored % m_edges.size()] = edge; // the last 256 give the medians
        m_worlds[m_stored % m_worlds.size()] = world;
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
            const float median = std::max(middle(m_edges, stored), 1.0f);
            if (m_longest > median * kTimesMedian && (m_badness >= kBehind || m_badness > middle(m_worlds, stored)))
            {
                spike = true;
                found = {m_texture, m_target, m_primitive, count, spikes, median, m_longest, m_points};
            }
        }
        m_count = m_long = 0u;
        m_stored = 0u;
        m_longest = m_badness = 0.0f;
        return spike;
    }

private:
    static constexpr float kBehind = 1e30f;

    static float middle(std::array<float, 256> values, size_t count)
    {
        std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(count / 2u),
                         values.begin() + static_cast<std::ptrdiff_t>(count));
        return values[count / 2u];
    }

    std::array<float, 256> m_edges{}, m_worlds{};
    std::array<Point, 3> m_points{};
    size_t m_stored = 0u;
    uint32_t m_texture = 0u, m_target = 0u, m_primitive = 0u, m_count = 0u, m_long = 0u;
    float m_longest = 0.0f, m_badness = 0.0f;
};
