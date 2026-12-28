/**
 * host_input.cpp - the controllers of the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include "platform/host_input.h"
#include "platform/host_renderer.hpp"
#include "../button_script.hpp"

#include <cstdio>
#include <mutex>

#include "sce.h"

static_assert(static_cast<int>(kSceUserCount) == static_cast<int>(kHostPadCount), "one controller for each user");

namespace {

struct Pad {
    int32_t m_user = -1;
    int32_t m_handle = -1;
};

std::mutex s_mutex;
Pad s_pads[kHostPadCount];

/** The user who started the app is the first player. Others can sign in to the console later. */
void UpdatePads() {
    static bool s_isReady = false;
    static int32_t s_firstUser = -1;
    static uint32_t s_callCount = 0;
    if (!s_isReady) {
        s_isReady = true;
        sceUserServiceInitialize(nullptr);
        const int32_t result = scePadInit();
        if (result < 0 || sceUserServiceGetInitialUser(&s_firstUser) != 0) {
            std::fprintf(stderr, "[INPUT] no controllers: %x\n", static_cast<unsigned>(result));
        }
    }
    constexpr uint32_t kCallsBetween = 256;     // about a second
    if (s_callCount++ % kCallsBetween != 0) {
        return;
    }
    int32_t users[kSceUserCount] = { -1, -1, -1, -1 };
    if (sceUserServiceGetLoginUserIdList(users) != 0) {
        users[0] = s_firstUser;
    }
    for (int i = 1; i < kSceUserCount; ++i) {
        if (users[i] == s_firstUser) {
            users[i] = users[0];
            users[0] = s_firstUser;
        }
    }
    for (int i = 0; i < kHostPadCount; ++i) {
        Pad& pad = s_pads[i];
        if (pad.m_user != users[i]) {
            if (pad.m_handle >= 0) {
                scePadClose(pad.m_handle);
            }
            pad.m_user = users[i];
            pad.m_handle = -1;
        }
        if (pad.m_user != -1 && pad.m_handle < 0) {
            pad.m_handle = scePadOpen(pad.m_user, 0, 0, nullptr);
        }
    }
}

/** 0 to 255 becomes -32768 to 32767. */
int16_t GetAxis(uint8_t value) {
    return static_cast<int16_t>(value * 257 - 32768);
}

}  // namespace

bool hostInput_GetPad(uint32_t user, XINPUT_GAMEPAD* pad) {
    static const struct { uint32_t m_button; uint16_t m_mask; } kButtons[] = {
        { kScePadUp,       XINPUT_GAMEPAD_DPAD_UP },
        { kScePadDown,     XINPUT_GAMEPAD_DPAD_DOWN },
        { kScePadLeft,     XINPUT_GAMEPAD_DPAD_LEFT },
        { kScePadRight,    XINPUT_GAMEPAD_DPAD_RIGHT },
        { kScePadOptions,  XINPUT_GAMEPAD_START },
        { kScePadTouchPad, XINPUT_GAMEPAD_BACK },
        { kScePadL3,       XINPUT_GAMEPAD_LEFT_THUMB },
        { kScePadR3,       XINPUT_GAMEPAD_RIGHT_THUMB },
        { kScePadL1,       XINPUT_GAMEPAD_LEFT_SHOULDER },
        { kScePadR1,       XINPUT_GAMEPAD_RIGHT_SHOULDER },
        { kScePadCross,    XINPUT_GAMEPAD_A },
        { kScePadCircle,   XINPUT_GAMEPAD_B },
        { kScePadSquare,   XINPUT_GAMEPAD_X },
        { kScePadTriangle, XINPUT_GAMEPAD_Y },
    };
    *pad = {};
    if (buttonScript_IsUsed()) {
        return user == 0 && buttonScript_Read(hostRenderer_GetPictureNumber(), *pad);
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    UpdatePads();
    ScePadState state = {};
    if (user >= kHostPadCount || s_pads[user].m_handle < 0 || scePadReadState(s_pads[user].m_handle, &state) != 0 ||
        !state.m_isConnected) {
        return false;
    }
    if ((state.m_buttons & static_cast<uint32_t>(kScePadIntercepted)) != 0) {
        return true;        // connected, but nothing is held down
    }
    for (const auto& button : kButtons) {
        if ((state.m_buttons & button.m_button) != 0) {
            pad->wButtons |= button.m_mask;
        }
    }
    pad->bLeftTrigger = state.m_leftTrigger;
    pad->bRightTrigger = state.m_rightTrigger;
    pad->sThumbLX = GetAxis(state.m_leftX);
    pad->sThumbLY = GetAxis(static_cast<uint8_t>(255 - state.m_leftY));
    pad->sThumbRX = GetAxis(state.m_rightX);
    pad->sThumbRY = GetAxis(static_cast<uint8_t>(255 - state.m_rightY));
    return true;
}

bool hostInput_SetRumble(uint32_t user, uint16_t lowFrequency, uint16_t highFrequency) {
    std::lock_guard<std::mutex> lock(s_mutex);
    if (user >= kHostPadCount || s_pads[user].m_handle < 0) {
        return false;
    }
    const ScePadVibration vibration = { static_cast<uint8_t>(lowFrequency >> 8), static_cast<uint8_t>(highFrequency >> 8) };
    scePadSetVibration(s_pads[user].m_handle, &vibration);
    return true;
}

#endif
