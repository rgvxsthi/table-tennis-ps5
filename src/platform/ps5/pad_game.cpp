/**
 * pad_game.cpp — tells the controllers of the PlayStation 5 what happens in the game
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. It only reads the game's data. See host_pad.h and platform/host_events.hpp.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include "host_pad.h"

#include <time.h>

#include <cstdio>
#include <cstring>
#include <mutex>

#include "game/audio/pong_audio_effect_manager.hpp"
#include "game/audio/pong_audio_manager.hpp"
#include "game/data/gd_char_data.hpp"
#include "game/data/gd_cr_data.hpp"
#include "game/data/gd_game_data.hpp"
#include "game/dialog/dialog_manager.hpp"
#include "game/match/match_score.hpp"
#include "game/match/pong_message.hpp"
#include "game/match/pong_message_ids.hpp"
#include "game/pong_controls.hpp"
#include "game/pong_shell.hpp"
#include "platform/host_events.hpp"
#include "platform/host_input.h"
#include "platform/host_mixer.hpp"
#include "rage/audio/aud_bank.hpp"
#include "rage/audio/aud_control_mgr.hpp"
#include "rage/audio/aud_voice.hpp"

namespace {

constexpr int kPlayerCount = gdGameData::kMaxPlayers;

/** The controller that steers this player, or -1: for the computer, for somebody in the network, and outside a match. */
int GetController(int player) {
    if (g_pShell == nullptr || !g_pShell->m_bInMatch || g_pGameData == nullptr || g_pInputDataMgr == nullptr ||
        g_pGameData->m_controlModes[player] != gdGameData::CONTROL_HUMAN) {
        return -1;
    }
    const int32_t controller = g_pInputDataMgr->m_playerControllers[player];
    return controller >= 0 && controller < kHostPadCount ? controller : -1;
}

/** Not in a menu, not while the game asks for a lost controller, and not in a replay, which plays the sounds of the hits again. */
bool IsPlaying() {
    enum { DIALOG_CONTROLLER_LOST = 0x2E };     // see pongShell::CheckControllers
    const auto* const pAudio = static_cast<const pongAudioManager*>(g_pAudioManager);
    return !g_pShell->m_bInPauseMenu && !g_pShell->m_bPausedBySystemUI && pAudio != nullptr && !pAudio->m_isInReplay &&
           !(g_pDialogManager != nullptr && g_pDialogManager->Contains(9, DIALOG_CONTROLLER_LOST));
}

/**
 * The shirts of all outfits, as they look in the portraits of the menu. The game's files have colours for the outfits as well
 * (ModelVar1Color ...), but those are not the ones of the shirts, and only for two or three of the five.
 */
struct Shirts {
    const char* m_name;     // of the character's first model
    uint32_t    m_colors[gdCrData::kMaxVariations];
};
constexpr Shirts kShirts[] = {
    {"char_austria", {0x3C7AA0, 0xC8CCC4, 0xD8C8B4, 0x2E5F85, 0xF05A5A}},
    {"char_brazil",  {0x62B8DC, 0xA01850, 0x2838B8, 0xDDE4E4, 0x50B040}},
    {"char_china",   {0x2E2A6E, 0xB02828, 0x41544C, 0xE86048, 0xE8D050}},
    {"char_egypt",   {0x2A7EA8, 0xC83838, 0x109050, 0x2F86A4, 0x8C8470}},
    {"char_england", {0x2F7CC8, 0xD03020, 0xA8A498, 0xE06048, 0xB8C0B8}},
    {"char_france",  {0x3A8C40, 0x8C2030, 0x14305C, 0xE0B010, 0x4A4450}},
    {"char_ireland", {0x109848, 0x187878, 0xA89C78, 0x1F5058, 0xC8A830}},
    {"char_japan",   {0xA81C28, 0xB8A060, 0x186878, 0xD04048, 0x5038B0}},
    {"char_korea",   {0xA02028, 0xE8D818, 0x2838A8, 0x808488, 0x888C8C}},
    {"char_sweden",  {0xE8D048, 0x3C88D0, 0xC0C0C0, 0xE06048, 0x202838}},
    {"char_usa",     {0xC82028, 0x202020, 0x90D8D0, 0x104C78, 0xC8D820}},
};

padLogic::Color GetShirtColor(int player) {
    const gdGameData::PlayerSetup& setup = g_pGameData->m_players[player];
    if (g_pCharDataMgr == nullptr || setup.m_character < 0 || setup.m_variation < 0 ||
        setup.m_variation >= gdCrData::kMaxVariations) {
        return padLogic::tuning::kMenuColor;
    }
    const char* const pName = g_pCharDataMgr->m_ppCharacters[setup.m_character]->m_pCreature->m_modelNames[0][0];
    for (const Shirts& shirts : kShirts) {
        if (pName != nullptr && std::strcmp(pName, shirts.m_name) == 0) {
            const uint32_t color = shirts.m_colors[setup.m_variation];
            return padLogic::MakeLampColor(static_cast<float>(color >> 16) / 255.0f, static_cast<float>(color >> 8 & 0xFF) / 255.0f,
                                           static_cast<float>(color & 0xFF) / 255.0f);
        }
    }
    return padLogic::tuning::kMenuColor;
}

// ── sounds for the speaker ──────────────────────────────────────────────────

std::mutex            s_routerMutex;    // held for some instructions by the thread of the game and the one that starts sounds
padLogic::SoundRouter s_router;
int                   s_server = 0;     // who has taken the serve stance last

uint64_t GetMilliseconds() {
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec) / 1000000;
}

padLogic::Players GetPlayers() {
    padLogic::Players players;
    for (int player = 0; player < kPlayerCount; ++player) {
        players.m_controllers[player] = GetController(player);
        players.m_isPlaying = players.m_isPlaying || players.m_controllers[player] >= 0;
    }
    players.m_isPlaying = players.m_isPlaying && IsPlaying();
    players.m_server = s_server;
    return players;
}

padLogic::Sound GetSound(const rage::audBankEntry* entry) {
    return entry != nullptr ? padLogic::Sound{entry->m_bank, entry->m_sound} : padLogic::Sound{};
}

void Await(padLogic::SoundKind kind, int player, const rage::audBankEntry* entry) {
    const std::lock_guard<std::mutex> lock(s_routerMutex);
    s_router.SetPlayers(GetPlayers());
    s_router.Await(kind, player, GetSound(entry), GetMilliseconds());
}

/** The sounds with only one meaning. Their banks are loaded before the match starts and stay until its end. */
void LearnSounds(const pongAudioManager& audio) {
    static constexpr struct {
        padLogic::SoundKind m_kind;
        int                 m_player;
        const char*         m_name;
    } kSounds[] = {
        {padLogic::kMeterSound, 0, "HUD:METER_LEVEL1_L"},   {padLogic::kMeterSound, 1, "HUD:METER_LEVEL1_R"},
        {padLogic::kMeterSound, 0, "HUD:METER_LEVEL2_L"},   {padLogic::kMeterSound, 1, "HUD:METER_LEVEL2_R"},
        {padLogic::kMeterSound, 0, "HUD:METER_FULL_L"},     {padLogic::kMeterSound, 1, "HUD:METER_FULL_R"},
        {padLogic::kStanceSound, -1, "HUD:READY_STANCE_WHOOSH_IN"},
        {padLogic::kStanceSound, -1, "HUD:READY_STANCE_WHOOSH_OUT"},
        {padLogic::kHeartSound, -1, "HUD:HEARTBEAT_LP"},
    };
    const auto find = [](const char* name) { return GetSound(rage::g_pAudBankMgr->FindEntry(name)); };
    s_router.Forget();
    for (const auto& sound : kSounds) {
        s_router.Know(sound.m_kind, sound.m_player, find(sound.m_name));
    }
    char netName[pongAudioManager::kBankNameSize + 16];
    std::snprintf(netName, sizeof(netName), "%s:BALL_NET", audio.m_stageBankName);
    s_router.Know(padLogic::kNetSound, -1, find(netName));
    rage::audBank** const ppAnnouncer = rage::g_pAudBankMgr->m_banks.Find("ANNOUNCER");
    s_router.Know(padLogic::kUmpireSound, -1, {ppAnnouncer != nullptr ? (*ppAnnouncer)->m_bank : -1, padLogic::Sound::kAny});
}

/** Once in each update of the game. */
void UpdateRouter() {
    static bool s_isInMatch = false;
    const auto* const pAudio = static_cast<const pongAudioManager*>(g_pAudioManager);
    const bool isInMatch = g_pShell != nullptr && g_pShell->m_bInMatch && pAudio != nullptr;
    const std::lock_guard<std::mutex> lock(s_routerMutex);
    if (isInMatch && !s_isInMatch) {
        LearnSounds(*pAudio);
    }
    s_isInMatch = isInMatch;
    s_router.SetPlayers(GetPlayers());
}

/**
 * HUD:DEEPRALLY_TONE_LP, a loop that the game plays while a player has the third and highest level of focus. It has one for
 * each player, and here a person hears only his own.
 */
void OnFocusLevel(int player, int level) {
    constexpr int kHighestLevel = 2;
    if (level == kHighestLevel && player >= 0 && g_pAudioEffectManager != nullptr) {
        Await(padLogic::kRallySound, player, g_pAudioEffectManager->m_deepRallyTones[player].m_pEntry);
        std::fprintf(stderr, "[pad] player %d: the sound of the long rally starts, controller %d\n", player, GetController(player));
    }
}

/** At the end of a voice of the mixer that goes nowhere but to the controller. */
struct ControllerTap : rage::MixerEffect {
    explicit ControllerTap(int controller) : m_controller(controller) {}
    void Process(float* samples, uint32_t /*channelCount*/) override {
        hostPad_AddSound(m_controller, samples, rage::kMixerBlockFrames);
    }
    int m_controller;
};

/** For the sound of the heart, on its way to the controllers. */
struct HeartOvertones : rage::MixerEffect {
    void Process(float* samples, uint32_t /*channelCount*/) override {
        for (uint32_t i = 0; i < rage::kMixerBlockFrames; ++i) {
            samples[i] = m_overtones.Next(samples[i]);
        }
    }
    padLogic::Overtones m_overtones;
};

/** Only for the thread that starts sounds. All that a controller plays comes together here. */
rage::xaudVoice* GetControllerVoice(int controller) {
    static rage::xaudVoice* s_pVoices[kHostPadCount];
    rage::xaudVoice*& pVoice = s_pVoices[controller];
    if (pVoice == nullptr) {
        pVoice = rage::mixer_CreateSubmix(1, 1);
        rage::mixer_SetOutputs(pVoice, nullptr, 0);
        rage::mixer_SetEffect(pVoice, new ControllerTap(controller));
    }
    return pVoice;
}

/** Likewise. The way of one kind of sound to these controllers, because a sound can have only one more output. */
rage::xaudVoice* GetVoice(padLogic::SoundKind kind, uint32_t controllers) {
    static rage::xaudVoice* s_pVoices[padLogic::kSoundKindCount][1u << kHostPadCount];
    rage::xaudVoice*& pVoice = s_pVoices[kind][controllers];
    if (pVoice == nullptr) {
        rage::MixerOutput outputs[kPlayerCount] = {};
        uint32_t count = 0;
        for (int i = 0; i < kHostPadCount; ++i) {
            if ((controllers >> i & 1) != 0) {
                outputs[count++].m_pVoice = GetControllerVoice(i);
            }
        }
        pVoice = rage::mixer_CreateSubmix(1, 0);
        rage::mixer_SetOutputs(pVoice, outputs, count);
        if (kind == padLogic::kHeartSound) {
            rage::mixer_SetEffect(pVoice, new HeartOvertones);
        }
    }
    return pVoice;
}

/** Likewise. It goes nowhere. */
rage::xaudVoice* GetSilentVoice() {
    static rage::xaudVoice* s_pVoice;
    if (s_pVoice == nullptr) {
        s_pVoice = rage::mixer_CreateSubmix(rage::kMixerChannels, 1);
        rage::mixer_SetOutputs(s_pVoice, nullptr, 0);
    }
    return s_pVoice;
}

// ── the other moments ───────────────────────────────────────────────────────

bool     s_hasHeartbeat = false;
int      s_usedController = 0;      // the last one that somebody used
uint64_t s_usedTime = 0;

/** At match point for either side, from the moment when the players get ready until the ball is hit. */
void SetHeartbeat(bool isOn) {
    if (isOn != s_hasHeartbeat) {
        s_hasHeartbeat = isOn;
        std::fprintf(stderr, "[pad] match point: the heartbeat %s\n", isOn ? "starts" : "ends");
    }
}

/** For everybody who plays, whoever hit the ball. */
void OnTouch(const char* what) {
    std::fprintf(stderr, "[pad] the ball touches %s\n", what);
    for (int player = 0; player < kPlayerCount; ++player) {
        const int controller = GetController(player);
        if (controller >= 0) {
            hostPad_Tick(controller);
        }
    }
}

bool HasRallySound(int player) {
    return g_pAudioEffectManager != nullptr && g_pAudioEffectManager->m_deepRallyTones[player].IsActive();
}

/**
 * HUD:HEARTBEAT_LP. The game has it ready for the camera that shows a player before a serve, but it never chooses that camera,
 * so nothing starts the sound. Here it goes with the heartbeat, and only to the controllers. True while it plays.
 */
bool UpdateHeartSound() {
    if (g_pAudioEffectManager == nullptr) {
        return false;
    }
    rage::audControl& heart = g_pAudioEffectManager->m_heartbeat;
    const bool isWanted = s_hasHeartbeat && GetPlayers().m_isPlaying;
    if (isWanted && !heart.IsActive()) {
        heart.Play();
        for (int player = 0; player < kPlayerCount && heart.IsActive(); ++player) {
            if (GetController(player) >= 0) {
                hostPad_StartHeart(GetController(player));
            }
        }
    } else if (!isWanted && heart.IsActive()) {
        heart.Stop();
    }
    return heart.IsActive();
}

void OnPoint(int winner) {
    const int controller = GetController(winner);
    std::fprintf(stderr, "[pad] player %d wins the point, controller %d\n", winner, controller);
    if (controller >= 0) {
        hostPad_Flash(controller);
    }
}

}  // namespace

void padGame_Update() {
    UpdateRouter();
    const float heartPeriod = UpdateHeartSound() ? padLogic::tuning::kHeartSoundPeriod
                              : s_hasHeartbeat   ? padLogic::tuning::kHeartPeriod : 0.0f;
    hostPadGame games[kHostPadCount];
    std::fill_n(games, static_cast<int>(kHostPadCount), hostPadGame{padLogic::tuning::kMenuColor, false, 0.0f, false});
    for (int player = 0; player < kPlayerCount; ++player) {
        const int controller = GetController(player);
        if (controller >= 0) {
            games[controller] = {GetShirtColor(player), IsPlaying(), heartPeriod, HasRallySound(player)};
        }
    }
    for (int i = 0; i < kHostPadCount; ++i) {
        hostPad_SetGame(i, games[i]);
    }
}

void padGame_SetUsed(int index) {
    s_usedController = index;
    s_usedTime = GetMilliseconds();
}

/** In a match only for its menus. */
void hostEvents_FlatSound(const char* name) {
    const padLogic::MenuMove move = padLogic::GetMenuMove(name);
    if (move != padLogic::kNoMove && !GetPlayers().m_isPlaying && GetMilliseconds() - s_usedTime <= padLogic::tuning::kTapWait) {
        hostPad_Tap(s_usedController, move);
    }
}

void hostEvents_BallMetPaddle(int player, float speed, const rage::audBankEntry* sound) {
    const int controller = GetController(player);
    const bool isOwnHit = controller >= 0 && IsPlaying();
    Await(padLogic::kHitSound, player, sound);      // also for the opponent, whose sound can be the same one
    if (isOwnHit) {
        hostPad_Hit(controller, speed);
    }
    std::fprintf(stderr, "[pad] player %d hits the ball: %.1f m/s, controller %d\n", player, static_cast<double>(speed), controller);
}

void hostEvents_GameMessage(const pongMessage& message) {
    switch (message.m_id) {
    case msgGame::kReadyServeA:
    case msgGame::kReadyServeB:
        SetHeartbeat(g_pMatchData != nullptr && g_pMatchData->IsMatchPoint());
        break;
    case msgGame::kServeHit:
    case msgBall::kBouncePaddleA:
    case msgBall::kBouncePaddleB:
    case msgGame::kExitGameState:
        SetHeartbeat(false);
        break;
    case msgBall::kCollideNet:          // ballPredict::UpdateBall
        OnTouch("the net");
        break;
    case msgIntensity::kEndOfTable:     // plyrIntensityMgr::HandleBounce: within EdgeOfTableDist, 5 cm, of the edge
    case msgIntensity::kSideOfTable:
        OnTouch("the edge of the table");
        break;
    case msgGame::kPointScoredA:
    case msgGame::kPointScoredB:
        OnPoint(message.m_id == msgGame::kPointScoredA ? 0 : 1);
        break;
    case msgPlyr::kEnterServeReady:
        s_server = message.GetPlayerID();
        UpdateRouter();     // the sound starts before the next update
        break;
    case msgPlyr::kJustGotOnFire:
        OnFocusLevel(message.GetPlayerID(), message.GetArgument());
        break;
    }
}

/** In the thread that gives XACT its commands, some milliseconds after the functions above. */
rage::xaudVoice* hostEvents_TakeControllerVoice(int32_t bank, int32_t sound, float* volume, rage::xaudVoice** instead) {
    padLogic::SoundRouter::Route route;
    {
        const std::lock_guard<std::mutex> lock(s_routerMutex);
        route = s_router.Take({bank, sound}, GetMilliseconds());
    }
    const bool isOnlyThere = route.m_kind == padLogic::kHeartSound;
    if (route.m_controllers == 0 && !isOnlyThere) {
        return nullptr;
    }
    for (int i = 0; i < kHostPadCount; ++i) {
        if ((route.m_controllers >> i & 1) != 0 && route.m_kind != padLogic::kHitSound) {
            std::fprintf(stderr, "[pad] controller %d: the speaker gets %s, sound %d of bank %d\n", i,
                         padLogic::kSoundNames[route.m_kind], sound, bank);
        }
    }
    *volume = padLogic::kSoundVolumes[route.m_kind];
    *instead = isOnlyThere ? GetSilentVoice() : nullptr;
    return GetVoice(route.m_kind, route.m_controllers);
}

#endif
