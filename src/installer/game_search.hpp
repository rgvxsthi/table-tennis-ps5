/**
 * game_search.hpp — looks for the player's copy of the game on the drives
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "installer/game_source.hpp"

namespace installer {

struct FoundGame {
    std::string m_path;     // a disc image, or the folder with the files of the disc
    bool        m_isImage;
    GameCheck   m_check;
};
/** Disc images (*.iso) and folders with a game, in the folders themselves and up to two folders further down. Those that can
 *  be used come first. Never throws; `pStop` ends it early. */
std::vector<FoundGame> FindGames(const std::vector<std::string>& folders, const std::atomic<bool>* pStop);

}  // namespace installer
