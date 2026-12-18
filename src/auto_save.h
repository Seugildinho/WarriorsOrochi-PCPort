#pragma once
class PS2Runtime;

// Autosave (OROCHI_AUTOSAVE=1, set by the setup screen): the end-of-battle
// "Save game data?" is answered by the port, so the game's own save runs
// without the player. Only that flow is touched: any other message, such as a
// full card or an offer to format, stops it and waits for the player.
// OROCHI_AUTOSAVE=all also answers the pause menu's interim save (for testing).
bool installOrochiAutoSave(PS2Runtime &runtime);

// Saves of the other version: the USA and European games write the same save
// (same files and format, no serial inside), only in folders named after their
// serial (BASLUS-21662 / BESLES-54875). When the card has the other version's
// save and none of its own, it is copied under this build's name, once; the
// original stays untouched. OROCHI_IMPORT_SAVE=0 turns it off.
void orochiImportOtherRegionSave();
