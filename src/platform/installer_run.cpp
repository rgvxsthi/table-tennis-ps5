/**
 * installer_run.cpp — finds the installed game, or lets the player install it
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#include "platform/platform.h"

#if TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5

#include "installer_run.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "button_script.hpp"
#include "opengl/gl_installer_view.hpp"
#include "platform/host_input.h"
#include "platform/host_window.hpp"

namespace {

/** The keys that are down, one bit for each InstallerKey. TT_BUTTONS counts the pictures of the installer from 1. */
unsigned ReadKeys(uint32_t picture) {
    constexpr int kFarEnough = 16000;
    unsigned keys = 0;
    for (uint32_t user = 0; user < kHostPadCount; ++user) {
        XINPUT_GAMEPAD pad = {};
        if (buttonScript_IsUsed() ? user != 0 || !buttonScript_Read(picture, pad) : !hostInput_GetPad(user, &pad)) {
            continue;
        }
        const auto add = [&keys](InstallerKey key, bool isDown) { keys |= isDown ? 1u << static_cast<int>(key) : 0u; };
        add(InstallerKey::kUp, (pad.wButtons & XINPUT_GAMEPAD_DPAD_UP) != 0 || pad.sThumbLY > kFarEnough);
        add(InstallerKey::kDown, (pad.wButtons & XINPUT_GAMEPAD_DPAD_DOWN) != 0 || pad.sThumbLY < -kFarEnough);
        add(InstallerKey::kAccept, (pad.wButtons & XINPUT_GAMEPAD_A) != 0);
        add(InstallerKey::kBack, (pad.wButtons & XINPUT_GAMEPAD_B) != 0);
    }
    return keys;
}

}  // namespace

std::string installer_FindInstalled(const InstallerSystem& system) {
    std::vector<std::string> places = {installer_ReadChoice(system.m_choicePath).m_place};
    for (const InstallerDrive& drive : system.m_drives) {
        places.push_back(drive.m_folder + "/tabletennis");
    }
    for (const std::string& place : places) {
        if (place.empty()) {
            continue;
        }
        std::string reason;
        if (installer::GetInstallState(installer_GetPlace(place), true, &reason) == installer::InstallState::kReady) {
            return place;
        }
        std::fprintf(stderr, "[installer] %s is not used: %s\n", place.c_str(),
                     reason.empty() ? "nothing is there" : reason.c_str());
    }
    return "";
}

std::string installer_ShowPages(const InstallerSystem& system) {
    if (!installerView::Open()) {
        return "";
    }
    std::string installed;
    {
        InstallerPages pages(system);
        const auto start = std::chrono::steady_clock::now();
        unsigned before = ~0u;      // a button that is still down from the menu of the system does not count
        for (uint32_t picture = 1; pages.GetInstalled().empty() && !pages.WantsToQuit(); ++picture) {
            hostWindow_Update();
            const unsigned keys = ReadKeys(picture);
            for (const InstallerKey key : {InstallerKey::kUp, InstallerKey::kDown, InstallerKey::kAccept, InstallerKey::kBack}) {
                if ((keys & ~before & 1u << static_cast<int>(key)) != 0) {
                    pages.Press(key);
                }
            }
            before = keys;
            pages.Update(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
            installerView::Draw(pages.GetPage());
            std::this_thread::sleep_for(std::chrono::milliseconds(5));      // a window that nobody sees does not wait
        }
        installed = pages.GetInstalled();
    }
    installerView::Close();
    return installed;
}

#endif  // TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5
