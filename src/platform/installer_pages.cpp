/**
 * installer_pages.cpp — the questions and the progress of the installer, without drawing
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#include "platform/platform.h"

#if TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5

#include "installer_pages.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#include <sys/stat.h>
#include <unistd.h>

#include "platform/host_stack.h"

namespace {

constexpr char kFolderName[] = "/tabletennis";
constexpr size_t kWorkerStack = 4 << 20;
constexpr double kMeasuredTime = 30.0;      // the time that is left comes from the speed of the last seconds
constexpr double kLeastTime = 5.0;

/** Makes the folder if it can. */
bool CanWrite(const std::string& folder) {
    mkdir(folder.c_str(), 0777);
    const std::string path = folder + "/access.tmp";
    std::FILE* const pFile = std::fopen(path.c_str(), "wb");
    if (pFile == nullptr) {
        return false;
    }
    std::fclose(pFile);
    unlink(path.c_str());
    return true;
}

/** Rounded up, so that what is needed never looks as if it were there. */
std::string FormatSize(uint64_t bytes) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f GB", std::ceil(static_cast<double>(bytes) / 1e8) / 10.0);
    return text;
}

std::string FormatFree(int64_t bytes) {
    return FormatSize(static_cast<uint64_t>(bytes) / 100'000'000 * 100'000'000);
}

std::string GetReason(const installer::FoundGame& game) {
    switch (game.m_check.m_result) {
    case installer::CheckResult::kOtherGame:    return "this is another game";
    case installer::CheckResult::kOtherVersion: return "this is another edition; the one for the USA and Europe is needed";
    case installer::CheckResult::kIncomplete:   return "it is damaged or not complete: " + game.m_check.m_detail;
    default: return game.m_isImage ? "this is not an image of an Xbox 360 disc" : "there is no default.xex in it";
    }
}

}  // namespace

installer::InstallPlace installer_GetPlace(const std::string& folder) {
    installer::InstallPlace place;
    place.m_root = folder;
    place.m_game = folder + "/game";
    place.m_archives = folder + "/converted/assets";
    return place;
}

InstallerChoice installer_ReadChoice(const std::string& path) {
    InstallerChoice choice;
    if (std::FILE* const pFile = std::fopen(path.c_str(), "r")) {
        char line[1024];
        while (std::fgets(line, sizeof(line), pFile) != nullptr) {
            std::string text = line;
            text.erase(std::min(text.find('\n'), text.size()));
            if (text.compare(0, 6, "place ") == 0) {
                choice.m_place = text.substr(6);
            } else if (text.compare(0, 7, "source ") == 0) {
                choice.m_source = text.substr(7);
            }
        }
        std::fclose(pFile);
    }
    return choice;
}

InstallerPages::InstallerPages(InstallerSystem system)
    : m_system(std::move(system)), m_choice(installer_ReadChoice(m_system.m_choicePath)) {
    if (CanWrite(m_system.m_drives.front().m_folder + kFolderName)) {
        StartSearch();
    } else {
        std::fprintf(stderr, "[installer] nothing can be written to %s\n", m_system.m_drives.front().m_folder.c_str());
        Show(State::kNoAccess);
    }
}

InstallerPages::~InstallerPages() {
    m_isStopped = true;
    while (m_isWorking) {
        usleep(10000);
    }
}

void InstallerPages::Show(State state, size_t selected) {
    m_state = state;
    m_selected = selected;
}

// ── The other thread ─────────────────────────────────────────────────────────────────────────────────────────────────

void InstallerPages::StartWork(std::function<void()> work) {
    m_work = std::move(work);
    m_isStopped = false;
    m_isWorking = true;
    m_problem.clear();
    m_isDriveFull = false;
    const auto run = [](void* pArgument) -> void* {
        auto* const pPages = static_cast<InstallerPages*>(pArgument);
        std::string problem;
        bool isDriveFull = false;
        try {
            pPages->m_work();
        } catch (const installer::WriteError& e) {
            problem = e.what();
            isDriveFull = e.IsDriveFull();
        } catch (const std::exception& e) {
            problem = e.what();
        }
        {
            const std::lock_guard<std::mutex> lock(pPages->m_lock);
            pPages->m_problem = std::move(problem);
            pPages->m_isDriveFull = isDriveFull;
        }
        pPages->m_isWorking = false;        // the last use: then the pages may go
        return nullptr;
    };
    if (!hostStack_StartThread(kWorkerStack, run, this)) {
        m_problem = "there is not enough memory";
        m_isWorking = false;
    }
}

void InstallerPages::StartSearch() {
    Show(State::kSearching);
    m_games.clear();
    m_usableCount = 0;
    StartWork([this] {
        std::vector<std::string> folders;
        for (const InstallerDrive& drive : m_system.m_drives) {
            folders.push_back(drive.m_folder);
        }
        m_games = installer::FindGames(folders, &m_isStopped);
    });
}

/** The place that was used last comes first. */
std::string InstallerPages::FindBroken() const {
    std::vector<std::string> places = {m_choice.m_place};
    for (const InstallerDrive& drive : m_system.m_drives) {
        places.push_back(drive.m_folder + kFolderName);
    }
    for (const std::string& place : places) {
        std::string reason;
        if (!place.empty() && installer::GetInstallState(installer_GetPlace(place), true, &reason) != installer::InstallState::kReady
            && !reason.empty()) {
            const size_t folder = reason.find(place + "/");
            reason.erase(std::min(folder, reason.size()), folder != std::string::npos ? place.size() + 1 : 0);
            return "The game in " + place + " cannot be used: " + reason + ".";
        }
    }
    return m_choice.m_place.empty() ? "" : "The game was in " + m_choice.m_place + ". If that is a USB drive, connect it.";
}

void InstallerPages::FinishSearch() {
    m_broken = FindBroken();
    for (const installer::FoundGame& game : m_games) {
        m_usableCount += game.m_check.m_result == installer::CheckResult::kRight;
        std::fprintf(stderr, "[installer] %s: %s\n", game.m_path.c_str(),
                     game.m_check.m_result == installer::CheckResult::kRight ? "can be used" : game.m_check.m_detail.c_str());
    }
    if (m_usableCount == 0) {
        Show(State::kNotFound);
        return;
    }
    const auto isRemembered = [this](const installer::FoundGame& game) { return game.m_path == m_choice.m_source; };
    const auto end = m_games.begin() + static_cast<ptrdiff_t>(m_usableCount);
    const auto old = std::find_if(m_games.begin(), end, isRemembered);
    std::iter_swap(m_games.begin(), old != end ? old : m_games.begin());
    const auto drive = std::find_if(m_system.m_drives.begin(), m_system.m_drives.end(),
                                    [this](const InstallerDrive& d) { return d.m_folder + kFolderName == m_choice.m_place; });
    if (old != end && drive != m_system.m_drives.end()
        && installer::GetInstallState(installer_GetPlace(m_choice.m_place), true) == installer::InstallState::kUnfinished) {
        ShowTargets();
        const auto target = std::find_if(m_targets.begin(), m_targets.end(),
                                         [this](const Target& t) { return t.m_folder == m_choice.m_place; });
        if (target != m_targets.end()) {
            m_target = static_cast<size_t>(target - m_targets.begin());
            Show(State::kUnfinished);
        }
    } else if (m_usableCount == 1) {
        ShowTargets();
    } else {
        Show(State::kSources);
    }
}

/** The chosen copy is the first in the list. */
void InstallerPages::ShowTargets() {
    m_targets.clear();
    m_target = 0;
    const std::string source = m_games.front().m_path;
    try {
        const installer::GameSource game = installer::GameSource::Open(source);
        for (const InstallerDrive& drive : m_system.m_drives) {
            const bool hasSource = source.compare(0, drive.m_folder.size() + 1, drive.m_folder + "/") == 0;
            if (!m_targets.empty() && !hasSource && !m_system.m_isConnected(drive.m_folder)) {
                continue;
            }
            Target target;
            target.m_folder = drive.m_folder + kFolderName;
            target.m_name = drive.m_name;
            const installer::InstallPlace place = installer_GetPlace(target.m_folder);
            target.m_missing = installer::GetMissingSize(game, place);
            target.m_free = m_system.m_getFreeSpace(drive.m_folder);
            if (source == place.m_game) {
                m_target = m_targets.size();        // the sounds and movies are there already
            }
            m_targets.push_back(std::move(target));
        }
        Show(State::kTargets, m_target);
    } catch (const std::exception& e) {
        m_targets.clear();
        m_problem = e.what();
        Show(State::kFailed);
    }
}

void InstallerPages::StartInstallation(bool mayReplace) {
    Target& target = m_targets[m_target];
    const std::string drive = target.m_folder.substr(0, target.m_folder.size() - (sizeof(kFolderName) - 1));
    m_isDriveFull = false;
    // Things may have changed since the last look. Where a drive was there can be an empty folder of the console's own.
    if (m_target != 0 && !m_system.m_isConnected(drive)) {
        m_problem = target.m_name + " is not connected.";
        Show(State::kFailed);
        return;
    }
    try {
        target.m_missing = installer::GetMissingSize(installer::GameSource::Open(m_games.front().m_path),
                                                     installer_GetPlace(target.m_folder));
    } catch (const std::exception& e) {
        m_problem = e.what();
        Show(State::kFailed);
        return;
    }
    target.m_free = m_system.m_getFreeSpace(drive);
    if (target.m_free >= 0 && static_cast<uint64_t>(target.m_free) < target.m_missing) {
        Show(State::kNoRoom);
        return;
    }
    if (!mayReplace && installer::GetUnconfirmedSize(installer_GetPlace(target.m_folder).m_archives) > installer::kMostUnconfirmed) {
        Show(State::kAskReplace);
        return;
    }
    m_choice = {target.m_folder, m_games.front().m_path};
    m_progress = {};
    m_times.clear();
    Show(State::kWorking);
    std::fprintf(stderr, "[installer] from %s to %s\n", m_choice.m_source.c_str(), m_choice.m_place.c_str());
    StartWork([this, choice = m_choice] {
        installer::ReplaceFile(m_system.m_choicePath, "place " + choice.m_place + "\nsource " + choice.m_source + "\n");
        installer::InstallTools tools;
        tools.m_threads = m_system.m_threads;
        installer::InstallOptions options;
        options.m_pStop = &m_isStopped;
        const auto start = std::chrono::steady_clock::now();
        options.m_progress = [this, start](const installer::InstallProgress& progress) {
            const std::lock_guard<std::mutex> lock(m_lock);
            if (progress.m_step != m_progress.m_step) {
                const std::chrono::duration<double> time = std::chrono::steady_clock::now() - start;
                std::fprintf(stderr, "[installer] step %d of the installation begins after %.0f s\n",
                             static_cast<int>(progress.m_step) + 1, time.count());
            }
            m_progress = progress;
        };
        installer::Install(installer::GameSource::Open(choice.m_source), installer_GetPlace(choice.m_place), tools, options);
    });
}

void InstallerPages::Update(double time) {
    const bool isInstalling = m_state == State::kWorking || m_state == State::kAskStop || m_state == State::kStopping;
    if (isInstalling) {
        const std::lock_guard<std::mutex> lock(m_lock);
        if (m_times.empty() || time - m_times.back().first >= 1.0) {
            m_times.emplace_back(time, m_progress.m_done);
        }
        while (time - m_times.front().first > kMeasuredTime) {
            m_times.pop_front();
        }
    }
    if (m_isWorking) {
        return;
    }
    if (m_state == State::kSearching) {
        FinishSearch();
    } else if (isInstalling && m_problem.empty()) {
        std::fprintf(stderr, "[installer] the game is installed in %s\n", m_choice.m_place.c_str());
        m_installed = m_choice.m_place;
    } else if (m_state == State::kStopping) {
        m_wantsToQuit = true;
    } else if (isInstalling) {
        std::fprintf(stderr, "[installer] %s\n", m_problem.c_str());
        Show(State::kFailed);
    }
}

// ── Buttons ──────────────────────────────────────────────────────────────────────────────────────────────────────────

std::vector<std::string> InstallerPages::GetChoices() const {
    std::vector<std::string> choices;
    switch (m_state) {
    case State::kNoAccess:
        return {"Close"};
    case State::kNotFound:
        return {"Search again", "Close"};
    case State::kUnfinished:
        return {"Go on", "Choose something else"};
    case State::kSources:
        for (size_t i = 0; i < m_usableCount; ++i) {
            choices.push_back(m_games[i].m_path);
        }
        return choices;
    case State::kTargets:
        for (const Target& target : m_targets) {
            choices.push_back(target.m_name + ": needs " + FormatSize(target.m_missing)
                              + (target.m_free >= 0 ? ", " + FormatFree(target.m_free) + " free" : ""));
        }
        return choices;
    case State::kNoRoom:
        return {"Try again", "Choose another place"};
    case State::kAskReplace:
        return {"Keep them", "Replace them"};
    case State::kAskStop:
        return {"Go on", "Stop and close"};
    case State::kFailed:
        return {"Try again", "Search again", "Close"};
    default:
        return {};
    }
}

void InstallerPages::Accept() {
    switch (m_state) {
    case State::kNoAccess:
        m_wantsToQuit = true;
        break;
    case State::kNotFound:
        m_selected == 0 ? StartSearch() : void(m_wantsToQuit = true);
        break;
    case State::kUnfinished:
        if (m_selected == 0) {
            StartInstallation();
        } else {
            m_usableCount > 1 ? Show(State::kSources) : Show(State::kTargets, m_target);
        }
        break;
    case State::kSources:
        std::swap(m_games[0], m_games[m_selected]);
        ShowTargets();
        break;
    case State::kTargets:
        m_target = m_selected;
        StartInstallation();
        break;
    case State::kNoRoom:
        if (m_selected == 0) {
            StartInstallation();
        } else {
            Show(State::kTargets, m_target);
        }
        break;
    case State::kAskReplace:
        if (m_selected == 0) {
            Show(State::kTargets, m_target);
        } else {
            StartInstallation(true);
        }
        break;
    case State::kAskStop:
        if (m_selected == 0) {
            Show(State::kWorking);
        } else {
            m_isStopped = true;
            Show(State::kStopping);
        }
        break;
    case State::kFailed:
        if (m_selected == 2) {
            m_wantsToQuit = true;
        } else if (m_selected == 1 || m_targets.empty()) {
            StartSearch();
        } else {
            StartInstallation();
        }
        break;
    default:
        break;
    }
}

void InstallerPages::Back() {
    if (m_state == State::kWorking) {
        Show(State::kAskStop);
    } else if (m_state == State::kAskStop) {
        Show(State::kWorking);
    } else if (m_state == State::kNoRoom || m_state == State::kAskReplace) {
        Show(State::kTargets, m_target);
    } else if (m_state == State::kTargets && m_usableCount > 1) {
        Show(State::kSources);
    }
}

void InstallerPages::Press(InstallerKey key) {
    const size_t count = GetChoices().size();
    if (key == InstallerKey::kAccept) {
        Accept();
    } else if (key == InstallerKey::kBack) {
        Back();
    } else if (count != 0) {
        m_selected = (m_selected + (key == InstallerKey::kUp ? count - 1 : 1)) % count;
    }
}

// ── Text ─────────────────────────────────────────────────────────────────────────────────────────────────────────────

std::string InstallerPages::GetTimeLeft() const {
    const double time = m_times.back().first - m_times.front().first, done = m_times.back().second - m_times.front().second;
    if (time < kLeastTime) {
        return "";
    }
    if (done <= 0.0) {
        return "still working";
    }
    const int minutes = static_cast<int>(std::ceil((1.0 - m_times.back().second) * time / done / 60.0));
    return minutes <= 1 ? "less than a minute left" : "about " + std::to_string(minutes) + " minutes left";
}

InstallerPage InstallerPages::GetPage() const {
    const std::string accept = m_system.m_pAccept, back = m_system.m_pBack;
    InstallerPage page;
    page.m_choices = GetChoices();
    page.m_selected = m_selected;
    page.m_help = page.m_choices.empty() ? "" : "Up, down: select     " + accept + ": choose";
    std::vector<std::string>& lines = page.m_lines;
    switch (m_state) {
    case State::kNoAccess:
        page.m_title = "The app cannot use the storage";
        lines = {"It has no access to " + m_system.m_drives.front().m_folder + ", so it can neither find the game nor save anything.",
                 "On the PlayStation 5, ShadowMount+ gives apps this access. Close the app, start ShadowMount+ and then the app again."};
        break;
    case State::kSearching:
        page.m_title = "Looking for your copy of the game";
        lines = {"One moment, please."};
        break;
    case State::kNotFound:
        page.m_title = "Your copy of the game was not found";
        lines = {"You need your own copy of the Xbox 360 disc: an image of it, a file that ends in .iso, or a folder with its files.",
                 "Put it on a USB drive, for example as \"Table Tennis.iso\", or into " + m_system.m_drives.front().m_folder
                     + ". An image is too large for a drive with FAT32: use exFAT."};
        if (!m_broken.empty()) {
            lines.push_back(m_broken);
        }
        for (size_t i = 0; i < std::min<size_t>(m_games.size(), m_broken.empty() ? 3 : 1); ++i) {
            lines.push_back(m_games[i].m_path + ": " + GetReason(m_games[i]));
        }
        break;
    case State::kUnfinished:
        page.m_title = "The installation is not finished";
        lines = {"It goes on where it was.", "From: " + m_choice.m_source, "To: " + m_choice.m_place};
        break;
    case State::kSources:
        page.m_title = "Which copy do you want to use?";
        break;
    case State::kTargets:
        page.m_title = "Where should the game be kept?";
        lines = {"The files of your copy are converted for this console, once. Your copy is not changed.",
                 "It takes several minutes. Keep the console on and the drives connected.",
                 "From: " + m_games.front().m_path};
        page.m_help += m_usableCount > 1 ? "     " + back + ": back" : "";
        break;
    case State::kNoRoom: {
        const Target& target = m_targets[m_target];
        page.m_title = "There is not enough room";
        lines = {target.m_name + " has " + FormatFree(target.m_free) + " free, and "
                     + FormatSize(target.m_missing) + " are needed.",
                 "Delete something there, or choose another place."};
        break;
    }
    case State::kAskReplace:
        page.m_title = "Replace the converted files?";
        lines = {"There are converted files in " + m_targets[m_target].m_folder + " already, but they cannot be continued: store.log "
                     "is missing, damaged or of another version.",
                 "If you replace them, everything is converted again. Saved games stay."};
        break;
    case State::kWorking: {
        const std::lock_guard<std::mutex> lock(m_lock);
        const std::string count = std::to_string(m_progress.m_count) + " of " + std::to_string(m_progress.m_total);
        page.m_title = "The game is being installed";
        page.m_progress = m_progress.m_done;
        switch (m_progress.m_step) {
        case installer::InstallStep::kArchives: lines = {"Converting players, arenas and menus"}; break;
        case installer::InstallStep::kSounds:   lines = {"Copying the sounds"}; break;
        case installer::InstallStep::kMovies:   lines = {"Copying the movies: " + count}; break;
        default:                                lines = {"Checking"}; break;
        }
        lines.push_back(std::to_string(static_cast<int>(m_progress.m_done * 100.0)) + "%"
                        + (GetTimeLeft().empty() ? "" : ", " + GetTimeLeft()));
        lines.push_back("Keep the console on and the drives connected.");
        page.m_help = back + ": stop";
        break;
    }
    case State::kAskStop:
        page.m_title = "Stop the installation?";
        lines = {"What is finished is kept. It goes on there when you start the game again."};
        break;
    case State::kStopping:
        page.m_title = "Stopping";
        lines = {"One moment, please."};
        break;
    case State::kFailed: {
        const std::lock_guard<std::mutex> lock(m_lock);
        page.m_title = m_isDriveFull ? "The drive is full" : "The installation has stopped";
        lines = {m_problem,
                 m_isDriveFull ? "Delete something on the drive and try again."
                               : "Look whether the USB drive is still connected. If it is, your copy of the game may be damaged.",
                 "What is finished is kept."};
        break;
    }
    }
    return page;
}

#endif  // TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5
