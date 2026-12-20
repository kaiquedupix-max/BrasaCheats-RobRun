#ifndef RR_MENU_SOUND_H
#define RR_MENU_SOUND_H

/* Synthesized UI feedback sounds (hover tick and activation click). The WAV
 * data is generated in memory and played asynchronously through winmm, so no
 * external files are required. */

enum BR_MenuSoundKind {
    BR_MENU_SOUND_HOVER = 0,
    BR_MENU_SOUND_CLICK = 1,
    BR_MENU_SOUND_COUNT = 2
};

void br_menu_sound_play(int kind);
void br_menu_sound_set_enabled(bool enabled);
bool br_menu_sound_enabled();

#endif
