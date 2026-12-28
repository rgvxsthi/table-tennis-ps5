/**
 * game_search.cpp — looks for the player's copy of the game on the drives
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#include "installer/game_search.hpp"

#include <algorithm>
#include <filesystem>

namespace installer {

namespace fs = std::filesystem;

namespace {

constexpr int kFoldersDown = 2;

bool IsStopped(const std::atomic<bool>* pStop) {
    return pStop != nullptr && pStop->load();
}

FoundGame Check(const std::string& path, bool isImage) {
    try {
        return {path, isImage, CheckGame(GameSource::Open(path))};
    } catch (const std::exception& e) {
        return {path, isImage, {isImage ? CheckResult::kIncomplete : CheckResult::kNoGame, e.what()}};
    }
}

void Search(const fs::path& folder, int depth, const std::atomic<bool>* pStop, std::vector<FoundGame>& games) {
    std::error_code error;
    std::vector<fs::path> inner;
    bool isGame = false;
    for (fs::directory_iterator it(folder, error), end; !error && it != end && !IsStopped(pStop); it.increment(error)) {
        const std::string name = ToLower(it->path().filename().string());
        std::error_code ignored;
        if (name[0] == '.' || name[0] == '$') {
            continue;       // what systems leave on a drive: ".Trashes", "$RECYCLE.BIN"
        }
        if (it->is_directory(ignored)) {
            isGame = isGame || (name == "assets" && fs::exists(it->path() / "assets.rpf", ignored));
            inner.push_back(it->path());
        } else if (name == "default.xex") {
            isGame = true;
        } else if (EndsWith(name, ".iso")) {
            games.push_back(Check(it->path().string(), true));
        }
    }
    if (isGame) {
        games.push_back(Check(folder.string(), false));
        return;
    }
    std::sort(inner.begin(), inner.end());
    for (size_t i = 0; depth > 0 && i < inner.size() && !IsStopped(pStop); ++i) {
        Search(inner[i], depth - 1, pStop, games);
    }
}

}  // namespace

std::vector<FoundGame> FindGames(const std::vector<std::string>& folders, const std::atomic<bool>* pStop) {
    std::vector<FoundGame> games;
    for (const std::string& folder : folders) {
        Search(folder, kFoldersDown, pStop, games);
    }
    std::stable_partition(games.begin(), games.end(),
                          [](const FoundGame& game) { return game.m_check.m_result == CheckResult::kRight; });
    return games;
}

}  // namespace installer
