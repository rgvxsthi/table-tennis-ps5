/**
 * game_folder.h - what host_files.c has for the other files here
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The folder "tabletennis" that has the game. */
void ps5_SetPlace(const char* folder);
const char* ps5_GetConvertedFolder(void);
/** Bytes on the drive with this folder, -1 if the console does not tell. */
int64_t ps5_GetFreeSpace(const char* folder);
/** A message in the corner of the screen. */
void ps5_Notify(const char* text);

#ifdef __cplusplus
}
#endif
