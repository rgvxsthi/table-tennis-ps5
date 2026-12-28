/**
 * app_files.cpp — where the converted files are on the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include "platform/app_files.hpp"

#include "game_folder.h"

const char* appFiles_GetConvertedFolder() { return ps5_GetConvertedFolder(); }
const char* appFiles_GetInstallFolder() { return ""; }
const char* appFiles_GetModsFolder() { return ""; }

#endif  // TT_PLATFORM_PS5
