/**
 * host_installer.cpp - the installer of the console, to try it on this platform
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. Usually TT_GAME_PATH names the folder with the files of the disc, and nothing happens here.
 * TT_INSTALLER=FOLDER takes the folders "data" and "usb0" to "usb7" in it for the drives of a console. The first has to
 * be there.
 */
#include "platform/platform.h"

#if TT_PLATFORM_DESKTOP

#include "platform/host_installer.h"

#include <cstdlib>
#include <string>

#include <sys/statvfs.h>
#include <unistd.h>

#include "../installer_run.hpp"

void hostInstaller_Run(void) {
    const char* const pRoot = std::getenv("TT_INSTALLER");
    if (pRoot == nullptr) {
        return;
    }
    const std::string root = pRoot;
    InstallerSystem system;
    system.m_drives.push_back({root + "/data", "Console"});
    for (int i = 0; i < 8; ++i) {
        system.m_drives.push_back({root + "/usb" + std::to_string(i), "USB drive " + std::to_string(i + 1)});
    }
    system.m_isConnected = [](const std::string& folder) { return access(folder.c_str(), F_OK) == 0; };
    system.m_getFreeSpace = [](const std::string& folder) -> int64_t {
        struct statvfs status;
        return statvfs(folder.c_str(), &status) == 0 ? static_cast<int64_t>(status.f_bavail * status.f_frsize) : -1;
    };
    system.m_choicePath = root + "/data/tabletennis/place.txt";
    system.m_pAccept = "A";
    system.m_pBack = "B";
    system.m_threads = 2;
    std::string place = installer_FindInstalled(system);
    if (place.empty()) {
        place = installer_ShowPages(system);
    }
    if (place.empty()) {
        std::exit(2);
    }
    setenv("TT_GAME_PATH", (place + "/game").c_str(), 1);
    setenv("TT_CONVERTED_PATH", (place + "/converted/assets").c_str(), 1);
}

#endif  // TT_PLATFORM_DESKTOP
