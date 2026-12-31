/**
 * host_events.hpp — moments of a match and of the menus that the player's controller can play
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game, and only for the controller of the PlayStation 5: src/platform/ps5/pad_game.cpp. Elsewhere the
 * functions do nothing.
 */
#pragma once

#include "platform/platform.h"

#include <cstdint>

struct pongMessage;
namespace rage {
struct audBankEntry;
struct xaudVoice;
}

#if TT_PLATFORM_PS5
/** Just before the sound of the hit starts. player: slot in the match, 0 or 1; speed: of the ball after it, in metres per second */
void hostEvents_BallMetPaddle(int player, float speed, const rage::audBankEntry* sound);
/** Each message of the game, before the game's own sounds react to it. */
void hostEvents_GameMessage(const pongMessage& message);
/** A sound of the menus or of the HUD, by its name with the bank: "HUD:MENU_SCROLL". Also when the game leaves it out for music. */
void hostEvents_FlatSound(const char* name);
/**
 * For a sound that starts: the voice of a controller and how loud it is there, or null if no controller plays it.
 * instead: null, or for a sound that only a controller may play, a silent voice for its other outputs
 */
rage::xaudVoice* hostEvents_TakeControllerVoice(int32_t bank, int32_t sound, float* volume, rage::xaudVoice** instead);
#else
inline void hostEvents_BallMetPaddle(int, float, const rage::audBankEntry*) {}
inline void hostEvents_GameMessage(const pongMessage&) {}
inline void hostEvents_FlatSound(const char*) {}
inline rage::xaudVoice* hostEvents_TakeControllerVoice(int32_t, int32_t, float*, rage::xaudVoice**) { return nullptr; }
#endif
