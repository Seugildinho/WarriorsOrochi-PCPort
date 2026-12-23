#pragma once
struct IDXGISwapChain1;
// Called on the GS thread after each frame is handed to the screen: keeps the game in
// step with it (display_pacer.h). OROCHI_PACING=0 leaves the game on its own clock;
// OROCHI_PACING_LOG=1 prints every 5 s how many refreshes repeated or lost a frame.
bool orochiPacingEnabled();
void orochiFramePresented(IDXGISwapChain1 *swapChain, double gamePeriod);
// Whether the screen in use runs at the game's rate (or a multiple), so they are kept in step.
bool orochiScreenInStep();
