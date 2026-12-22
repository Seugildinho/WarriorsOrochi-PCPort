#pragma once
class PS2Runtime;
bool installOrochiGraphicsTrace(PS2Runtime &runtime);
// Frames the game itself has shown (sceGsPutDispEnv calls). VBlanks keep coming
// at 60 per second when the game misses one, so they do not show its frame rate.
unsigned orochiGameFrames();
