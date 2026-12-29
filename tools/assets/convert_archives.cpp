/**
 * convert_archives.cpp — converts the archives of the game for the systems without the installer's window
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. Built by the target convert_archives:
 *   convert_archives DISC_IMAGE_OR_FOLDER CONVERTED_FOLDER      converts, or goes on
 * The game finds them with TT_CONVERTED_PATH=CONVERTED_FOLDER. The sound banks stay on the disc; movies and shaders are not
 * converted here. Ctrl+C stops it; what is finished is kept for the next time.
 */
#include "installer/installation.hpp"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <thread>

static std::atomic<bool> s_isStopped{false};

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "convert_archives DISC_IMAGE_OR_FOLDER CONVERTED_FOLDER\n");
        return 2;
    }
    std::signal(SIGINT, [](int) { s_isStopped = true; });
    std::signal(SIGTERM, [](int) { s_isStopped = true; });
    try {
        const installer::GameSource source = installer::GameSource::Open(argv[1]);
        const installer::GameCheck check = installer::CheckGame(source);
        if (check.m_result != installer::CheckResult::kRight) {
            std::fprintf(stderr, "%s cannot be used (%d): %s\n", argv[1], static_cast<int>(check.m_result), check.m_detail.c_str());
            return 1;
        }
        if (installer::GetUnconfirmedSize(argv[2]) > installer::kMostUnconfirmed) {
            std::fprintf(stderr, "%s/store.bin has files that store.log does not name, so it cannot be continued. Nothing was changed.\n"
                         "Move or delete that folder to convert everything again.\n", argv[2]);
            return 1;
        }
        size_t failed = 0, count = 0;
        uint64_t bytes = 0, done = 0;
        int shown = 0;
        installer::ConvertOptions options;
        options.m_threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 4u));
        options.m_pStop = &s_isStopped;
        options.m_done = [&](uint64_t size, const std::string&) {
            done += size;
            const int part = static_cast<int>(done * 100 / bytes);
            if (part >= shown + 5) {
                shown = part;
                std::printf("%d%%\n", part);
                std::fflush(stdout);
            }
        };
        options.m_failed = [&failed](const std::string& path, const std::string& reason) {
            ++failed;
            std::printf("FAILED %s: %s\n", path.c_str(), reason.c_str());
        };
        installer::ConvertArchives(source, argv[2], options, [&](size_t files, uint64_t size) {
            count = files;
            bytes = size;
        });
        std::printf("%zu files, %zu failed\n", count, failed);
        return failed == 0 ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
