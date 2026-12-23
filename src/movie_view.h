#pragma once

#include <cstdint>

// How the screen should show what the game is drawing now.
//
// The movies on the disc were made with square dots and know nothing of the game's
// widescreen patch, so shown like the rest at 16:9 everybody in them was wide:
//  - the opening and the logos fill the game's frame: 640x448, that is 10:7;
//  - the story scenes (640x360 in the USA, 640x408 in Europe) are 16:9 pictures with
//    black bars drawn above and below: without the bars they fill a 16:9 screen.
//
// Em portugues: videos na proporcao em que foram feitos; as cenas da historia sem as
// faixas pretas, ocupando a tela 16:9 inteira.
struct OrochiMovieView
{
    enum class Shape : uint8_t
    {
        Game,  // no movie: as chosen in the Setup
        Full,  // a movie as large as the frame
        Scene, // a 16:9 movie between bars
    };
    Shape shape = Shape::Game;
    int above = 0, below = 0; // lines of the frame to leave out
    int lines = 0;            // height of the frame

    // Width over height that the whole frame would have for the movie to come out as it
    // was made. PCSX2 takes this one: it applies the proportion before leaving lines out.
    [[nodiscard]] float frameRatio() const
    {
        if (shape == Shape::Full)
            return 10.0f / 7.0f;
        return lines > 0 ? 16.0f / 9.0f * static_cast<float>(lines - above - below) / static_cast<float>(lines) : 16.0f / 9.0f;
    }

    bool operator==(const OrochiMovieView &) const = default;
};

// Follows the movies, VBlank by VBlank.
class OrochiMovieWatch
{
public:
    // VBlanks a movie goes on after its last picture:
    // at 25 pictures a second one comes every 2 or 3, and the disc may be late;
    static constexpr uint64_t kLate = 30u;
    // once the game has closed it, the last picture leaves the screen after 3 or 4, and
    // the menu comes after some more of black;
    static constexpr uint64_t kClosed = 5u;
    // the first movie of all is the KOEI logo, and a still one (Dolby, 640x448 too)
    // stands about 200 between it and the next: it has to look like its neighbours.
    static constexpr uint64_t kBetweenLogos = 240u;

    // `picture`: the last one the game took, VBlank << 32 | closed << 31 | width << 16 |
    // height (0: none yet). `now`: this VBlank. `lines`: height of the game's frame.
    OrochiMovieView look(uint64_t picture, uint64_t now, int lines)
    {
        const uint64_t taken = picture >> 32u;
        const int height = static_cast<int>(picture & 0xFFFFu);
        if (height == 0 || lines <= 0)
            return {};
        if (taken != m_taken)
        {
            m_first = m_first && !m_leftScreen;
            m_taken = taken;
            m_lines = lines;
            m_leftScreen = false;
        }
        // The game sets the display up again when it is done with a movie (a line less
        // for some VBlanks). Closing it is not always seen: a last picture may come after.
        if (lines != m_lines && now > taken)
            m_leftScreen = true;
        const bool full = height > 408;
        const bool closed = ((picture >> 31u) & 1u) != 0u;
        const uint64_t hold = !closed && !m_leftScreen ? kLate : full && m_first && !closed ? kBetweenLogos : kClosed;
        if (now > taken && now - taken > hold)
            return {};
        if (full)
            return {OrochiMovieView::Shape::Full, 0, 0, lines};
        // Europe's 408-line scenes: the game shows 400 lines of them, always from line 24
        // (measured: the middle of the 448 lines at 60 Hz, too high in the 512 at 50 Hz).
        // The USA's have 360, in the middle.
        const int first = height == 408 ? 24 : (lines - height) / 2, last = height == 408 ? 424 : first + height;
        if (first < 0 || last > lines)
            return {OrochiMovieView::Shape::Scene, 0, 0, lines};
        return {OrochiMovieView::Shape::Scene, first, lines - last, lines};
    }

private:
    uint64_t m_taken = ~uint64_t{0};
    int m_lines = 0;
    bool m_leftScreen = false;
    bool m_first = true;
};
