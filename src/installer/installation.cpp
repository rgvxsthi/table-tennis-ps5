/**
 * installation.cpp — makes the folder with everything that the game reads, out of the files of the disc
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#include "installer/installation.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <mutex>
#include <set>
#include <thread>

#include <fcntl.h>
#include <unistd.h>

#include "installer/class_tables.hpp"
#include "installer/shader_translator.hpp"

namespace installer {

namespace fs = std::filesystem;

namespace {

/** How much of the whole is done after each step. */
using StepEnds = std::array<double, 5>;
/** As measured on an M1 Pro: 7, 2, 23 and 110 seconds. */
constexpr StepEnds kUsualEnds = {0.06, 0.08, 0.26, 0.99, 1.0};

std::string UnfinishedMark(const InstallPlace& place) {
    return place.m_root + "/installing.txt";
}

bool Exists(const std::string& path) {
    std::error_code error;
    return fs::exists(path, error);
}

/** The name that the game's file layer looks for. */
std::string GetMoviePath(const InstallPlace& place, const GameFile& movie) {
    if (place.m_movies.empty()) {
        return place.m_game + "/" + movie.m_path;
    }
    return place.m_movies + "/" + ToLower(fs::path(movie.m_path).stem().string()) + ".mov";
}

/** Where a USB drive was there can be an empty folder. It belongs to another drive, and nothing may be written there. */
void CheckConnected(const InstallPlace& place) {
    if (!Exists(UnfinishedMark(place))) {
        throw Error("the drive with " + place.m_root + " is not connected any more");
    }
}

class Reporter {
public:
    explicit Reporter(const InstallOptions& options, const StepEnds& ends = kUsualEnds) : m_options(options), m_ends(ends) {}

    void Begin(InstallStep step, size_t total) {
        const std::lock_guard<std::mutex> guard(m_lock);
        const int number = static_cast<int>(step);
        m_start = number > 0 ? m_ends[number - 1] : 0.0;
        m_length = m_ends[number] - m_start;
        m_progress = {step, m_start, 0, total};
        Tell();
    }
    /** `part` is what is done of the step, 0 to 1. */
    void Advance(size_t count, double part) {
        const std::lock_guard<std::mutex> guard(m_lock);
        m_progress.m_count = std::max(m_progress.m_count, count);
        m_progress.m_done = std::max(m_progress.m_done, m_start + m_length * std::min(part, 1.0));
        Tell();
    }

private:
    void Tell() {
        if (m_options.m_progress != nullptr) {
            m_options.m_progress(m_progress);
        }
    }

    const InstallOptions& m_options;
    const StepEnds m_ends;
    std::mutex m_lock;
    double m_start = 0.0, m_length = 0.0;
    InstallProgress m_progress{};
};

std::unique_ptr<AssetStore> InstallArchives(const GameSource& source, const InstallPlace& place, const InstallTools& tools,
                                            const InstallOptions& options, Reporter& reporter) {
    uint64_t bytes = 0, doneBytes = 0;
    size_t doneFiles = 0;
    ConvertOptions convert;
    convert.m_threads = tools.m_threads;
    convert.m_pStop = options.m_pStop;
    convert.m_done = [&](uint64_t size, const std::string&) {
        doneBytes += size;
        reporter.Advance(++doneFiles, static_cast<double>(doneBytes) / static_cast<double>(bytes));
    };
    return ConvertArchives(source, place.m_archives, convert, [&](size_t files, uint64_t size) {
        bytes = size;
        reporter.Begin(InstallStep::kArchives, files);
    });
}

/** A copy gets its name when it is whole. */
bool IsCopied(const GameFile& file, const std::string& path) {
    std::error_code error;
    const uint64_t size = fs::file_size(path, error);
    return !error && size == file.m_size;
}

/** `progress` gets the bytes that are done. */
void CopyFile(const GameFile& file, const std::string& path, const std::atomic<bool>* pStop,
              const std::function<void(uint64_t)>& progress) {
    if (IsCopied(file, path)) {
        return;
    }
    const SourcePtr source = file.m_open();
    MakeFolders(fs::path(path).parent_path().string());
    const std::string unfinished = path + ".new";
    std::FILE* const pFile = std::fopen(unfinished.c_str(), "wb");
    if (pFile == nullptr) {
        throw WriteError(unfinished, errno);
    }
    try {
        Buffer part(8 << 20);
        for (uint64_t at = 0; at < source->Size(); at += part.Size()) {
            if (pStop != nullptr && pStop->load()) {
                throw Stopped();
            }
            const auto size = static_cast<size_t>(std::min<uint64_t>(part.Size(), source->Size() - at));
            source->Read(at, part.Data(), size);
            if (std::fwrite(part.Data(), 1, size, pFile) != size) {
                throw WriteError(unfinished, errno);
            }
            progress(at + size);
        }
        if (std::fflush(pFile) != 0 || fsync(fileno(pFile)) != 0) {
            throw WriteError(unfinished, errno);
        }
    } catch (...) {
        std::fclose(pFile);
        unlink(unfinished.c_str());
        throw;
    }
    if (std::fclose(pFile) != 0 || std::rename(unfinished.c_str(), path.c_str()) != 0) {
        throw WriteError(path, errno);
    }
}

void InstallSounds(const GameSource& source, const InstallPlace& place, const InstallOptions& options, Reporter& reporter) {
    reporter.Begin(InstallStep::kSounds, 1);
    const GameFile& banks = *source.Find(kSoundBanks);
    CheckConnected(place);
    CopyFile(banks, place.m_game + "/" + kSoundBanks, options.m_pStop, [&](uint64_t done) {
        reporter.Advance(0, static_cast<double>(done) / static_cast<double>(banks.m_size));
    });
    reporter.Advance(1, 1.0);
}

void InstallMovies(const GameSource& source, const InstallPlace& place, const InstallTools& tools, const InstallOptions& options,
                   Reporter& reporter) {
    const std::vector<const GameFile*> movies = FindMovies(source);
    reporter.Begin(InstallStep::kMovies, movies.size());
    if (!place.m_movies.empty()) {
        MakeFolders(place.m_movies);
    }
    uint64_t bytes = 1;
    for (const GameFile* const pMovie : movies) {
        bytes += pMovie->m_size;
    }
    std::atomic<uint64_t> doneBytes{0};
    std::atomic<size_t> count{0};
    RunParallel(movies.size(), tools.m_movieThreads, options.m_pStop, [&](size_t i) {
        const std::string path = GetMoviePath(place, *movies[i]);
        CheckConnected(place);
        if (place.m_movies.empty()) {
            CopyFile(*movies[i], path, options.m_pStop, [](uint64_t) {});
        } else if (!Exists(path)) {
            try {
                tools.m_convertMovie(movies[i]->m_open(), path, options.m_pStop);
            } catch (const Stopped&) {
                throw;
            } catch (const Error& e) {
                throw Error(movies[i]->m_path + ": " + e.what());
            }
        }
        const uint64_t done = doneBytes += movies[i]->m_size;
        reporter.Advance(++count, static_cast<double>(done) / static_cast<double>(bytes));
    });
}

/** The effects in assets.rpf, from the disc or converted: they are the same. */
void InstallEffects(const SourcePtr& archive, const InstallPlace& place, const InstallTools& tools, const InstallOptions& options,
                    Reporter& reporter) {
    std::vector<Buffer> effects;
    for (const ArchiveFile& file : ListArchive(archive, "assets/assets.rpf")) {
        if (EndsWith(file.m_path, ".fxc")) {
            effects.push_back(file.Read());
        }
    }
    CompileShaders(effects, place.m_shaders, tools, options.m_pStop, [&reporter](size_t count, size_t total) {
        if (count == 0) {
            reporter.Begin(InstallStep::kShaders, total);
        } else {
            reporter.Advance(count, static_cast<double>(count) / static_cast<double>(total));
        }
    });
    ReplaceFile(place.m_shaders + "/complete", std::string());
}

/** Reads the index of each archive and looks at the other files. */
void Verify(const GameSource& source, const InstallPlace& place) {
    for (const char* const pName : kArchives) {
        const std::string map = place.m_archives + "/" + ToLower(pName) + ".map";
        const MappedArchive archive = OpenMappedArchive(place.m_archives, map);
        const size_t count = ListArchive(archive.m_source, ToLower(pName)).size();
        const size_t wanted = ListArchive(source.Find(pName)->m_open(), ToLower(pName)).size();
        if (!IsMapCurrent(map) || count != wanted) {
            throw Error(std::string(pName) + " is not complete");
        }
    }
    for (const GameFile* const pMovie : FindMovies(source)) {
        const std::string path = GetMoviePath(place, *pMovie);
        if (place.m_movies.empty() ? !IsCopied(*pMovie, path) : !Exists(path)) {
            throw Error(pMovie->m_path + " is missing");
        }
    }
}

/** Without movies and shaders to convert it is reading and writing that takes the time. What is there already takes none. */
StepEnds GetCopyEnds(const GameSource& source, const InstallPlace& place) {
    double steps[3] = {};
    for (const char* const pName : kArchives) {
        steps[0] += 2.3 * static_cast<double>(source.Find(pName)->m_size);      // they grow
    }
    const GameFile& banks = *source.Find(kSoundBanks);
    steps[1] = IsCopied(banks, place.m_game + "/" + kSoundBanks) ? 0.0 : 2.0 * static_cast<double>(banks.m_size);
    for (const GameFile* const pMovie : FindMovies(source)) {
        steps[2] += IsCopied(*pMovie, GetMoviePath(place, *pMovie)) ? 0.0 : 2.0 * static_cast<double>(pMovie->m_size);
    }
    const double all = (steps[0] + steps[1] + steps[2]) / 0.99;
    return {steps[0] / all, (steps[0] + steps[1]) / all, 0.99, 0.99, 1.0};
}

std::string GetRecord(const GameSource& source, const InstallPlace& place) {
    char text[256];
    std::snprintf(text, sizeof(text), "{\n  \"game\": \"545407DF\",\n  \"converter\": %u,\n  \"layouts\": \"%016llx\"", kConverterVersion,
                  static_cast<unsigned long long>(kTablesDigest));
    std::string record = text;
    if (place.m_movies.empty()) {
        for (const GameFile* const pMovie : FindMovies(source)) {
            record += ",\n  \"" + pMovie->m_path + "\": " + std::to_string(pMovie->m_size);
        }
    }
    return record + "\n}\n";
}

/** False if a movie is missing that installed.json names. Files that were copied by hand have no such list. */
bool HasMovies(const InstallPlace& place) {
    std::FILE* const pFile = std::fopen((place.m_root + "/installed.json").c_str(), "r");
    bool isThere = true;
    char line[512], path[256];
    for (unsigned long long size; pFile != nullptr && isThere && std::fgets(line, sizeof(line), pFile) != nullptr;) {
        if (std::sscanf(line, " \"%255[^\"]\": %llu", path, &size) == 2 && ToLower(path).compare(0, 7, "movies/") == 0) {
            std::error_code error;
            isThere = fs::file_size(place.m_game + "/" + path, error) == size && !error;
        }
    }
    if (pFile != nullptr) {
        std::fclose(pFile);
    }
    return isThere;
}

/** Puts the names in a folder on the disk. Not every system can do it, so an error does not count. */
void SyncFolder(const std::string& folder) {
    const int file = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (file >= 0) {
        fsync(file);
        close(file);
    }
}

/** Every new name has to be on the disk before the mark goes: else a power cut could leave neither. */
void SyncFolders(const GameSource& source, const InstallPlace& place) {
    std::vector<std::string> files = {place.m_game + "/" + kSoundBanks};
    for (const char* const pName : kArchives) {
        files.push_back(place.m_archives + "/" + ToLower(pName) + ".map");
    }
    for (const GameFile* const pMovie : FindMovies(source)) {
        files.push_back(GetMoviePath(place, *pMovie));
    }
    std::set<std::string> folders = {place.m_root};
    for (const std::string& file : files) {
        for (fs::path folder = fs::path(file).parent_path(); folder.string().size() > place.m_root.size(); folder = folder.parent_path()) {
            folders.insert(folder.string());
        }
    }
    for (const std::string& folder : folders) {
        SyncFolder(folder);
    }
}

}  // namespace

void RunParallel(size_t count, int threads, const std::atomic<bool>* pStop, const std::function<void(size_t)>& work) {
    std::atomic<size_t> next{0};
    std::atomic<bool> isOver{false};
    std::mutex lock;
    std::exception_ptr problem;
    const auto run = [&] {
        try {
            for (size_t i; !isOver.load() && (i = next++) < count;) {
                if (pStop != nullptr && pStop->load()) {
                    throw Stopped();
                }
                work(i);
            }
        } catch (...) {
            const std::lock_guard<std::mutex> guard(lock);
            if (problem == nullptr) {
                problem = std::current_exception();
            }
            isOver = true;
        }
    };
    std::vector<std::thread> others;
    for (size_t i = 1; i < static_cast<size_t>(std::max(threads, 1)) && i < count; ++i) {
        others.emplace_back(run);
    }
    run();
    for (std::thread& thread : others) {
        thread.join();
    }
    if (problem != nullptr) {
        std::rethrow_exception(problem);
    }
}

void CompileShaders(const std::vector<Buffer>& effects, const std::string& folder, const InstallTools& tools,
                    const std::atomic<bool>* pStop, const std::function<void(size_t count, size_t total)>& done) {
    std::vector<ConsoleShader> shaders;
    std::set<std::string> names;
    size_t finished = 0;
    for (const Buffer& effect : effects) {
        for (ConsoleShader& shader : FindShaders(effect)) {
            if (names.insert(shader.m_name).second) {
                if (tools.m_hasShader(shader.m_name, folder)) {
                    ++finished;
                } else {
                    shaders.push_back(std::move(shader));
                }
            }
        }
    }
    done(0, names.size());
    if (finished != 0) {
        done(finished, names.size());
    }
    MakeFolders(folder);
    std::atomic<size_t> count{finished};
    RunParallel(shaders.size(), tools.m_shaderThreads, pStop, [&](size_t i) {
        const std::string reason = tools.m_compileShader(shaders[i].m_name, TranslateShader(shaders[i]), folder);
        if (!reason.empty()) {
            throw Error("the shader " + shaders[i].m_name + ": " + reason);
        }
        done(++count, names.size());
    });
}

InstallState GetInstallState(const InstallPlace& place, bool hasShaders, std::string* pReason) {
    const auto because = [pReason](const std::string& text, InstallState state) {
        if (pReason != nullptr) {
            *pReason = text;
        }
        return state;
    };
    std::string missing, outdated;      // the first of each
    bool hasAny = false;
    uint64_t end = 0;
    for (const char* const pName : kArchives) {
        const std::string map = place.m_archives + "/" + ToLower(pName) + ".map";
        if (!Exists(map)) {
            missing = missing.empty() ? map : missing;
        } else {
            hasAny = true;
            outdated = !IsMapCurrent(map, &end) && outdated.empty() ? map : outdated;
        }
    }
    const std::string sounds = place.m_game + "/" + kSoundBanks;
    const bool hasSounds = Exists(sounds);
    std::error_code error;
    const uint64_t stored = fs::file_size(place.m_archives + "/store.bin", error);
    if (Exists(UnfinishedMark(place))) {
        return because("an installation was begun and not finished", InstallState::kUnfinished);
    }
    if (missing.empty() && (error || stored < end)) {
        return because(place.m_archives + "/store.bin is " + (error ? "missing" : "too short"), InstallState::kUnfinished);
    }
    if (place.m_movies.empty() && !HasMovies(place)) {
        return because("a movie is missing", InstallState::kUnfinished);
    }
    if (!outdated.empty()) {
        return because(outdated + " is damaged or of another version of this program", InstallState::kOutdated);
    }
    if (!missing.empty() || !hasSounds) {
        return because(hasAny || hasSounds || !error ? (missing.empty() ? sounds : missing) + " is missing" : "", InstallState::kNothing);
    }
    try {
        RpfArchive(OpenFile(sounds), sounds);       // throws if a part of it is not there
    } catch (const Error& e) {
        return because(e.what(), InstallState::kUnfinished);
    }
    return hasShaders || place.m_shaders.empty() || Exists(place.m_shaders + "/complete") ? InstallState::kReady : InstallState::kNeedsShaders;
}

uint64_t GetInstalledSize(const InstallPlace& place) {
    uint64_t size = 0;
    for (const std::string& folder : {place.m_archives, place.m_movies, place.m_shaders, place.m_game}) {
        std::error_code error;
        for (fs::recursive_directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            std::error_code ignored;
            if (it->is_regular_file(ignored)) {
                size += it->file_size(ignored);
            }
        }
    }
    return size;
}

uint64_t GetMissingSize(const GameSource& source, const InstallPlace& place) {
    std::error_code error;
    const uint64_t stored = fs::file_size(place.m_archives + "/store.bin", error);
    uint64_t size = error ? kArchivesSize : kArchivesSize - std::min(stored, kArchivesSize);
    std::vector<const GameFile*> copies = FindMovies(source);
    copies.push_back(source.Find(kSoundBanks));
    for (const GameFile* const pFile : copies) {
        const std::string path = place.m_game + "/" + pFile->m_path;
        const uint64_t begun = fs::file_size(path + ".new", error);     // is written again in the same place
        size += IsCopied(*pFile, path) ? 0 : pFile->m_size - (error ? 0 : std::min(begun, pFile->m_size));
    }
    return size;
}

std::unique_ptr<AssetStore> ConvertArchives(const GameSource& source, const std::string& folder, const ConvertOptions& options,
                     const std::function<void(size_t files, uint64_t bytes)>& begin) {
    struct Archive {
        const char*              m_pName;
        SourcePtr                m_source;
        std::vector<ArchiveFile> m_files;
    };
    std::vector<Archive> archives;
    uint64_t bytes = 0;
    size_t files = 0;
    for (const char* const pName : kArchives) {
        const SourcePtr archive = source.Find(pName)->m_open();
        archives.push_back({pName, archive, ListArchive(archive, ToLower(pName))});
        for (const ArchiveFile& file : archives.back().m_files) {
            bytes += file.m_stored->Size();
        }
        files += archives.back().m_files.size();
    }
    begin(files, bytes);
    auto store = std::make_unique<AssetStore>(folder);
    for (Archive& archive : archives) {
        ConvertFiles(*store, archive.m_files, options);
        BuildParts parts;
        parts.m_find = [&store](const std::string& path) { return store->Find(path); };
        BuildArchive(*store, archive.m_source, archive.m_pName, parts);
        archive.m_files.clear();
    }
    return store;
}

void Install(const GameSource& source, const InstallPlace& place, const InstallTools& tools, const InstallOptions& options) {
    ReplaceFile(UnfinishedMark(place), "The game is not completely installed. It goes on at the next start.\n");
    SyncFolder(place.m_root);
    unlink((place.m_root + "/installed.json").c_str());
    Reporter reporter(options, place.m_movies.empty() ? GetCopyEnds(source, place) : kUsualEnds);
    const std::unique_ptr<AssetStore> store = InstallArchives(source, place, tools, options, reporter);
    InstallSounds(source, place, options, reporter);
    InstallMovies(source, place, tools, options, reporter);
    if (!place.m_shaders.empty()) {
        InstallEffects(source.Find(kArchives[0])->m_open(), place, tools, options, reporter);
    }
    reporter.Begin(InstallStep::kFinish, 1);
    Verify(source, place);
    ReplaceFile(place.m_root + "/installed.json", GetRecord(source, place));
    SyncFolders(source, place);
    unlink(UnfinishedMark(place).c_str());
    reporter.Advance(1, 1.0);
}

void InstallShaders(const InstallPlace& place, const InstallTools& tools, const InstallOptions& options) {
    Reporter reporter(options);
    const MappedArchive archive = OpenMappedArchive(place.m_archives, place.m_archives + "/" + kArchives[0] + ".map");
    InstallEffects(archive.m_source, place, tools, options, reporter);
}

}  // namespace installer
