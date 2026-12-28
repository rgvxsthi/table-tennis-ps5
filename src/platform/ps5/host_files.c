/**
 * host_files.c - where the files of the game are on the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The files of the disc and the converted ones are too big for the app itself. They are in
 * the folder "tabletennis" of the internal drive (/data) or of a USB drive:
 *
 *     tabletennis/game         files of the disc: the sound banks and the movies
 *     tabletennis/converted    the converted archives
 *
 * host_installer.cpp looks for them, and makes them out of the player's copy of the game if there are none.
 * Saved games, the cache and the log are always on the internal drive, in /data/tabletennis.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include "platform/host_files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "game_folder.h"
#include "sce.h"

#define INTERNAL_FOLDER "/data/tabletennis"

static char s_game[256];
static char s_converted[256];

void ps5_Notify(const char* text)
{
    static struct { char m_unknown[45]; char m_text[3075]; } request;
    memset(&request, 0, sizeof(request));
    snprintf(request.m_text, sizeof(request.m_text), "%s", text);
    sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
}

/** Before everything else, so that the log has it all. */
__attribute__((constructor)) static void OpenLog(void)
{
    mkdir(INTERNAL_FOLDER, 0777);
    unlink(INTERNAL_FOLDER "/log.txt");
    if (freopen(INTERNAL_FOLDER "/log.txt", "a", stdout) != NULL) {
        setvbuf(stdout, NULL, _IOLBF, 0);
    }
    if (freopen(INTERNAL_FOLDER "/log.txt", "a", stderr) != NULL) {
        setvbuf(stderr, NULL, _IOLBF, 0);
    }
}

void ps5_SetPlace(const char* folder)
{
    snprintf(s_game, sizeof(s_game), "%s/game", folder);
    snprintf(s_converted, sizeof(s_converted), "%s/converted/assets", folder);
}

const char* hostFiles_GetGameFolder(void) { return s_game; }
const char* ps5_GetConvertedFolder(void) { return s_converted; }
const char* hostFiles_GetCacheFolder(void) { return INTERNAL_FOLDER "/cache"; }
const char* hostFiles_GetSavedDataFolder(void) { return INTERNAL_FOLDER "/saved"; }
bool hostFiles_HasArchives(void) { return true; }

const char* hostFiles_GetProgramName(const char* name)
{
    (void)name;
    return "A:\\default.xex";           /* as the console names it, see sysParam::GetArguments */
}

#endif
