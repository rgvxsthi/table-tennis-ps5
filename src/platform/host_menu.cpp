/**
 * host_menu.cpp - the settings of this port, in a small menu over the game
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. See platform/host_menu.h.
 */
#include "platform/platform.h"

#if TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5

#include "platform/host_menu.h"

#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <iterator>
#include <string>
#include <utility>

#include "platform/app_files.hpp"
#include "platform/host_input.h"

namespace {

struct Line {
    hostSetting m_setting;
    bool        m_isShown;      // false: nothing has been built yet that asks for it on this platform
    const char* m_pName;
    const char* m_pValues[5];   // as many as hostSettings_GetValueCount
    const char* m_pFile = nullptr;  // in the folder of the converted files: the line is only there with it
    bool        m_isSlider = false; // it ends at both sides
};
constexpr bool kIsPs5 = TT_PLATFORM_PS5;     // only its controllers have been done
/** From top to bottom. */
constexpr Line kLines[] = {
    {HOST_SETTING_RESOLUTION, true, "Resolution", {"720p", "1080p", "1440p", "4K"}},
    {HOST_SETTING_ANTI_ALIASING, true, "Edge smoothing", {"Off", "Fast", "Fine"}},
    {HOST_SETTING_SHARPENING, true, "Sharpness", {"Off", "Low", "High"}},
    {HOST_SETTING_UPSCALER, true, "Upscaling", {"Smooth", "Sharp (FSR)"}},
    {HOST_SETTING_HD_TEXTURES, true, "HD textures", {"Off", "On"}, "/hd/index.bin"},
    {HOST_SETTING_HD_MOVIES, true, "HD videos", {"Off", "On"}, "/hd/movies/mainmenu_movie_0_w.mp4"},
    {HOST_SETTING_MOTION_BLUR, true, "Motion blur", {"Off", "On"}},
    {HOST_SETTING_VIBRATION, kIsPs5, "Vibration", {"Off", "Original", "Fine"}},
    {HOST_SETTING_LIGHT_BAR, kIsPs5, "Light bar", {"Off", "On"}},
    {HOST_SETTING_PAD_SPEAKER, kIsPs5, "Controller speaker", {"Off", "Low", "Medium", "High", "Max"}, nullptr, true},
    {HOST_SETTING_SHOW_SPEED, true, "Show FPS", {"Off", "On"}},
};
constexpr int kLineCount = static_cast<int>(std::size(kLines));

// Beside the bits of XINPUT_GAMEPAD::wButtons
constexpr uint32_t kLeftTrigger = 0x10000;
constexpr uint32_t kRightTrigger = 0x20000;

struct Player {
    uint32_t m_down;    // at the last call
    uint32_t m_held;    // since the menu was closed: the game does not get these
};
Player s_players[kHostPadCount];
uint32_t s_owner;       // the user who has opened the menu

// The thread that draws reads them.
std::atomic<bool> s_isOpen;
std::atomic<int> s_chosen;
std::atomic<bool> s_isMissing[kLineCount];     // its file, when the menu was opened
std::atomic<bool> s_isRead;         // the game has asked for a controller. It does not while it shows the logos.
std::atomic<bool> s_hasButton;      // somebody has pressed one since the start

uint32_t GetDown(const XINPUT_GAMEPAD& pad) {
    constexpr uint8_t kThreshold = 0x20;
    return pad.wButtons | (pad.bLeftTrigger >= kThreshold ? kLeftTrigger : 0) |
           (pad.bRightTrigger >= kThreshold ? kRightTrigger : 0);
}

bool IsShown(int line) { return kLines[line].m_isShown && !s_isMissing[line]; }

void LookForFiles() {
    for (int i = 0; i < kLineCount; ++i) {
        if (kLines[i].m_pFile != nullptr) {
            const std::string path = std::string(appFiles_GetConvertedFolder()) + kLines[i].m_pFile;
            const int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
            s_isMissing[i] = file < 0;
            if (file >= 0) {
                close(file);
            }
        }
    }
}

/** step: -1 or 1. The last line is followed by the first one. */
void Choose(int step) {
    int line = s_chosen;
    do {
        line = (line + step + kLineCount) % kLineCount;
    } while (!IsShown(line));
    s_chosen = line;
}

void Change(int step) {
    const hostSetting setting = kLines[s_chosen].m_setting;
    const int count = hostSettings_GetValueCount(setting);
    const int value = hostSettings_Get(setting) + step;
    if (!kLines[s_chosen].m_isSlider || (value >= 0 && value < count)) {
        hostSettings_Set(setting, (value + count) % count);
    }
}

void UseButtons(uint32_t pressed) {
    if ((pressed & XINPUT_GAMEPAD_DPAD_UP) != 0) {
        Choose(-1);
    } else if ((pressed & XINPUT_GAMEPAD_DPAD_DOWN) != 0) {
        Choose(1);
    } else if ((pressed & XINPUT_GAMEPAD_DPAD_LEFT) != 0) {
        Change(-1);
    } else if ((pressed & XINPUT_GAMEPAD_DPAD_RIGHT) != 0) {
        Change(1);
    }
}

}  // namespace

void hostMenu_FilterPad(uint32_t user, XINPUT_GAMEPAD* pad) {
    s_isRead = true;
    Player& player = s_players[user];
    const uint32_t down = GetDown(*pad);
    const uint32_t pressed = down & ~std::exchange(player.m_down, down);
    if (pressed != 0) {
        s_hasButton = true;
    }
    const bool isSwitch = (down & XINPUT_GAMEPAD_RIGHT_THUMB) != 0 && (pressed & XINPUT_GAMEPAD_DPAD_LEFT) != 0;
    if (!s_isOpen) {
        if (isSwitch) {
            LookForFiles();
            if (!IsShown(s_chosen)) {
                Choose(1);
            }
            s_isOpen = true;
            s_owner = user;
        }
    } else if (isSwitch || (user == s_owner && (pressed & XINPUT_GAMEPAD_B) != 0)) {
        s_isOpen = false;
        for (Player& other : s_players) {
            other.m_held = ~0u;     // whatever is down when the game asks for his controller
        }
    } else if (user == s_owner) {
        UseButtons(pressed);
    }
    if (s_isOpen) {
        *pad = {};
        return;
    }
    player.m_held &= down;
    pad->wButtons = static_cast<uint16_t>(pad->wButtons & ~player.m_held);
    if ((player.m_held & kLeftTrigger) != 0) {
        pad->bLeftTrigger = 0;
    }
    if ((player.m_held & kRightTrigger) != 0) {
        pad->bRightTrigger = 0;
    }
}

int hostMenu_GetLines(hostMenuLine lines[HOST_SETTING_COUNT]) {
    int count = 0;
    for (int i = 0; s_isOpen && i < kLineCount; ++i) {
        const Line& line = kLines[i];
        if (IsShown(i)) {
            const int value = hostSettings_Get(line.m_setting);
            const int stepCount = line.m_isSlider ? hostSettings_GetValueCount(line.m_setting) - 1 : 0;
            lines[count++] = {line.m_pName, line.m_pValues[value], value, stepCount, i == s_chosen};
        }
    }
    return count;
}

bool hostMenu_ShowsHint() {
    static int s_picturesLeft = 600;
    if (s_isOpen) {
        s_picturesLeft = 0;
    } else if (s_hasButton && s_picturesLeft > 0) {
        --s_picturesLeft;
    }
    return s_isRead && s_picturesLeft > 0;
}

#endif
