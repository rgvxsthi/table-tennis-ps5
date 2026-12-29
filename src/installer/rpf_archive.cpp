/**
 * rpf_archive.cpp — the archives of the game (RPF0)
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game.
 */
#include "installer/rpf_archive.hpp"

#include <algorithm>
#include <cstring>

#include <zlib.h>

namespace installer {

namespace {

constexpr uint32_t kFolderMark = 0x80;
constexpr size_t kEntrySize = 16;
constexpr int kDeepest = 32;
constexpr size_t kLargestIndex = 1 << 20;   // the game's own are far smaller; more would be damage, and a lot of memory
constexpr size_t kLongestName = 255;

/** Each entry must be in one folder only, and behind it. So there are no circles, and nothing is found twice. */
void CheckFolders(const std::vector<RpfArchive::Entry>& entries, const std::string& name) {
    std::vector<int> depths(entries.size());        // 0: no folder has it
    depths[0] = 1;
    for (uint32_t i = 0; i < entries.size(); ++i) {
        const RpfArchive::Entry& folder = entries[i];
        if (!folder.m_isFolder || depths[i] == 0 || folder.m_storedSize == 0) {
            continue;
        }
        if (depths[i] > kDeepest || folder.m_offset <= i || uint64_t{folder.m_offset} + folder.m_storedSize > entries.size()) {
            throw Error(name + ": a folder in the archive is damaged");
        }
        for (uint32_t inner = folder.m_offset; inner < folder.m_offset + folder.m_storedSize; ++inner) {
            if (depths[inner] != 0) {
                throw Error(name + ": a folder in the archive is damaged");
            }
            depths[inner] = depths[i] + 1;
        }
    }
}

}  // namespace

RpfArchive::RpfArchive(SourcePtr source, std::string name) : m_source(std::move(source)), m_name(std::move(name)) {
    uint8_t head[12];
    if (m_source->Size() < kHeaderSize) {
        throw Error(m_name + " is not an archive of the game");
    }
    m_source->Read(0, head, sizeof(head));
    const uint32_t indexSize = ReadLittle32(head + 4);
    const uint32_t count = ReadLittle32(head + 8);
    if (std::memcmp(head, "RPF0", 4) != 0 || indexSize / kEntrySize < count || indexSize > kLargestIndex
        || uint64_t{kHeaderSize} + indexSize > m_source->Size()) {
        throw Error(m_name + " is not an archive of the game");
    }
    const Buffer index = m_source->ReadPart(kHeaderSize, indexSize);
    m_names.assign(reinterpret_cast<const char*>(index.Data()) + count * kEntrySize, indexSize - count * kEntrySize);
    m_entries.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* const p = index.Data() + i * kEntrySize;
        Entry entry = {"", ReadLittle32(p), false, ReadLittle32(p + 4), ReadLittle32(p + 8), ReadLittle32(p + 12)};
        entry.m_isFolder = entry.m_word >> 24 == kFolderMark || i == 0;
        const size_t start = entry.m_word & 0xFFFFFF;
        const size_t end = m_names.find('\0', start);
        if (start > m_names.size() || end == std::string::npos) {
            throw Error(m_name + ": a name in the archive does not end");
        }
        if (end - start > kLongestName) {
            throw Error(m_name + ": a name in the archive is too long");
        }
        entry.m_name = m_names.substr(start, end - start);
        std::replace(entry.m_name.begin(), entry.m_name.end(), '\\', '/');
        if (!entry.m_isFolder && uint64_t{entry.m_offset} + entry.m_storedSize > m_source->Size()) {
            throw Error(m_name + ": " + entry.m_name + " lies outside of the archive");
        }
        m_entries.push_back(std::move(entry));
    }
    if (count != 0) {
        CheckFolders(m_entries, m_name);
    }
}

SourcePtr RpfArchive::OpenStored(const Entry& entry) const {
    return MakePart(m_source, entry.m_offset, entry.m_storedSize);
}

Buffer RpfArchive::Read(const Entry& entry) const {
    Buffer data = m_source->ReadPart(entry.m_offset, entry.m_storedSize);
    return entry.m_storedSize == entry.m_size ? std::move(data) : Unpack(data, entry.m_size);
}

SourcePtr RpfArchive::OpenArchive(const Entry& entry) const {
    return entry.m_storedSize == entry.m_size ? OpenStored(entry) : MakeMemorySource(Read(entry));
}

Buffer Unpack(const Buffer& packed, size_t size) {
    constexpr size_t kMostTimes = 1032;     // deflate cannot do better, so a larger number is damage
    if (size / kMostTimes > packed.Size() + 1) {
        throw Error("a packed file is damaged");
    }
    Buffer data(size);
    z_stream stream{};
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
        throw Error("there is not enough memory");
    }
    stream.next_in = const_cast<Bytef*>(packed.Data());
    stream.avail_in = static_cast<uInt>(packed.Size());
    stream.next_out = data.Data();
    stream.avail_out = static_cast<uInt>(size);
    const int result = inflate(&stream, Z_FINISH);
    const bool isWhole = result == Z_STREAM_END && stream.total_out == size;
    inflateEnd(&stream);
    if (!isWhole) {
        throw Error("a packed file is damaged");
    }
    return data;
}

}  // namespace installer
