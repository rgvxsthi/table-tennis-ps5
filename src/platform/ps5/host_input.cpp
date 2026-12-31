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
#include <cstdlib>
#include <mutex>

#include "host_pad.h"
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
    // Who is signed in keeps his place when somebody else signs out; the new ones get the free places, the first user first.
    int32_t places[kHostPadCount] = { -1, -1, -1, -1 };
    for (int32_t& user : users) {
        for (int i = 0; i < kHostPadCount && user != -1; ++i) {
            if (s_pads[i].m_user == user) {
                places[i] = user;
                user = -1;
            }
        }
    }
    for (const bool isFirst : { true, false }) {
        for (int32_t& user : users) {
            for (int i = 0; i < kHostPadCount && user != -1 && (user == s_firstUser) == isFirst; ++i) {
                if (places[i] == -1) {
                    places[i] = user;
                    user = -1;
                }
            }
        }
    }
    for (int i = 0; i < kHostPadCount; ++i) {
        Pad& pad = s_pads[i];
        if (pad.m_user != places[i]) {
            if (pad.m_handle >= 0) {
                hostPad_SetController(i, -1, -1);
                scePadClose(pad.m_handle);
            }
            pad.m_user = places[i];
            pad.m_handle = -1;
        }
        if (pad.m_user != -1 && pad.m_handle < 0) {
            pad.m_handle = scePadOpen(pad.m_user, 0, 0, nullptr);
            if (pad.m_handle >= 0) {
                hostPad_SetController(i, pad.m_user, pad.m_handle);
            }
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
        return buttonScript_Read(hostRenderer_GetPictureNumber(), *pad, user);
    }
    if (user == 0) {
        padGame_Update();
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    UpdatePads();
    ScePadState state = {};
    if (user >= kHostPadCount || s_pads[user].m_handle < 0) {
        return false;
    }
    const bool isConnected = scePadReadState(s_pads[user].m_handle, &state) == 0 && state.m_isConnected != 0;
    const bool isIntercepted = (state.m_buttons & static_cast<uint32_t>(kScePadIntercepted)) != 0;
    hostPad_SetInput(static_cast<int>(user), isConnected, isConnected && !isIntercepted);
    if (!isConnected) {
        return false;
    }
    if (isIntercepted) {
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
    constexpr int kHalfWay = 16384;
    if (pad->wButtons != 0 || std::abs(pad->sThumbLX) > kHalfWay || std::abs(pad->sThumbLY) > kHalfWay) {
        padGame_SetUsed(static_cast<int>(user));
    }
    return true;
}

bool hostInput_SetRumble(uint32_t user, uint16_t lowFrequency, uint16_t highFrequency) {
    std::lock_guard<std::mutex> lock(s_mutex);
    if (user >= kHostPadCount || s_pads[user].m_handle < 0) {
        return false;
    }
    hostPad_SetMotors(static_cast<int>(user), static_cast<uint8_t>(lowFrequency >> 8), static_cast<uint8_t>(highFrequency >> 8));
    return true;
}

#endif
