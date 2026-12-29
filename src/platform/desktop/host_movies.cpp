/**
 * host_movies.cpp - decodes the movies of the disc with FFmpeg
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. libavformat and libavcodec know Bink, so nothing is converted ahead of time. A thread of each
 * movie decodes a few frames ahead, also over the end of the movie, so that the game does not wait. The planes stay as they
 * are, 16 to 235: the game's own shader makes colors of them.
 *
 * For HOST_SETTING_HD_MOVIES there can be a larger video for each movie; tools/assets/README.md says how the player makes them.
 * It has only the pictures. The sound still comes from the movie of the disc, which then is read beside it without decoding its
 * pictures. The game never waits for the larger one: what comes too late is left out, so the sound goes on.
 */
#include "platform/platform.h"

#if TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5

#include "platform/app_files.hpp"
#include "platform/host_log.h"
#include "platform/host_movies.hpp"
#include "platform/host_settings.h"

#if TT_HAS_LIBAVFORMAT

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <pthread.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mathematics.h>
}

namespace {

constexpr size_t kFramesAhead = 4;
constexpr size_t kLargerFramesAhead = 8;    // of a larger one
constexpr int kLargerThreads = 3;           // the same. No match runs beside the movies.
constexpr uint32_t kMostWidth = 3840;       // of a larger one
constexpr uint32_t kMostHeight = 2160;
constexpr int64_t kMostLate = 12;           // pictures; then a larger one goes on with the next that needs no other
constexpr size_t kMostSoundSeconds = 4;     // if nobody takes the sound
constexpr std::chrono::seconds kMaxWait{2};
using Clock = std::chrono::steady_clock;
constexpr size_t kStackSize = 0x100000;     // FFmpeg needs more than some systems give

/** Sound that has been decoded and not yet played. */
struct SoundTrack {
    AVCodecContext*   m_pDecoder;
    int               m_stream;
    size_t            m_channelCount;
    std::deque<float> m_samples;            // the channels side by side; under m_mutex of the movie
    size_t            m_decoded;            // moments of this round
};

}  // namespace

struct hostMovie {
    std::string             m_path;
    hostMovieInfo           m_info{};
    AVFormatContext*        m_pFile = nullptr;
    AVCodecContext*         m_pDecoder = nullptr;
    int                     m_stream = -1;
    SoundTrack              m_sounds[hostMovieInfo::kMaxSoundTracks]{};
    pthread_t               m_thread;

    // Of a larger one
    bool                    m_isLarger = false;
    hostMovie*              m_pSound = nullptr;     // the movie of the disc, if it has sound
    AVFrame*                m_pShown = nullptr;     // only for the game
    int64_t                 m_firstTime = AV_NOPTS_VALUE;   // from here on only for m_thread
    bool                    m_isLeavingOut = false;
    bool                    m_isDamaged = false;
    double                  m_packetTime = 0.0, m_decodeTime = 0.0, m_longestTime = 0.0;    // seconds
    int                     m_decodedCount = 0;
    // Of the one that stands in its m_pSound
    bool                    m_hasOnlySound = false;

    int64_t                 m_round = 0;            // only for m_thread, as the next one
    int64_t                 m_pushedCount = 0;

    std::mutex              m_mutex;        // for the rest
    std::condition_variable m_changed;
    std::deque<AVFrame*>    m_frames;       // their pts is the number of the picture, over all rounds
    int64_t                 m_askedCount = 0;       // pictures that TakeDue was called for
    int                     m_lateCount = 0;
    bool                    m_isClosing = false;
    bool                    m_hasFailed = false;
    bool                    m_hasPictures = false;  // in this round; only for m_thread

    ~hostMovie();
    bool Open();
    bool IsComplete() const;
    bool Start();
    bool WaitForPicture();
    bool Decode(AVCodecContext* pDecoder, const AVPacket* pPacket, SoundTrack* pSound);
    int64_t GetNumber(int64_t time) const;
    bool LeavesOut(const AVPacket& packet);
    bool Push(AVFrame* pFrame);
    AVFrame* TakeDue();
    void AddSound(SoundTrack& sound, const AVFrame& frame);
    void FinishSound();
    void Run();
};

// The larger ones that turned out to be damaged. Movies are opened and closed one at a time.
static std::vector<std::string> s_damaged;

hostMovie::~hostMovie() {
    for (AVFrame*& pFrame : m_frames) {
        av_frame_free(&pFrame);
    }
    av_frame_free(&m_pShown);
    for (SoundTrack& sound : m_sounds) {
        avcodec_free_context(&sound.m_pDecoder);
    }
    avcodec_free_context(&m_pDecoder);
    avformat_close_input(&m_pFile);
}

static AVCodecContext* OpenDecoder(const AVStream& stream, bool isLarger = false) {
    const AVCodec* const pCodec = avcodec_find_decoder(stream.codecpar->codec_id);
    AVCodecContext* pDecoder = avcodec_alloc_context3(pCodec);
    if (pDecoder != nullptr && isLarger) {
        pDecoder->thread_count = kLargerThreads;
        pDecoder->log_level_offset = AV_LOG_TRACE;      // damage is told once, by hostMovie_Close
    }
    if (pCodec == nullptr || pDecoder == nullptr || avcodec_parameters_to_context(pDecoder, stream.codecpar) < 0 ||
        avcodec_open2(pDecoder, pCodec, nullptr) < 0) {
        avcodec_free_context(&pDecoder);
    }
    return pDecoder;
}

bool hostMovie::Open() {
    if (avformat_open_input(&m_pFile, m_path.c_str(), nullptr, nullptr) < 0) {
        return false;
    }
    for (unsigned i = 0; i < m_pFile->nb_streams; ++i) {
        const AVStream& stream = *m_pFile->streams[i];
        const AVCodecParameters& format = *stream.codecpar;
        if (format.codec_type == AVMEDIA_TYPE_VIDEO && m_pDecoder == nullptr) {
            m_stream = static_cast<int>(i);
            m_info.m_width = static_cast<uint32_t>(format.width);
            m_info.m_height = static_cast<uint32_t>(format.height);
            m_info.m_frameRate = std::max(1u, static_cast<uint32_t>(av_q2d(stream.avg_frame_rate) + 0.5));
            m_pDecoder = OpenDecoder(stream, m_isLarger);
            // Of a Bink movie only the duration is known, counted in frames.
            m_info.m_frameCount = static_cast<uint32_t>(stream.nb_frames != 0 ? stream.nb_frames : stream.duration);
        } else if (format.codec_type == AVMEDIA_TYPE_AUDIO && m_info.m_soundTrackCount < hostMovieInfo::kMaxSoundTracks) {
            SoundTrack& sound = m_sounds[m_info.m_soundTrackCount];
            sound.m_pDecoder = OpenDecoder(stream);
            if (sound.m_pDecoder == nullptr) {
                return false;
            }
            sound.m_stream = static_cast<int>(i);
            sound.m_channelCount = static_cast<size_t>(format.ch_layout.nb_channels);
            m_info.m_soundRate = static_cast<uint32_t>(format.sample_rate);
            m_info.m_soundChannelCounts[m_info.m_soundTrackCount++] = static_cast<uint32_t>(format.ch_layout.nb_channels);
        }
    }
    return m_pDecoder != nullptr && m_info.m_frameCount != 0;
}

/** Whether the file goes on to its last picture. */
bool hostMovie::IsComplete() const {
    AVStream* const pStream = m_pFile->streams[m_stream];
    const AVIndexEntry* const pLast = avformat_index_get_entry(pStream, avformat_index_get_entries_count(pStream) - 1);
    return pLast != nullptr && pLast->pos + pLast->size <= avio_size(m_pFile->pb);
}

/** Of a picture of a larger one: 0 is the first of the first round. */
int64_t hostMovie::GetNumber(int64_t time) const {
    const AVRational picture = {1, static_cast<int>(m_info.m_frameRate)};
    return m_round * m_info.m_frameCount + av_rescale_q(time - m_firstTime, m_pFile->streams[m_stream]->time_base, picture);
}

/** For the pictures of a larger one, if the game is past them already. First those that no other one needs, then all up to the
 *  next that needs no other. */
bool hostMovie::LeavesOut(const AVPacket& packet) {
    if (m_firstTime == AV_NOPTS_VALUE) {
        m_firstTime = packet.pts;
    }
    int64_t late;
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        late = m_askedCount - GetNumber(packet.pts);
    }
    m_pDecoder->skip_frame = late > 0 ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
    m_isLeavingOut = (packet.flags & AV_PKT_FLAG_KEY) == 0 && (m_isLeavingOut || late > kMostLate);
    return m_isLeavingOut;
}

/** Waits for a free place. False: the movie is being closed. Takes the frame. */
bool hostMovie::Push(AVFrame* pFrame) {
    m_hasPictures = true;
    pFrame->pts = m_isLarger ? GetNumber(pFrame->pts) : m_pushedCount++;
    const size_t most = m_isLarger ? kLargerFramesAhead : kFramesAhead;
    std::unique_lock<std::mutex> lock(m_mutex);
    m_changed.wait(lock, [this, most] { return m_isClosing || m_frames.size() < most; });
    if (m_isClosing) {
        av_frame_free(&pFrame);
        return false;
    }
    m_frames.push_back(pFrame);
    m_changed.notify_all();
    return true;
}

/** The next picture, or a later one if that is due. Null if it is not there yet; does not wait. */
AVFrame* hostMovie::TakeDue() {
    const std::lock_guard<std::mutex> lock(m_mutex);
    ++m_askedCount;
    AVFrame* pDue = nullptr;
    while (!m_frames.empty() && m_frames.front()->pts < m_askedCount) {
        av_frame_free(&pDue);
        pDue = m_frames.front();
        m_frames.pop_front();
    }
    m_lateCount += pDue == nullptr ? 1 : 0;
    m_changed.notify_all();
    return pDue;
}

/** Not more than belongs to the pictures. */
void hostMovie::AddSound(SoundTrack& sound, const AVFrame& frame) {
    const size_t total = size_t{m_info.m_frameCount} * m_info.m_soundRate / m_info.m_frameRate;
    const size_t count = std::min(static_cast<size_t>(frame.nb_samples), total - std::min(total, sound.m_decoded));
    const bool isPlanar = frame.format == AV_SAMPLE_FMT_FLTP;
    if (!isPlanar && frame.format != AV_SAMPLE_FMT_FLT) {
        HOST_NOT_IMPLEMENTED("sound of a movie that is not in floating point numbers");
        return;
    }
    const std::lock_guard<std::mutex> lock(m_mutex);
    for (size_t i = 0; i < count; ++i) {
        for (size_t channel = 0; channel < sound.m_channelCount; ++channel) {
            sound.m_samples.push_back(isPlanar ? reinterpret_cast<const float*>(frame.extended_data[channel])[i]
                                               : reinterpret_cast<const float*>(frame.data[0])[i * sound.m_channelCount + channel]);
        }
    }
    sound.m_decoded += count;
    size_t waiting = SIZE_MAX;
    for (uint32_t i = 0; i < m_info.m_soundTrackCount; ++i) {
        waiting = std::min(waiting, m_sounds[i].m_samples.size() / m_sounds[i].m_channelCount);
    }
    const size_t most = kMostSoundSeconds * m_info.m_soundRate;
    for (uint32_t i = 0; waiting > most && i < m_info.m_soundTrackCount; ++i) {
        std::deque<float>& samples = m_sounds[i].m_samples;
        samples.erase(samples.begin(), samples.begin() + static_cast<ptrdiff_t>((waiting - most) * m_sounds[i].m_channelCount));
    }
}

/** At the end of a round: a track that is too short goes on with silence, so that it stays together with the pictures. */
void hostMovie::FinishSound() {
    const size_t total = size_t{m_info.m_frameCount} * m_info.m_soundRate / m_info.m_frameRate;
    const std::lock_guard<std::mutex> lock(m_mutex);
    for (uint32_t i = 0; i < m_info.m_soundTrackCount; ++i) {
        SoundTrack& sound = m_sounds[i];
        sound.m_samples.insert(sound.m_samples.end(), (total - std::min(total, sound.m_decoded)) * sound.m_channelCount, 0.0f);
        sound.m_decoded = 0;
    }
}

/** pPacket: null at the end. pSound: null for the pictures. False: the movie is being closed. */
bool hostMovie::Decode(AVCodecContext* pDecoder, const AVPacket* pPacket, SoundTrack* pSound) {
    Clock::time_point start = Clock::now();
    if (avcodec_send_packet(pDecoder, pPacket) < 0) {
        m_isDamaged = true;
    }
    while (true) {
        AVFrame* pFrame = av_frame_alloc();
        const bool isPicture = avcodec_receive_frame(pDecoder, pFrame) >= 0;
        if (pSound == nullptr) {
            m_packetTime += std::chrono::duration<double>(Clock::now() - start).count();
        }
        if (!isPicture) {
            av_frame_free(&pFrame);
            return true;
        }
        if (pSound == nullptr) {
            m_isDamaged = m_isDamaged || pFrame->decode_error_flags != 0;
            if (m_isLarger && m_decodedCount == 0) {    // the file does not always say it
                m_info.m_width = static_cast<uint32_t>(pFrame->width);
                m_info.m_height = static_cast<uint32_t>(pFrame->height);
            }
            if (m_isLarger && (pFrame->width != static_cast<int>(m_info.m_width) ||
                               pFrame->height != static_cast<int>(m_info.m_height) || pFrame->format != AV_PIX_FMT_YUV420P)) {
                av_frame_free(&pFrame);
                const std::lock_guard<std::mutex> lock(m_mutex);
                m_isDamaged = m_hasFailed = true;
                m_changed.notify_all();
                return false;
            }
            ++m_decodedCount;
            m_decodeTime += m_packetTime;
            m_longestTime = std::max(m_longestTime, std::exchange(m_packetTime, 0.0));
            if (!Push(pFrame)) {
                return false;
            }
            start = Clock::now();
        } else {
            AddSound(*pSound, *pFrame);
            av_frame_free(&pFrame);
        }
    }
}

/** In m_thread, until the movie is closed. */
void hostMovie::Run() {
    AVPacket* pPacket = av_packet_alloc();
    bool isOpen = true;
    while (isOpen) {
        m_hasPictures = false;
        while (isOpen && av_read_frame(m_pFile, pPacket) >= 0) {
            if (pPacket->stream_index == m_stream && m_hasOnlySound) {
                isOpen = Push(av_frame_alloc());    // so that the sound does not run ahead
            } else if (pPacket->stream_index == m_stream && !(m_isLarger && LeavesOut(*pPacket))) {
                isOpen = Decode(m_pDecoder, pPacket, nullptr);
            }
            for (uint32_t i = 0; i < m_info.m_soundTrackCount; ++i) {
                if (pPacket->stream_index == m_sounds[i].m_stream) {
                    Decode(m_sounds[i].m_pDecoder, pPacket, &m_sounds[i]);
                }
            }
            av_packet_unref(pPacket);
        }
        if (!isOpen) {
            break;
        }
        isOpen = Decode(m_pDecoder, nullptr, nullptr);
        avcodec_flush_buffers(m_pDecoder);
        for (uint32_t i = 0; i < m_info.m_soundTrackCount; ++i) {
            Decode(m_sounds[i].m_pDecoder, nullptr, &m_sounds[i]);
            avcodec_flush_buffers(m_sounds[i].m_pDecoder);
        }
        FinishSound();
        ++m_round;
        if (!m_hasPictures || av_seek_frame(m_pFile, m_stream, 0, AVSEEK_FLAG_BACKWARD) < 0) {
            std::fprintf(stderr, "[movie] %s: reading stopped\n", m_path.c_str());
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_hasFailed = true;
            m_changed.notify_all();
            break;
        }
    }
    av_packet_free(&pPacket);
}

bool hostMovie::Start() {
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kStackSize);
    const auto run = [](void* pMovie) -> void* {
        static_cast<hostMovie*>(pMovie)->Run();
        return nullptr;
    };
    const bool isStarted = pthread_create(&m_thread, &attributes, run, this) == 0;
    pthread_attr_destroy(&attributes);
    return isStarted;
}

bool hostMovie::WaitForPicture() {
    std::unique_lock<std::mutex> lock(m_mutex);
    m_changed.wait_for(lock, kMaxWait, [this] { return m_hasFailed || !m_frames.empty(); });
    return !m_frames.empty();
}

/** The larger one for a movie of the disc, already started. Null if there is none or if it does not fit. */
static hostMovie* OpenLarger(const hostMovie& original) {
    const size_t name = original.m_path.rfind('/') + 1;
    const std::string path = std::string(appFiles_GetConvertedFolder()) + "/hd/movies/" +
                             original.m_path.substr(name, original.m_path.rfind('.') - name) + ".mp4";
    hostMovie* const larger = new hostMovie;
    larger->m_path = path;
    larger->m_isLarger = true;
    const hostMovieInfo& info = larger->m_info;
    const char* pProblem = nullptr;
    bool isStarted = false;
    if (std::find(s_damaged.begin(), s_damaged.end(), path) != s_damaged.end()) {
        pProblem = "it is damaged";
    } else if (!larger->Open() || !larger->IsComplete()) {
        pProblem = "it is not there or cannot be read";
    } else if (info.m_frameCount != original.m_info.m_frameCount || info.m_frameRate != original.m_info.m_frameRate) {
        pProblem = "it has another number or rate of pictures";
    } else if (!(isStarted = larger->Start())) {
        pProblem = "there is no thread for it";
    } else if (!larger->WaitForPicture()) {
        pProblem = "it cannot be decoded";
    } else if (info.m_width > kMostWidth || info.m_height > kMostHeight) {
        pProblem = "its pictures are too large";
    }
    if (pProblem == nullptr) {
        return larger;
    }
    std::fprintf(stderr, "[movie] %s: %s, so the original is played\n", path.c_str(), pProblem);
    if (isStarted) {
        hostMovie_Close(larger);
    } else {
        delete larger;
    }
    return nullptr;
}

hostMovie* hostMovie_Open(const char* path, hostMovieInfo& info) {
    hostMovie* const movie = new hostMovie;
    movie->m_path = path;
    if (!movie->Open()) {
        std::fprintf(stderr, "[movie] %s: it cannot be read\n", path);
        delete movie;
        return nullptr;
    }
    info = movie->m_info;
    hostMovie* const larger = hostSettings_Get(HOST_SETTING_HD_MOVIES) != 0 ? OpenLarger(*movie) : nullptr;
    if (larger != nullptr) {
        info.m_width = larger->m_info.m_width;
        info.m_height = larger->m_info.m_height;
        movie->m_hasOnlySound = true;
        if (info.m_soundTrackCount != 0 && movie->Start()) {
            larger->m_pSound = movie;
        } else {
            info.m_soundTrackCount = 0;
            delete movie;
        }
        return larger;
    }
    if (!movie->Start()) {
        std::fprintf(stderr, "[movie] %s: there is no thread for it\n", path);
        delete movie;
        return nullptr;
    }
    return movie;
}

static void CopyPlane(const uint8_t* pFrom, int fromPitch, uint8_t* pTo, uint32_t toPitch, uint32_t width, uint32_t height) {
    for (uint32_t y = 0; y < height; ++y) {
        std::memcpy(pTo + size_t{y} * toPitch, pFrom + static_cast<ptrdiff_t>(y) * fromPitch, width);
    }
}

bool hostMovie_ReadFrame(hostMovie* movie, const hostMoviePlanes& planes) {
    AVFrame* pFrame;
    if (movie->m_isLarger) {
        if (movie->m_pSound != nullptr) {
            AVFrame* pEmpty = movie->m_pSound->TakeDue();
            av_frame_free(&pEmpty);
        }
        if (AVFrame* const pDue = movie->TakeDue()) {
            av_frame_free(&movie->m_pShown);
            movie->m_pShown = pDue;
        }
        pFrame = av_frame_clone(movie->m_pShown);       // the one before, if the next is late: these planes have an older one
    } else {
        std::unique_lock<std::mutex> lock(movie->m_mutex);
        movie->m_changed.wait_for(lock, kMaxWait, [movie] { return movie->m_hasFailed || !movie->m_frames.empty(); });
        if (movie->m_frames.empty()) {
            return false;
        }
        pFrame = movie->m_frames.front();
        movie->m_frames.pop_front();
        movie->m_changed.notify_all();
    }
    const uint32_t width = movie->m_info.m_width, height = movie->m_info.m_height;
    CopyPlane(pFrame->data[0], pFrame->linesize[0], planes.m_pLuminance, planes.m_luminancePitch, width, height);
    CopyPlane(pFrame->data[1], pFrame->linesize[1], planes.m_pBlue, planes.m_bluePitch, width / 2, height / 2);
    CopyPlane(pFrame->data[2], pFrame->linesize[2], planes.m_pRed, planes.m_redPitch, width / 2, height / 2);
    av_frame_free(&pFrame);
    return true;
}

uint32_t hostMovie_ReadSound(hostMovie* movie, float* samples, uint32_t count) {
    if (movie->m_isLarger) {
        return hostMovie_ReadSound(movie->m_pSound, samples, count);
    }
    const std::lock_guard<std::mutex> lock(movie->m_mutex);
    const hostMovieInfo& info = movie->m_info;
    size_t present = count, channelCount = 0;
    for (uint32_t i = 0; i < info.m_soundTrackCount; ++i) {
        const SoundTrack& sound = movie->m_sounds[i];
        present = std::min(present, sound.m_samples.size() / sound.m_channelCount);
        channelCount += sound.m_channelCount;
    }
    size_t first = 0;
    for (uint32_t i = 0; i < info.m_soundTrackCount; ++i) {
        SoundTrack& sound = movie->m_sounds[i];
        for (size_t at = 0; at < present * sound.m_channelCount; ++at) {
            samples[at / sound.m_channelCount * channelCount + first + at % sound.m_channelCount] = sound.m_samples[at];
        }
        sound.m_samples.erase(sound.m_samples.begin(),
                              sound.m_samples.begin() + static_cast<ptrdiff_t>(present * sound.m_channelCount));
        first += sound.m_channelCount;
    }
    return static_cast<uint32_t>(present);
}

void hostMovie_Close(hostMovie* movie) {
    {
        const std::lock_guard<std::mutex> lock(movie->m_mutex);
        movie->m_isClosing = true;
        movie->m_changed.notify_all();
    }
    pthread_join(movie->m_thread, nullptr);
    if (movie->m_pSound != nullptr) {
        hostMovie_Close(movie->m_pSound);
    }
    if (movie->m_askedCount != 0 && movie->m_isLarger) {
        std::fprintf(stderr, "[movie] %s: %d pictures, %.1f ms for each, the longest %.1f ms; %d were late%s\n",
                     movie->m_path.c_str(), movie->m_decodedCount, movie->m_decodeTime * 1000 / movie->m_decodedCount,
                     movie->m_longestTime * 1000, movie->m_lateCount, movie->m_isDamaged ? "; it is damaged" : "");
        if (movie->m_isDamaged) {
            s_damaged.push_back(movie->m_path);
        }
    }
    delete movie;
}

#else  // TT_HAS_LIBAVFORMAT

hostMovie* hostMovie_Open(const char* /*path*/, hostMovieInfo& /*info*/) {
    HOST_NOT_IMPLEMENTED("movies: the program was built without FFmpeg");
    return nullptr;
}

bool hostMovie_ReadFrame(hostMovie* /*movie*/, const hostMoviePlanes& /*planes*/) {
    return false;
}

uint32_t hostMovie_ReadSound(hostMovie* /*movie*/, float* /*samples*/, uint32_t /*count*/) {
    return 0;
}

void hostMovie_Close(hostMovie* /*movie*/) {}

#endif  // TT_HAS_LIBAVFORMAT

#endif  // TT_PLATFORM_DESKTOP
