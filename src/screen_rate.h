#pragma once
#include <vector>

// Setup, "Monitor na tela cheia" (OROCHI_SCREEN_RATE=match): while the game covers the
// screen, the screen runs at the game's rate or a multiple of it. 60 frames on a 100 Hz
// screen last 20, 20 and 10 ms in turn, which is seen as unevenness; at 60 Hz every one
// lasts the same. The mode is temporary (CDS_FULLSCREEN): Windows' own setting is not
// touched, and it comes back when the game leaves full screen, is minimized or closes.

// The rate to use out of `rates`, or 0 when the current one already suits (or none does).
int orochiScreenRateFor(int current, const std::vector<int> &rates, int gameRate);
// Called on the window's thread now and then.
void orochiScreenRateTick(void *window, bool leaving);
