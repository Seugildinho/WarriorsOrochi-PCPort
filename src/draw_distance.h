#pragma once
class PS2Runtime;

// More characters drawn in full (OROCHI_CROWD=<count>, set by the Setup's
// "Soldados desenhados"): the game gives bodies only to the nearest 51 or
// fewer officers and soldiers, and has 45 bodies in all, so the others showed
// just a health bar. This raises the limit and adds bodies to each stage, as
// many as the memory the stage left free allows.
// Values up to the game's own maximum leave it unchanged.
bool installOrochiDrawDistance(PS2Runtime &runtime);
