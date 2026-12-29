/**
 * gl_hd_textures.cpp — larger textures instead of those of the game, for HOST_SETTING_HD_TEXTURES
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. tools/assets/hd_textures.py makes the pack from the player's own disc and describes the
 * two files; without them nothing happens here. A texture is found by its contents, as soon as the game has read its file. A
 * thread reads the larger one, and it is copied to OpenGL in parts: many for each picture of the loading screen, few while
 * somebody plays. Until all of it is there the original is on the screen. What a match has loaded stays for the next one,
 * until something else needs the room. With the setting off the pack stays closed and the larger ones take no memory.
 *
 * The library for the console has a thread of its own for the commands. A call that gives something back, or that reads from
 * the memory of the program, waits until that thread has done all commands before it. So nothing like that may stand between
 * the drawing calls of a match: CopyHdTextures comes right after a picture was shown, when no command is left, and what it
 * copies then goes through buffers of OpenGL. A new texture is all that one picture gets, because the library clears its memory.
 */
#include "platform/platform.h"

#if TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5

#include "platform/opengl/gl_objects.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include "game/data/gd_game_data.hpp"
#include "game/pong_shell.hpp"
#include "platform/app_files.hpp"
#include "platform/host_settings.h"

#if TT_PLATFORM_PS5
extern "C" int64_t sceKernelGetDirectMemorySize(void);
extern "C" int32_t sceKernelAvailableDirectMemorySize(int64_t start, int64_t end, size_t alignment, int64_t* pPlace,
                                                      size_t* pSize);
#endif

namespace opengl {

namespace {

// The library for the console knows no compressed formats. It would unpack the blocks as well, while the game waits, and keep
// them besides. So the thread does it.
constexpr bool   kUnpacks = TT_PLATFORM_PS5 != 0;
constexpr size_t kMostMemory = (kUnpacks ? 3072u : 1024u) * size_t{1 << 20};    // for the larger textures
constexpr size_t kMostRead = 96u << 20;                     // read and not yet copied
constexpr double kLongestHold = 5.0;                        // seconds that the end of a loading screen can wait
constexpr uint32_t kNotSeen = 600;                          // pictures after which a texture can go if there is no room

/** What one picture may copy. After each part there is a look at the clock. */
struct Limit {
    size_t   m_part;          // bytes
    uint32_t m_count;         // parts
    double   m_time;          // seconds
};
constexpr uint32_t kBufferCount = 2;
constexpr Limit kInPlay = {1u << 20, kBufferCount, 0.0015};
constexpr Limit kInLoading = {4u << 20, 64, 0.02};
constexpr size_t kMostAsked = 1u << 20;                     // bytes of originals that one picture can ask about

constexpr size_t kStackSize = 0x40000;
constexpr size_t kBlockBytes = 16;
constexpr int    kLetters = 1;                    // m_kind: white, only the alpha counts

struct IndexHead {
    char     m_magic[4];
    uint32_t m_version, m_count, m_unused;
};

struct IndexEntry {
    uint64_t m_hash;
    uint16_t m_width, m_height;                   // of the original
    uint8_t  m_format, m_doublings, m_levelCount, m_kind;
    uint64_t m_offset;
    uint32_t m_size, m_rank;                      // 0: what a player sees closest
};
static_assert(sizeof(IndexEntry) == 32);

enum class Step {
    kIdle,          // nobody wants it, there is no room for it, or it cannot be read
    kWaiting,
    kReading,       // the thread has it
    kCopying,       // its levels are in m_pData
    kReady,
};

struct Larger : HdTexture {
    IndexEntry m_entry;
    // Only the thread of the renderer
    GLuint     m_name;
    uint32_t   m_level, m_row;                    // the next to copy, m_row in blocks
    size_t     m_place;
    bool       m_isChecked;                       // OpenGL had memory for it
    // Under m_mutex
    GLint      m_swizzle[4];
    Step       m_step;
    bool       m_isBroken, m_hasNoRoom;
    uint8_t*   m_pData;
};

/** For the log. Times in seconds. */
struct Report {
    double m_start, m_longestPart, m_longestPicture, m_longestNew;
    int    m_count;
    size_t m_bytes;
};

struct State {
    std::atomic<bool>       m_isOpen;             // m_textures is complete
    std::atomic<bool>       m_isOn;
    std::atomic<uint32_t>   m_picture;            // counts the calls of UpdateHdTextures
    int                     m_file;
    std::vector<Larger>     m_textures;           // sorted by m_hash; stays as it is, so there can be pointers to them
    std::mutex              m_mutex;
    std::condition_variable m_changed;
    int                     m_missingCount;       // in the steps from kWaiting to kCopying
    size_t                  m_mostMemory, m_usedMemory;
    size_t                  m_readMemory;         // of the textures in the steps kReading and kCopying
    std::deque<std::shared_ptr<HdQuestion>> m_questions;
    // Only the thread of the renderer
    bool                    m_wasLoading;
    uint32_t                m_loadStart;          // the picture with which the last loading screen began
    size_t                  m_askedBytes;         // by this picture
    GLuint                  m_buffers[kBufferCount];        // for what is copied in play, on the console
    uint8_t*                m_pBuffers[kBufferCount];
    Report                  m_report;
};

// Never destroyed: the thread still reads while the static objects go away.
State& s_state = *new State();

uint32_t GetEdge(uint32_t edge, uint32_t level) { return std::max(edge >> level, 1u); }

uint32_t GetBlockCount(uint32_t edge) { return (edge + 3) / 4; }

uint32_t GetTexelBytes(const IndexEntry& entry) { return entry.m_kind == kLetters ? 1 : 4; }

/** Of one row of blocks, as OpenGL gets it. */
size_t GetRowBytes(const IndexEntry& entry, uint32_t level) {
    const uint32_t blockCount = GetBlockCount(GetEdge(entry.m_width << entry.m_doublings, level));
    return blockCount * (kUnpacks ? 16 * GetTexelBytes(entry) : kBlockBytes);
}

/** Of all levels, as OpenGL gets them. */
size_t GetSize(const IndexEntry& entry) {
    size_t size = 0;
    for (uint32_t level = 0; level < entry.m_levelCount; ++level) {
        size += GetRowBytes(entry, level) * GetBlockCount(GetEdge(entry.m_height << entry.m_doublings, level));
    }
    return size;
}

/**
 * What the texture needs. The library for the console could also draw to each texture with these formats, so it keeps the first
 * level a second time, in squares of 64 KB.
 */
size_t GetMemory(const IndexEntry& entry) {
    if (!kUnpacks) {
        return GetSize(entry);
    }
    const uint32_t edge = GetTexelBytes(entry) == 1 ? 256 : 128;
    const auto getCount = [edge](uint32_t length) { return static_cast<size_t>((length + edge - 1) / edge); };
    return GetSize(entry) + getCount(entry.m_width << entry.m_doublings) * getCount(entry.m_height << entry.m_doublings) * 0x10000;
}

bool IsValid(const IndexEntry& entry) {
    if (entry.m_doublings > 3 || entry.m_levelCount == 0 || entry.m_levelCount > 15) {
        return false;
    }
    size_t blockCount = 0;
    for (uint32_t level = 0; level < entry.m_levelCount; ++level) {
        blockCount += static_cast<size_t>(GetBlockCount(GetEdge(entry.m_width << entry.m_doublings, level))) *
                      GetBlockCount(GetEdge(entry.m_height << entry.m_doublings, level));
    }
    const uint32_t longest = std::max(entry.m_width, entry.m_height) << entry.m_doublings;
    return longest <= 8192 && longest >> (entry.m_levelCount - 1) != 0 && blockCount * kBlockBytes == entry.m_size;
}

double GetTime() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool Read(void* pTo, size_t size, uint64_t offset) {
    auto* const pBytes = static_cast<uint8_t*>(pTo);
    for (size_t done = 0; done < size;) {
        const ssize_t count = pread(s_state.m_file, pBytes + done, size - done, static_cast<off_t>(offset + done));
        if (count <= 0) {
            return false;
        }
        done += static_cast<size_t>(count);
    }
    return true;
}

// ── Blocks of BC7 ────────────────────────────────────────────────────────────────────────────────────────────────────

/** Its bits from the lowest one up. */
struct BitReader {
    uint64_t m_low, m_high;

    uint32_t Take(uint32_t count) {
        const auto bits = static_cast<uint32_t>(m_low & ((1u << count) - 1));
        m_low = m_low >> count | m_high << (64 - count);
        m_high >>= count;
        return bits;
    }
};

/** Only the modes 5 and 6, there are no others in the pack. */
void UnpackBlock(const uint8_t* pBlock, uint8_t (&texels)[16][4]) {
    static const uint8_t kFour[4] = {0, 21, 43, 64};
    static const uint8_t kSixteen[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    const auto mix = [](uint32_t first, uint32_t last, uint32_t weight) {
        return static_cast<uint8_t>((first * (64 - weight) + last * weight + 32) >> 6);
    };
    BitReader bits;
    std::memcpy(&bits, pBlock, sizeof(bits));
    uint32_t ends[4][2];
    if ((pBlock[0] & 0x3F) == 0x20) {
        bits.Take(8);
        for (int part = 0; part < 3; ++part) {
            for (uint32_t& end : ends[part]) {
                end = bits.Take(7);
                end = end << 1 | end >> 6;
            }
        }
        ends[3][0] = bits.Take(8);
        ends[3][1] = bits.Take(8);
        for (int i = 0; i < 16; ++i) {
            const uint32_t weight = kFour[bits.Take(i == 0 ? 1 : 2)];
            for (int part = 0; part < 3; ++part) {
                texels[i][part] = mix(ends[part][0], ends[part][1], weight);
            }
        }
        for (int i = 0; i < 16; ++i) {
            texels[i][3] = mix(ends[3][0], ends[3][1], kFour[bits.Take(i == 0 ? 1 : 2)]);
        }
        return;
    }
    bits.Take(7);
    for (auto& part : ends) {
        part[0] = bits.Take(7) << 1;
        part[1] = bits.Take(7) << 1;
    }
    const uint32_t lowest[2] = {bits.Take(1), bits.Take(1)};
    for (int i = 0; i < 16; ++i) {
        const uint32_t weight = kSixteen[bits.Take(i == 0 ? 3 : 4)];
        for (int part = 0; part < 4; ++part) {
            texels[i][part] = mix(ends[part][0] | lowest[0], ends[part][1] | lowest[1], weight);
        }
    }
}

/** Rows of whole blocks, also where the texture ends inside of one; GL_UNPACK_ROW_LENGTH jumps over the rest. */
void Unpack(const IndexEntry& entry, const uint8_t* pBlocks, uint8_t* pOut) {
    const uint32_t texelBytes = GetTexelBytes(entry);
    for (uint32_t level = 0; level < entry.m_levelCount; ++level) {
        const uint32_t wide = GetBlockCount(GetEdge(entry.m_width << entry.m_doublings, level));
        const uint32_t high = GetBlockCount(GetEdge(entry.m_height << entry.m_doublings, level));
        const size_t rowBytes = GetRowBytes(entry, level);
        for (uint32_t y = 0; y < high; ++y, pOut += rowBytes) {
            for (uint32_t x = 0; x < wide; ++x, pBlocks += kBlockBytes) {
                uint8_t texels[16][4];
                UnpackBlock(pBlocks, texels);
                for (uint32_t row = 0; row < 4; ++row) {
                    uint8_t* const pRow = pOut + row * rowBytes / 4 + static_cast<size_t>(x) * 4 * texelBytes;
                    if (texelBytes == 4) {
                        std::memcpy(pRow, texels[row * 4], 16);
                    } else {
                        for (uint32_t i = 0; i < 4; ++i) {
                            pRow[i] = texels[row * 4 + i][3];
                        }
                    }
                }
            }
        }
    }
}

// ── The thread that reads ────────────────────────────────────────────────────────────────────────────────────────────

/** Null if it cannot be read. */
uint8_t* ReadLevels(const IndexEntry& entry) {
    auto* const pBlocks = static_cast<uint8_t*>(std::malloc(entry.m_size));
    if (pBlocks == nullptr || !Read(pBlocks, entry.m_size, entry.m_offset)) {
        std::free(pBlocks);
        return nullptr;
    }
    if (!kUnpacks) {
        return pBlocks;
    }
    auto* const pTexels = static_cast<uint8_t*>(std::malloc(GetSize(entry)));
    if (pTexels != nullptr) {
        Unpack(entry, pBlocks, pTexels);
    }
    std::free(pBlocks);
    return pTexels;
}

bool IsMissing(Step step) { return step == Step::kWaiting || step == Step::kReading || step == Step::kCopying; }

/** Under m_mutex. */
void SetStep(Larger& texture, Step step) {
    s_state.m_missingCount += static_cast<int>(IsMissing(step)) - static_cast<int>(IsMissing(texture.m_step));
    texture.m_step = step;
}

/** The closest one, and of those the next in the file. Null if there is none. Under m_mutex. */
Larger* FindFirst(Step step) {
    Larger* pFirst = nullptr;
    const auto isBefore = [](const IndexEntry& a, const IndexEntry& b) {
        return a.m_rank != b.m_rank ? a.m_rank < b.m_rank : a.m_offset < b.m_offset;
    };
    for (Larger& texture : s_state.m_textures) {
        if (texture.m_step == step && (pFirst == nullptr || isBefore(texture.m_entry, pFirst->m_entry))) {
            pFirst = &texture;
        }
    }
    return pFirst;
}

/** One larger than the limit must also go through, alone. Under m_mutex. */
bool HasRoom(const Larger& texture) {
    return s_state.m_usedMemory + GetMemory(texture.m_entry) <= s_state.m_mostMemory &&
           (s_state.m_readMemory == 0 || s_state.m_readMemory + GetSize(texture.m_entry) <= kMostRead);
}

void* RunReader(void*) {
    std::unique_lock<std::mutex> lock(s_state.m_mutex);
    for (;;) {
        Larger* pTexture = nullptr;
        s_state.m_changed.wait(lock, [&pTexture] {
            pTexture = FindFirst(Step::kWaiting);
            return !s_state.m_questions.empty() || (pTexture != nullptr && HasRoom(*pTexture));
        });
        if (!s_state.m_questions.empty()) {
            const std::shared_ptr<HdQuestion> pQuestion = std::move(s_state.m_questions.front());
            s_state.m_questions.pop_front();
            lock.unlock();
            pQuestion->m_pLarger = UseHdTexture(pQuestion->m_width, pQuestion->m_height, pQuestion->m_dataFormat,
                                                pQuestion->m_swizzle, pQuestion->m_rows);
            pQuestion->m_isAnswered = true;
            lock.lock();
            continue;
        }
        SetStep(*pTexture, Step::kReading);
        s_state.m_usedMemory += GetMemory(pTexture->m_entry);
        s_state.m_readMemory += GetSize(pTexture->m_entry);
        lock.unlock();
        uint8_t* const pData = ReadLevels(pTexture->m_entry);
        lock.lock();
        pTexture->m_pData = pData;
        SetStep(*pTexture, Step::kCopying);
    }
}

void Open() {
    s_state.m_isOn = true;
    const std::string folder = std::string(appFiles_GetConvertedFolder()) + "/hd/";
    const int index = open((folder + "index.bin").c_str(), O_RDONLY | O_CLOEXEC);
    if (index < 0) {
        return;
    }
    IndexHead head{};
    std::vector<IndexEntry> entries;
    s_state.m_file = index;
    if (Read(&head, sizeof(head), 0) && std::memcmp(head.m_magic, "TTHD", 4) == 0 && head.m_version == 2 &&
        head.m_count <= 0x10000) {
        entries.resize(head.m_count);
        if (!Read(entries.data(), entries.size() * sizeof(IndexEntry), sizeof(head))) {
            entries.clear();
        }
    }
    close(index);
    s_state.m_file = open((folder + "textures.bin").c_str(), O_RDONLY | O_CLOEXEC);
    if (entries.empty() || s_state.m_file < 0) {
        std::fprintf(stderr, "[hd] the pack in %s cannot be read\n", folder.c_str());
        return;
    }
    pthread_t thread;
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kStackSize);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    std::unique_lock<std::mutex> lock(s_state.m_mutex);
    const bool isStarted = pthread_create(&thread, &attributes, RunReader, nullptr) == 0;
    pthread_attr_destroy(&attributes);
    if (!isStarted) {
        return;
    }
    entries.erase(std::remove_if(entries.begin(), entries.end(), [](const IndexEntry& entry) { return !IsValid(entry); }),
                  entries.end());
    s_state.m_textures = std::vector<Larger>(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        s_state.m_textures[i].m_entry = entries[i];
    }
    s_state.m_mostMemory = kMostMemory;
#if TT_PLATFORM_PS5
    constexpr size_t kFreeMemory = 3072u * size_t{1 << 20};    // for the pictures and buffers of the renderer
    int64_t place = 0;
    size_t free = 0;
    if (sceKernelAvailableDirectMemorySize(0, sceKernelGetDirectMemorySize(), 0x200000, &place, &free) == 0) {
        s_state.m_mostMemory = std::min(kMostMemory, free - std::min(free, kFreeMemory));
        std::fprintf(stderr, "[hd] %zu MB of memory are free\n", free >> 20);
    }
#endif
    std::fprintf(stderr, "[hd] a pack with %zu larger textures; at most %zu MB\n", s_state.m_textures.size(),
                 s_state.m_mostMemory >> 20);
    s_state.m_isOpen = !entries.empty();
}

/** By the first thread that asks with the setting on; others wait for it. */
void OpenOnce() {
    [[maybe_unused]] static const bool s_isDone = (Open(), true);
}

// ── The thread of the renderer ───────────────────────────────────────────────────────────────────────────────────────

/** The same as content_hash in tools/assets/hd_textures.py. */
uint64_t GetContentHash(const IndexEntry& size, const std::vector<uint8_t>& rows) {
    uint64_t sum = 0;
    for (size_t place = 0, number = 1; place < rows.size(); place += 8, ++number) {
        uint64_t word = 0;
        std::memcpy(&word, rows.data() + place, std::min<size_t>(rows.size() - place, 8));
        word = (word ^ number * 0x9E3779B97F4A7C15u) * 0xBF58476D1CE4E5B9u;
        word = (word ^ word >> 32) * 0x94D049BB133111EBu;
        sum += word ^ word >> 29;
    }
    return (sum ^ (static_cast<uint64_t>(size.m_width) << 40 | static_cast<uint64_t>(size.m_height) << 20 | size.m_format)) *
           0xD6E8FEB86659FD93u;
}

/** Not while the thread has it. Under m_mutex. */
void Drop(Larger& texture) {
    if (texture.m_step == Step::kCopying || texture.m_step == Step::kReady) {
        s_state.m_usedMemory -= GetMemory(texture.m_entry);
        s_state.m_readMemory -= texture.m_step == Step::kCopying ? GetSize(texture.m_entry) : 0;
    }
    glDeleteTextures(1, &texture.m_name);
    texture.m_name = texture.m_shownName = 0;
    std::free(texture.m_pData);
    texture.m_pData = nullptr;
    SetStep(texture, Step::kIdle);
}

/** What was not drawn lately, of the farthest kind first. While the game loads, all that it has asked for stays. */
Larger* FindUnused(bool isLoading) {
    const uint32_t picture = s_state.m_picture;
    Larger* pUnused = nullptr;
    for (Larger& texture : s_state.m_textures) {
        const uint32_t last = texture.m_lastPicture;
        if (texture.m_step != Step::kReady || (last >= s_state.m_loadStart && (isLoading || last + kNotSeen >= picture))) {
            continue;
        }
        if (pUnused == nullptr || texture.m_entry.m_rank > pUnused->m_entry.m_rank ||
            (texture.m_entry.m_rank == pUnused->m_entry.m_rank && last < pUnused->m_lastPicture)) {
            pUnused = &texture;
        }
    }
    return pUnused;
}

/** Asks for what is drawn and is not there. Then the next that waits gets its room, or stays as it is in the game. */
void Decide(bool isLoading) {
    std::lock_guard<std::mutex> lock(s_state.m_mutex);
    const uint32_t picture = s_state.m_picture;
    if (picture % 32 == 0) {
        for (Larger& texture : s_state.m_textures) {
            if (texture.m_step == Step::kIdle && !texture.m_isBroken && !texture.m_hasNoRoom &&
                texture.m_lastPicture != 0 && texture.m_lastPicture + 32 >= picture) {
                SetStep(texture, Step::kWaiting);
            }
        }
    }
    while (Larger* const pNext = s_state.m_missingCount != 0 ? FindFirst(Step::kWaiting) : nullptr) {
        if (s_state.m_usedMemory + GetMemory(pNext->m_entry) <= s_state.m_mostMemory) {
            break;
        }
        if (Larger* const pUnused = FindUnused(isLoading)) {
            Drop(*pUnused);
        } else {
            SetStep(*pNext, Step::kIdle);
            pNext->m_hasNoRoom = true;
        }
    }
    s_state.m_changed.notify_one();
}

/** Without contents. */
void Create(Larger& texture) {
    const IndexEntry& entry = texture.m_entry;
    const bool isLetters = kUnpacks && entry.m_kind == kLetters;
    texture.m_level = texture.m_row = 0;
    texture.m_place = 0;
    texture.m_isChecked = false;
    glCreateTextures(GL_TEXTURE_2D, 1, &texture.m_name);
    glTextureStorage2D(texture.m_name, entry.m_levelCount,
                       !kUnpacks ? GL_COMPRESSED_RGBA_BPTC_UNORM : isLetters ? GL_R8 : GL_RGBA8,
                       static_cast<GLsizei>(entry.m_width << entry.m_doublings),
                       static_cast<GLsizei>(entry.m_height << entry.m_doublings));
    GLint swizzle[4];
    for (int part = 0; part < 4; ++part) {
        const GLint from = texture.m_swizzle[part];
        swizzle[part] = !isLetters || from == GL_ZERO ? from : from == GL_ALPHA ? GL_RED : GL_ONE;
    }
    glTextureParameteriv(texture.m_name, GL_TEXTURE_SWIZZLE_RGBA, swizzle);
}

bool HasMemory(Larger& texture) {
    if (!texture.m_isChecked) {
        GLint hasMemory = 0;
        glGetTextureParameteriv(texture.m_name, GL_TEXTURE_IMMUTABLE_FORMAT, &hasMemory);
        texture.m_isChecked = hasMemory != 0;
    }
    return texture.m_isChecked;
}

/** One for each part of a picture, so the last picture has done with it. All at once, before the first copy. */
void CreateBuffers() {
    const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glCreateBuffers(kBufferCount, s_state.m_buffers);
    for (uint32_t part = 0; part < kBufferCount; ++part) {
        glNamedBufferStorage(s_state.m_buffers[part], kInPlay.m_part, nullptr, flags);
        s_state.m_pBuffers[part] =
            static_cast<uint8_t*>(glMapNamedBufferRange(s_state.m_buffers[part], 0, kInPlay.m_part, flags));
    }
}

/** Of the next rows of blocks. buffer: 0, or one with room for most bytes at pBuffer. */
void CopyPart(Larger& texture, size_t most, GLuint buffer, uint8_t* pBuffer) {
    const IndexEntry& entry = texture.m_entry;
    const uint32_t width = entry.m_width << entry.m_doublings;
    const uint32_t height = entry.m_height << entry.m_doublings;
    const GLenum format = entry.m_kind == kLetters ? GL_RED : GL_RGBA;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (buffer != 0) {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer);
    }
    for (size_t copied = 0; texture.m_level < entry.m_levelCount;) {
        const uint32_t levelWidth = GetEdge(width, texture.m_level);
        const uint32_t levelHeight = GetEdge(height, texture.m_level);
        const size_t rowBytes = GetRowBytes(entry, texture.m_level);
        const uint32_t rest = GetBlockCount(levelHeight) - texture.m_row;
        const uint32_t count = std::min(rest, static_cast<uint32_t>((most - copied) / rowBytes));
        if (count == 0) {
            break;
        }
        const auto level = static_cast<GLint>(texture.m_level);
        const auto y = static_cast<GLint>(texture.m_row * 4);
        const auto wide = static_cast<GLsizei>(levelWidth);
        const auto high = static_cast<GLsizei>(std::min(count * 4, levelHeight - texture.m_row * 4));
        const size_t bytes = rowBytes * count;
        const uint8_t* const pFrom = texture.m_pData + texture.m_place;
        if (!kUnpacks) {
            glCompressedTextureSubImage2D(texture.m_name, level, 0, y, wide, high, GL_COMPRESSED_RGBA_BPTC_UNORM,
                                          static_cast<GLsizei>(bytes), pFrom);
        } else {
            if (buffer != 0) {
                std::memcpy(pBuffer + copied, pFrom, bytes);
            }
            glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(GetBlockCount(levelWidth) * 4));
            glTextureSubImage2D(texture.m_name, level, 0, y, wide, high, format, GL_UNSIGNED_BYTE,
                                buffer != 0 ? reinterpret_cast<const void*>(copied) : pFrom);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        }
        texture.m_place += bytes;
        copied += bytes;
        texture.m_row += count;
        if (count == rest) {
            texture.m_row = 0;
            ++texture.m_level;
        }
    }
    if (buffer != 0) {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    }
}

/** The one that is begun, else the closest. Null if there is none. */
Larger* FindNext() {
    std::lock_guard<std::mutex> lock(s_state.m_mutex);
    if (s_state.m_readMemory == 0) {
        return nullptr;
    }
    const auto isBegun = [](const Larger& texture) { return texture.m_step == Step::kCopying && texture.m_name != 0; };
    const auto found = std::find_if(s_state.m_textures.begin(), s_state.m_textures.end(), isBegun);
    return found != s_state.m_textures.end() ? &*found : FindFirst(Step::kCopying);
}

/** False if nothing was there to copy. */
bool CopyAll(const Limit& limit, bool isInPlay) {
    const double start = GetTime();
    double now = start;
    uint32_t part = 0;
    bool isNew = false;
    while (part < limit.m_count && now - start < limit.m_time && !(isInPlay && isNew)) {
        Larger* const pTexture = FindNext();
        if (pTexture == nullptr) {
            break;
        }
        Larger& texture = *pTexture;
        Report& report = s_state.m_report;
        isNew = texture.m_name == 0 && texture.m_pData != nullptr;
        if (isNew) {
            if (isInPlay && part != 0) {
                break;                              // it would wait for the parts before it
            }
            Create(texture);
        }
        // In play a new one is looked at with the next picture, when the library has made it.
        const bool isGood = texture.m_pData != nullptr && ((isInPlay && isNew) || HasMemory(texture));
        if (isNew) {
            report.m_longestNew = std::max(report.m_longestNew, GetTime() - now);
        }
        if (isGood && !(isInPlay && isNew)) {
            uint8_t* const pBuffer = kUnpacks && isInPlay ? s_state.m_pBuffers[part] : nullptr;
            CopyPart(texture, limit.m_part, pBuffer != nullptr ? s_state.m_buffers[part] : 0, pBuffer);
            ++part;
        }
        const double time = GetTime();
        report.m_longestPart = std::max(report.m_longestPart, time - now);
        now = time;
        std::lock_guard<std::mutex> lock(s_state.m_mutex);
        if (!isGood) {
            texture.m_isBroken = true;
            Drop(texture);
        } else if (texture.m_level == texture.m_entry.m_levelCount) {
            std::free(texture.m_pData);
            texture.m_pData = nullptr;
            SetStep(texture, Step::kReady);
            texture.m_shownName = texture.m_name;
            s_state.m_readMemory -= GetSize(texture.m_entry);
            ++report.m_count;
            report.m_bytes += GetMemory(texture.m_entry);
        }
        s_state.m_changed.notify_one();
    }
    s_state.m_report.m_longestPicture = std::max(s_state.m_report.m_longestPicture, now - start);
    return part != 0;
}

int GetMissingCount() {
    std::lock_guard<std::mutex> lock(s_state.m_mutex);
    return s_state.m_missingCount;
}

/** The first picture after a loading screen waits a little for what is missing, but not if others wait for this player. */
void EndLoading() {
    const double end = GetTime();
    const int missing = GetMissingCount();
    while (!g_pGameData->IsOnlineMatch() && GetMissingCount() != 0 && GetTime() - end < kLongestHold) {
        Decide(true);
        if (!CopyAll(kInLoading, false)) {
            usleep(1000);
        }
    }
    const Report& report = s_state.m_report;
    std::lock_guard<std::mutex> lock(s_state.m_mutex);
    const auto countIf = [](auto isCounted) {
        return static_cast<int>(std::count_if(s_state.m_textures.begin(), s_state.m_textures.end(), isCounted));
    };
    std::fprintf(stderr,
                 "[hd] end of the loading screen after %.1f s: %d textures ready, %zu MB in all; %d of them new, %zu MB; %d were "
                 "missing, waited %.2f s; %d come later, no room for %d, %d cannot be read; longest copy %.1f ms, longest new "
                 "texture %.1f ms\n",
                 end - report.m_start, countIf([](const Larger& texture) { return texture.m_step == Step::kReady; }),
                 s_state.m_usedMemory >> 20, report.m_count, report.m_bytes >> 20, missing, GetTime() - end, s_state.m_missingCount,
                 countIf([](const Larger& texture) { return texture.m_hasNoRoom; }),
                 countIf([](const Larger& texture) { return texture.m_isBroken; }), report.m_longestPart * 1000,
                 report.m_longestNew * 1000);
}

}  // namespace

bool WantsHdTextures() {
    if (hostSettings_Get(HOST_SETTING_HD_TEXTURES) == 0) {
        return false;
    }
    OpenOnce();
    return s_state.m_isOpen;
}

HdTexture* UseHdTexture(uint32_t width, uint32_t height, uint32_t dataFormat, const GLint* pSwizzle,
                        const std::vector<uint8_t>& rows) {
    OpenOnce();
    const auto isSameSize = [&](const Larger& larger) {
        const IndexEntry& entry = larger.m_entry;
        return entry.m_width == width && entry.m_height == height && entry.m_format == dataFormat;
    };
    if (std::none_of(s_state.m_textures.begin(), s_state.m_textures.end(), isSameSize)) {
        return nullptr;
    }
    IndexEntry wanted{};
    wanted.m_width = static_cast<uint16_t>(width);
    wanted.m_height = static_cast<uint16_t>(height);
    wanted.m_format = static_cast<uint8_t>(dataFormat);
    const uint64_t hash = GetContentHash(wanted, rows);
    const auto found = std::lower_bound(s_state.m_textures.begin(), s_state.m_textures.end(), hash,
                                        [](const Larger& larger, uint64_t value) { return larger.m_entry.m_hash < value; });
    if (found == s_state.m_textures.end() || found->m_entry.m_hash != hash || !isSameSize(*found)) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(s_state.m_mutex);
    // The order of the parts belongs to the texture of OpenGL. On the disc equal contents always have the same one.
    if (found->m_lastPicture != 0 && !std::equal(pSwizzle, pSwizzle + 4, found->m_swizzle)) {
        return nullptr;
    }
    std::copy_n(pSwizzle, 4, found->m_swizzle);
    MarkHdTexture(*found);
    if (s_state.m_isOn && found->m_step == Step::kIdle && !found->m_isBroken) {
        SetStep(*found, Step::kWaiting);
        s_state.m_changed.notify_one();
    }
    return &*found;
}

bool CanAskForHdTexture() { return s_state.m_askedBytes < kMostAsked; }

void AskForHdTexture(std::shared_ptr<HdQuestion> pQuestion) {
    s_state.m_askedBytes += pQuestion->m_rows.size();
    std::lock_guard<std::mutex> lock(s_state.m_mutex);
    s_state.m_questions.push_back(std::move(pQuestion));
    s_state.m_changed.notify_one();
}

void MarkHdTexture(HdTexture& texture) { texture.m_lastPicture = s_state.m_picture + 1; }

void UpdateHdTextures() {
    if (hostSettings_Get(HOST_SETTING_HD_TEXTURES) != 0) {
        OpenOnce();
    }
    if (!s_state.m_isOpen) {
        return;
    }
    s_state.m_askedBytes = 0;
    if (s_state.m_picture++ == 0) {
        s_state.m_report.m_start = GetTime();
    }
    const bool isOn = hostSettings_Get(HOST_SETTING_HD_TEXTURES) != 0;
    if (isOn != s_state.m_isOn) {
        std::lock_guard<std::mutex> lock(s_state.m_mutex);
        s_state.m_isOn = isOn;
        for (Larger& texture : s_state.m_textures) {
            texture.m_hasNoRoom = false;
        }
    }
    if (!isOn) {
        std::lock_guard<std::mutex> lock(s_state.m_mutex);
        if (s_state.m_usedMemory != 0 || s_state.m_missingCount != 0) {
            for (Larger& texture : s_state.m_textures) {
                if (texture.m_step != Step::kIdle && texture.m_step != Step::kReading) {
                    Drop(texture);
                }
            }
        }
        s_state.m_wasLoading = false;
        return;
    }
    const bool isLoading = g_pShell->m_currentState == GAME_STATE_LOADING;
    if (isLoading && !s_state.m_wasLoading) {
        std::lock_guard<std::mutex> lock(s_state.m_mutex);
        s_state.m_loadStart = s_state.m_picture;
        s_state.m_report = {};
        s_state.m_report.m_start = GetTime();
        for (Larger& texture : s_state.m_textures) {
            texture.m_hasNoRoom = false;
        }
    }
    Decide(isLoading);
    if (s_state.m_wasLoading && !isLoading) {
        EndLoading();
        s_state.m_report = {};
        s_state.m_report.m_start = GetTime();
    }
    s_state.m_wasLoading = isLoading;
    if (isLoading) {
        CopyAll(kInLoading, false);
    }
}

void CopyHdTextures() {
    if (!s_state.m_isOpen || !s_state.m_isOn || s_state.m_wasLoading) {
        return;
    }
    if (kUnpacks && s_state.m_buffers[0] == 0) {
        CreateBuffers();
    }
    CopyAll(kInPlay, true);
    Report& report = s_state.m_report;
    if (report.m_count != 0 && s_state.m_picture % 32 == 0 && GetMissingCount() == 0) {
        std::fprintf(stderr, "[hd] %d came later, %zu MB, the last after %.1f s; longest copy %.1f ms, in one picture %.1f ms\n",
                     report.m_count, report.m_bytes >> 20, GetTime() - report.m_start, report.m_longestPart * 1000,
                     report.m_longestPicture * 1000);
        report = {};
        report.m_start = GetTime();
    }
}

}  // namespace opengl

#endif  // TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5
