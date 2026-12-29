/**
 * host_installer.cpp - finds the game on the PlayStation 5, or lets the player install it
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. host_files.c says where the files are.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include "platform/host_installer.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <dirent.h>
#include <sys/stat.h>

#include "../installer_run.hpp"
#include "game_folder.h"
#include "sce.h"

namespace {

/** A message in the corner of the screen. */
void Notify(const char* text) {
    static struct { char m_unknown[45]; char m_text[3075]; } request;
    std::memset(&request, 0, sizeof(request));
    std::snprintf(request.m_text, sizeof(request.m_text), "%s", text);
    sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
}

/** The folders of the drives can be there without a drive: then they are empty and belong to the drive that holds them. */
bool IsConnected(const std::string& folder) {
    struct stat drive, parent;
    if (stat(folder.c_str(), &drive) != 0) {
        return false;
    }
    if (stat("/mnt", &parent) == 0 && drive.st_dev != parent.st_dev) {
        return true;
    }
    DIR* const directory = opendir(folder.c_str());
    bool hasFiles = false;
    if (directory != nullptr) {
        while (const dirent* const entry = readdir(directory)) {
            hasFiles = hasFiles || (std::strcmp(entry->d_name, ".") != 0 && std::strcmp(entry->d_name, "..") != 0);
        }
        closedir(directory);
    }
    return hasFiles;
}

}  // namespace

void hostInstaller_Run(void) {
    InstallerSystem system;
    system.m_drives.push_back({"/data", "Console"});
    for (int i = 0; i < 8; ++i) {
        const std::string number = std::to_string(i);
        system.m_drives.push_back({"/mnt/usb" + number, "USB drive " + number});
    }
    system.m_drives.push_back({"/mnt/ext0", "Extended storage 0"});
    system.m_drives.push_back({"/mnt/ext1", "Extended storage 1"});
    system.m_isConnected = IsConnected;
    system.m_getFreeSpace = [](const std::string& folder) { return ps5_GetFreeSpace(folder.c_str()); };
    system.m_choicePath = "/data/tabletennis/place.txt";
    system.m_pAccept = "Cross";
    system.m_pBack = "Circle";
    system.m_threads = 2;       // together some 450 MB; app_heap.c has 1 GB for everything
    std::string place = installer_FindInstalled(system);
    if (place.empty()) {
        std::fprintf(stderr, "[installer] there is no finished installation in tabletennis/game and tabletennis/converted\n");
        place = installer_ShowPages(system);
    }
    if (place.empty()) {
        Notify("Table Tennis is not installed yet. Start it again to install it from your own copy of the game.");
        std::_Exit(2);
    }
    std::fprintf(stderr, "[host] the game is in %s\n", place.c_str());
    ps5_SetPlace(place.c_str());
}

#endif  // TT_PLATFORM_PS5
