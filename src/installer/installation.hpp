/**
 * installation.hpp — makes the folder with everything that the game reads, out of the files of the disc
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. Nothing in the format of the console is written: each file goes from the disc image through
 * memory into its new form. The only files that stay as they are are the sound banks, which the game decodes while it plays.
 *
 *   converted/assets    the archives (asset_store.hpp)
 *   converted/movies    the movies
 *   converted/shaders   the shaders, compiled for this device
 *   converted/mods      what the files in the folder "Mods" change
 *   game                the sound banks
 *   installed.json      what was installed, and the movies in "game"; installing.txt is there while it is not finished
 */
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "installer/asset_converter.hpp"
#include "installer/game_source.hpp"

namespace installer {

/** The folders. */
struct InstallPlace {
    std::string m_root;             // has installed.json
    std::string m_game;
    std::string m_archives;         // converted/assets
    std::string m_movies;           // converted/movies/vN; "": they stay as they are, in m_game
    std::string m_shaders;          // of this device; "": the program translates them while it runs
    std::string m_mods;             // where the player puts files; may be missing

    std::string ModsStore() const { return m_archives + "/../mods"; }
};

/** What the system has to do. */
struct InstallTools {
    /** Returns the reason if it does not work, else "". Called by several threads. */
    std::function<std::string(const std::string& name, const std::string& text, const std::string& folder)> m_compileShader;
    std::function<bool(const std::string& name, const std::string& folder)> m_hasShader;
    std::function<void(const SourcePtr& source, const std::string& path, const std::atomic<bool>* pStop)> m_convertMovie;
    int m_threads = 1;              // for the archives
    int m_shaderThreads = 1;
    int m_movieThreads = 1;
};

enum class InstallState {
    kNothing,
    kUnfinished,        // goes on where it was, with the disc
    kOutdated,          // another version of the program made it: the disc is needed again
    kNeedsShaders,      // everything but the shaders is there; no disc is needed
    kReady,
};
/** Fast: looks at the maps, not at every file. `hasShaders`: the shaders are there in another way. `pReason` gets what is wrong,
 *  with the name of the file; it stays empty if nothing of the game is there. */
InstallState GetInstallState(const InstallPlace& place, bool hasShaders, std::string* pReason = nullptr);

enum class InstallStep { kArchives, kSounds, kMovies, kShaders, kFinish, kMods };
struct InstallProgress {
    InstallStep m_step;
    double      m_done;             // of everything, 0 to 1
    size_t      m_count, m_total;   // in this step
};
struct InstallOptions {
    const std::atomic<bool>* m_pStop = nullptr;                     // then Stopped is thrown
    std::function<void(const InstallProgress&)> m_progress;         // called by several threads, one at a time
};

/** What an installation takes at the end, and at most while it is made. */
constexpr uint64_t kInstalledSize = 4'150'000'000;
/** The same for the archives alone. */
constexpr uint64_t kArchivesSize = 2'720'000'000;
/** What is there already, of an installation that is not finished. */
uint64_t GetInstalledSize(const InstallPlace& place);

/** What has to be written yet, where the movies stay as they are and there are no shaders. */
uint64_t GetMissingSize(const GameSource& source, const InstallPlace& place);

/** Converts the archives into a folder, or goes on. `begin` gets how many files there are and their size on the disc. No other
 *  program can install there while the caller keeps the store. */
std::unique_ptr<AssetStore> ConvertArchives(const GameSource& source, const std::string& folder, const ConvertOptions& options,
                     const std::function<void(size_t files, uint64_t bytes)>& begin);

/** Installs, or goes on. Throws Error with the reason; what is finished stays for the next time. */
void Install(const GameSource& source, const InstallPlace& place, const InstallTools& tools, const InstallOptions& options);
/** Compiles the shaders again out of the converted archive. */
void InstallShaders(const InstallPlace& place, const InstallTools& tools, const InstallOptions& options);

/** Runs `work` for each number below `count`. The first error stops the others and is thrown. */
void RunParallel(size_t count, int threads, const std::atomic<bool>* pStop, const std::function<void(size_t)>& work);

/** Compiles the shaders of some files (.fxc) that are not there yet. */
void CompileShaders(const std::vector<Buffer>& effects, const std::string& folder, const InstallTools& tools,
                    const std::atomic<bool>* pStop, const std::function<void(size_t count, size_t total)>& done);

}  // namespace installer
