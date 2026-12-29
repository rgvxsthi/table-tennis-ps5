/**
 * host_menu.h - the settings of this port, in a small menu over the game
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game, which goes on running behind it. R3 with the directional pad to the left opens it and closes
 * it; B closes it too. Up and down choose a line, left and right change its value at once. Only the player who has opened it
 * can do that; another one, who may be in the middle of a rally, can only close it with R3 and left.
 * src/platform/opengl/gl_overlay.cpp draws it, so there is none on Apple's systems.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "platform/host_settings.h"
#include "platform/platform.h"
#include "xam/input.h"

#if TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5

#ifdef __cplusplus
extern "C" {
#endif

/**
 * For each state of a controller before the game gets it. The menu takes its buttons from there. While it is open the game
 * gets nothing, and after that no button that is still held down.
 */
void hostMenu_FilterPad(uint32_t user, XINPUT_GAMEPAD* pad);

typedef struct hostMenuLine {
    const char* m_pName;
    const char* m_pValue;
    int         m_step, m_stepCount;    /* of a slider, from 0 to m_stepCount; no slider if that is 0 */
    bool        m_isChosen;
} hostMenuLine;

/** What is to be drawn now, and how many lines. 0: the menu is closed. Any thread. */
int  hostMenu_GetLines(hostMenuLine lines[HOST_SETTING_COUNT]);

/**
 * Once for each picture: whether to say how the menu is opened. From when the game first asks for a controller until some seconds
 * after the first button, or until the menu has been opened.
 */
bool hostMenu_ShowsHint(void);

#ifdef __cplusplus
}
#endif

#else

static inline void hostMenu_FilterPad(uint32_t user, XINPUT_GAMEPAD* pad) {
    (void)user;
    (void)pad;
}

#endif
