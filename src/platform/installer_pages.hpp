/**
 * installer_pages.hpp — the questions and the progress of the installer, without drawing
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. For the systems that have a controller and no windows with buttons: the PlayStation 5, and
 * Linux to try it (TT_INSTALLER). gl_installer_view.cpp draws the pages, installer_run.cpp puts both together.
 */
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "installer/game_search.hpp"
#include "installer/installation.hpp"

struct InstallerDrive {
    std::string m_folder;       // "/mnt/usb0"
    std::string m_name;         // for the player
};

/** What the pages have to know about the system. */
struct InstallerSystem {
    std::vector<InstallerDrive> m_drives;                               // all that there can be; the first one keeps the saved games
    std::function<bool(const std::string& folder)> m_isConnected;
    std::function<int64_t(const std::string& folder)> m_getFreeSpace;   // bytes, -1 if the system does not tell
    std::string m_choicePath;       // the file that keeps what the player has chosen
    const char* m_pAccept;          // names of the buttons
    const char* m_pBack;
    int         m_threads;          // that convert; each needs up to 200 MB
};

/** The player's choice, as it is in the file. Empty if there is none. */
struct InstallerChoice {
    std::string m_place;        // the folder "tabletennis"
    std::string m_source;
};
InstallerChoice installer_ReadChoice(const std::string& path);

/** The folders of an installation in `folder`: "game" and "converted". */
installer::InstallPlace installer_GetPlace(const std::string& folder);

struct InstallerPage {
    std::string              m_title;
    std::vector<std::string> m_lines;
    std::vector<std::string> m_choices;
    size_t                   m_selected = 0;
    double                   m_progress = -1.0;     // 0 to 1; below 0 there is none
    std::string              m_help;                // what the buttons do
};

enum class InstallerKey { kUp, kDown, kAccept, kBack };

/** All functions are for one thread. The work is done in another one. */
class InstallerPages {
public:
    explicit InstallerPages(InstallerSystem system);
    /** Stops the work and waits for it. */
    ~InstallerPages();
    InstallerPages(const InstallerPages&) = delete;
    InstallerPages& operator=(const InstallerPages&) = delete;

    void Press(InstallerKey key);
    /** To be called for each picture. `time` in seconds, from any start. */
    void Update(double time);
    InstallerPage GetPage() const;

    /** The folder of the finished installation, "" before. */
    const std::string& GetInstalled() const { return m_installed; }
    bool WantsToQuit() const { return m_wantsToQuit; }

private:
    enum class State { kNoAccess, kSearching, kNotFound, kUnfinished, kSources, kTargets, kNoRoom, kAskReplace, kWorking, kAskStop, kStopping, kFailed };
    struct Target {
        std::string m_folder, m_name;
        uint64_t    m_missing;      // bytes that have to be written
        int64_t     m_free;
    };

    void Show(State state, size_t selected = 0);
    std::vector<std::string> GetChoices() const;
    void Accept();
    void Back();
    void StartWork(std::function<void()> work);
    void StartSearch();
    void FinishSearch();
    void ShowTargets();
    /** `mayReplace`: the player has agreed that converted files that cannot be continued are lost. */
    void StartInstallation(bool mayReplace = false);
    std::string FindBroken() const;
    std::string GetTimeLeft() const;

    const InstallerSystem m_system;
    InstallerChoice m_choice;
    State m_state = State::kSearching;
    size_t m_selected = 0;
    std::vector<installer::FoundGame> m_games;      // first those that can be used
    size_t m_usableCount = 0;
    std::string m_broken;       // an installation that cannot be used, and why; "": there is none
    std::vector<Target> m_targets;
    size_t m_target = 0;
    std::string m_installed;
    bool m_wantsToQuit = false;
    std::deque<std::pair<double, double>> m_times;  // time and what was done then

    // Shared with the thread that works
    std::function<void()> m_work;
    std::atomic<bool> m_isWorking{false}, m_isStopped{false};
    mutable std::mutex m_lock;
    installer::InstallProgress m_progress{};
    std::string m_problem;          // "" if the work has succeeded
    bool m_isDriveFull = false;
};
