/**
 * host_settings.cpp - what the player can choose about this port
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. See platform/host_settings.h. Each line of the file has a name and a number;
 * names that are not known and lines that cannot be read are left out.
 */
#include "platform/platform.h"

#if !TT_PLATFORM_XBOX360

#include "platform/host_settings.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "platform/host_files.h"
#include "xam/content_drives.h"

namespace {

struct Setting {
    const char* m_pName;
    int         m_valueCount;
    int         m_usual;
};
constexpr Setting kSettings[HOST_SETTING_COUNT] = {
    {"motion_blur", 2, TT_PLATFORM_PS5 ? 0 : 1},     // with fewer than 60 pictures a second it leaves long trails
    {"resolution", 4, 0},
    {"anti_aliasing", 3, 0},
    {"sharpening", 3, 0},
    {"upscaler", 2, 0},
    {"hd_textures", 2, 0},
    {"hd_movies", 2, 0},
    {"vibration", 3, TT_PLATFORM_PS5 ? 2 : 1},
    {"light_bar", 2, 1},
    {"pad_speaker", 4, 2},
    {"show_speed", 2, 0},
    {"merge_draws", 4, 1},
    {"fast_clears", 3, TT_PLATFORM_PS5 ? 1 : 0},     // what they save was only measured there
    {"few_constants", 3, 1},
};

std::atomic<int> s_values[HOST_SETTING_COUNT];
std::once_flag s_wasRead;
std::mutex s_mutex;

std::string GetPath() {
    return std::string(hostFiles_GetSavedDataFolder()) + "/port_settings.txt";
}

int Limit(int setting, int value) {
    return std::clamp(value, 0, kSettings[setting].m_valueCount - 1);
}

void Read() {
    for (int i = 0; i < HOST_SETTING_COUNT; ++i) {
        s_values[i] = kSettings[i].m_usual;
    }
    std::FILE* const pFile = std::fopen(GetPath().c_str(), "r");
    if (pFile == nullptr) {
        return;
    }
    char line[128];
    while (std::fgets(line, sizeof(line), pFile) != nullptr) {
        char name[64];
        int value;
        const bool isSetting = std::sscanf(line, "%63s %d", name, &value) == 2;
        for (int i = 0; isSetting && i < HOST_SETTING_COUNT; ++i) {
            if (std::strcmp(name, kSettings[i].m_pName) == 0) {
                s_values[i] = Limit(i, value);
            }
        }
    }
    std::fclose(pFile);
}

/** Writes a new file first, so that a crash cannot destroy the old one. */
bool Write() {
    Content_MakeFolders(hostFiles_GetSavedDataFolder());
    const std::string newPath = GetPath() + ".new";
    std::FILE* const pFile = std::fopen(newPath.c_str(), "w");
    if (pFile == nullptr) {
        return false;
    }
    for (int i = 0; i < HOST_SETTING_COUNT; ++i) {
        std::fprintf(pFile, "%s %d\n", kSettings[i].m_pName, s_values[i].load());
    }
    const bool isWritten = std::ferror(pFile) == 0;
    return std::fclose(pFile) == 0 && isWritten && std::rename(newPath.c_str(), GetPath().c_str()) == 0;
}

}  // namespace

int hostSettings_Get(hostSetting setting) {
    std::call_once(s_wasRead, Read);
    return s_values[setting];
}

void hostSettings_Set(hostSetting setting, int value) {
    std::call_once(s_wasRead, Read);
    const std::lock_guard<std::mutex> lock(s_mutex);
    s_values[setting] = Limit(setting, value);
    if (!Write()) {
        std::fprintf(stderr, "[host] the settings cannot be written to %s\n", GetPath().c_str());
    }
}

int hostSettings_GetValueCount(hostSetting setting) {
    return kSettings[setting].m_valueCount;
}

#endif
