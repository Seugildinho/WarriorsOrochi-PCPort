#pragma once
// Runtime choices for config/game_patches.json: tools/apply_game_patches.py
// rewrites the patched instructions in the generated code to read these.

namespace OrochiGamePatches
{
    // 16:9 (OROCHI_WIDESCREEN=1): wider horizontal FOV, enemies, names and
    // health bars drawn to the edges. Needs a 16:9 display (PCSX2 renderer).
    extern bool widescreen;
    // The game draws odd fields half a line lower for interlaced TVs; on a
    // progressive display that shakes the picture. On unless OROCHI_FIELD_OFFSET=1.
    extern bool fixedFieldOffset;
    // The final copy of each frame to the display: once, without the half-line ghost the
    // game adds in the menus against TV flicker, and without a step at the edges of its
    // 64-pixel strips. On unless OROCHI_TV_FILTER=1 (original).
    extern bool sharpFrameCopy;
    // European build only (config/europe/pal60_patches.json): undo the PAL adaptations
    // (video mode, 512 lines, frame counts x5/6, 50 Hz constants, 1.2 speed factor) so the
    // game runs at 60 Hz like the USA version. On unless OROCHI_50HZ=1 (original PAL timing).
    extern bool pal60;
    // An attack's "already hit" marks: 64 instead of 32, so two soldiers 32 bodies apart no
    // longer share one. Set by draw_distance.cpp when it adds soldier bodies; off = original.
    extern bool wideHitMarks;
    // Diagnostic builds (OROCHI_PATCH_MASK_BUILD=1 at generation): whether the pal60 patch at this
    // address is on. OROCHI_PAL60_RANGES="lo-hi,lo-hi" (hex, hi exclusive) keeps only those on;
    // unset = all on. Used by tools/bisect_pal60.py.
    bool enabledAt(unsigned address);
}
