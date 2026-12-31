/**
 * host_pad.h — light bar, vibration and speaker of the controllers of the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. host_input.cpp opens the controllers, pad_game.cpp follows the game, and host_pad.cpp does the
 * calls in threads of its own, so that none of these functions waits for the console. `index` is below kHostPadCount.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** The program ends: all controllers become neutral. Any thread. */
void hostPad_Stop(void);

#ifdef __cplusplus
}

#include <cstdint>

#include "pad_logic.hpp"

/**
 * The controller of this place; -1 for none. The former one becomes neutral first, so call this before it is closed. This one
 * can wait for a call of the other thread, so only when something has changed.
 */
void hostPad_SetController(int index, int32_t user, int32_t handle);
/** isUsed: false while the console uses the controller for one of its own menus. */
void hostPad_SetInput(int index, bool isConnected, bool isUsed);
struct hostPadGame {
    padLogic::Color m_color;
    bool m_isPlaying;       // the person with this controller plays in this moment; only then it plays sounds and hits
    float m_heartPeriod;    // seconds between two beats of the heart, 0 for none
    bool m_hasRallyLight;
};
void hostPad_SetGame(int index, const hostPadGame& game);
void hostPad_SetMotors(int index, uint8_t low, uint8_t high);

/** Only felt with the fine vibration. speed: see padLogic::GetHitStrength */
void hostPad_Hit(int index, float speed);
/** Likewise, for the ball at the net or the edge of the table. */
void hostPad_Tick(int index);
/** Likewise, for a move in a menu. */
void hostPad_Tap(int index, padLogic::MenuMove move);
/** The sound of the heart starts now, and the beats go with it. Any thread. */
void hostPad_StartHeart(int index);
/** The light becomes white for a moment. */
void hostPad_Flash(int index);
/** For the speaker, one channel at 48000 Hz. Only one thread may call this. */
void hostPad_AddSound(int index, const float* samples, uint32_t count);

/** Once in each update of the game, in its main thread; see pad_game.cpp. */
void padGame_Update();
/** Somebody uses this controller now: a button or a stick. */
void padGame_SetUsed(int index);
#endif
