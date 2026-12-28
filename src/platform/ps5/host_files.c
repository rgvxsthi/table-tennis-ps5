/**
 * host_files.c - where the files of the game are on the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The files of the disc and the converted ones are too big for the app itself. They are in
 * the folder "tabletennis" of the internal drive (/data) or of a USB drive:
 *
 *     tabletennis/game         the files of the disc: assets/assets.rpf and so on
 *     tabletennis/converted    what tools/assets/convert_archives makes of them
 *
 * Saved games, the cache and the log are always on the internal drive, in /data/tabletennis.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include "platform/host_files.h"
#include "platform/host_installer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "game_folder.h"
#include "sce.h"

#define INTERNAL_FOLDER "/data/tabletennis"

static const char* const kPlaces[] = {
    INTERNAL_FOLDER, "/mnt/usb0/tabletennis", "/mnt/usb1/tabletennis", "/mnt/usb2/tabletennis", "/mnt/usb3/tabletennis",
    "/mnt/ext0/tabletennis", "/mnt/ext1/tabletennis",
};

static char s_game[64];
static char s_converted[64];

/** A message in the corner of the screen. */
static void Notify(const char* text)
{
    static struct { char m_unknown[45]; char m_text[3075]; } request;
    memset(&request, 0, sizeof(request));
    snprintf(request.m_text, sizeof(request.m_text), "%s", text);
    sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
}

static bool HasGame(const char* place)
{
    char path[96];
    snprintf(path, sizeof(path), "%s/game/assets/assets.rpf", place);
    return access(path, F_OK) == 0;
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

/** There is no installer here; this finds the game before it starts. */
void hostInstaller_Run(void)
{
    for (size_t i = 0; i < sizeof(kPlaces) / sizeof(kPlaces[0]); ++i) {
        if (HasGame(kPlaces[i])) {
            snprintf(s_game, sizeof(s_game), "%s/game", kPlaces[i]);
            snprintf(s_converted, sizeof(s_converted), "%s/converted/assets", kPlaces[i]);
            fprintf(stderr, "[host] the game is in %s\n", kPlaces[i]);
            return;
        }
    }
    fprintf(stderr, "[host] there is no tabletennis/game/assets/assets.rpf in /data or on a USB drive\n");
    Notify("Table Tennis: the game's files are missing. Copy the folder \"tabletennis\" to /data or to a USB drive.");
    sceKernelUsleep(5000000);
    _Exit(2);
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
