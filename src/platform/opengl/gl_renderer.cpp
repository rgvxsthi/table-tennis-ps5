/**
 * gl_renderer.cpp — draws the game with OpenGL 4.5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The same work as src/platform/apple/metal_renderer.mm, without its additions to the
 * picture. What a drawing call reads from the game's memory is copied when the call is made, so nothing has to wait for the
 * graphics chip, and a fence has always been reached.
 *
 * The first row of every target and texture is the upper one, as on the console: see glClipControl.
 */
#include "platform/platform.h"

#if TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5

#include "platform/opengl/gl_objects.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "platform/host_address.h"
#include "platform/host_frame_time.hpp"
#include "platform/host_scene.hpp"
#include "platform/host_settings.h"
#include "platform/opengl/gl_overlay.hpp"
#include "platform/xenon_format.hpp"

namespace opengl {

namespace {

constexpr size_t kBlockSize = 32 << 20;
constexpr size_t kAlignment = 256;          // no driver asks for more
constexpr uint32_t kStreamCount = 16;
constexpr uint32_t kPlaceStream = 15;       // the game has only one or two streams at a time

/** Memory that the graphics chip reads while the game goes on writing behind it. */
struct Block {
    GLuint   m_buffer;
    uint8_t* m_pMemory;
    size_t   m_size, m_used;
};

struct Upload {
    GLuint   m_buffer;
    GLintptr m_offset;
    uint8_t* m_pMemory;
};

/** The blocks of a picture that the graphics chip can still be drawing. */
struct Sent {
    GLsync             m_sync;
    std::vector<Block> m_blocks;
};

struct Shader {
    const void* m_pContainer;
    size_t      m_size;
    GLuint      m_name;
    bool        m_isTranslated;
    GlslShader  m_glsl;
};

struct Program {
    GLuint                           m_name;        // 0: it does not work
    const GlslShader*                m_pVertex;
    std::vector<GlslShader::Sampler> m_samplers;    // of both shaders
    uint32_t                         m_pixelConstantCount;
};

struct Target {
    GLuint   m_name;
    GLenum   m_format;
    uint32_t m_width, m_height;    // for the game
    float    m_scale;              // see GetScale
};
using TargetKey = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>;    // first tile, format, width, height

struct Attachments {
    const Target* m_pColors[4];
    const Target* m_pDepthStencil;

    bool operator<(const Attachments& other) const {
        return std::tie(m_pColors[0], m_pColors[1], m_pColors[2], m_pColors[3], m_pDepthStencil) <
               std::tie(other.m_pColors[0], other.m_pColors[1], other.m_pColors[2], other.m_pColors[3], other.m_pDepthStencil);
    }
};

struct Clear {
    Attachments m_attachments;
    hostRect    m_rect;
    uint32_t    m_colorMask;
    bool        m_clearsDepth, m_clearsStencil;
    float       m_color[4];
    float       m_depth;
    uint32_t    m_stencil;
};

/** The single triangles or lines of indices with strips. They are kept, because most of them are drawn again in each picture. */
struct StripList {
    std::vector<uint8_t> m_source;      // the indices that it was made of
    std::vector<uint8_t> m_list;
    uint32_t             m_count;
    uint32_t             m_lowest, m_highest;       // of its indices
    GLuint               m_buffer;      // with m_list; 0: the game changes them all the time
    uint32_t             m_changes;
};

struct Constants {
    Upload m_upload;
    size_t m_size;
    bool   m_isOld;     // the game has sent others
};

/** What the last drawing call has set. */
struct LastDraw {
    Attachments                    m_attachments;
    uint32_t                       m_vertexShader, m_pixelShader, m_booleans;
    D3DVIEWPORT9                   m_viewport;
    uint32_t                       m_renderStates[97];
    uint32_t                       m_samplerStates[26][20];
    D3DResource*                   m_pTextures[26];
    float                          m_clipPlanes[6][4];
    std::vector<D3DVERTEXELEMENT9> m_elements;
    Upload                         m_streams[kStreamCount];
    uint32_t                       m_strides[kStreamCount];
    int32_t                        m_firstVertex;       // so far into the block do the streams begin that OpenGL has
    std::vector<uint8_t>           m_vertexConstants;   // that the shader reads, if it has a m_placeInput
};

using Place = std::array<float, 16>;    // what the game has in the registers from kPlaceRegister on

/**
 * Drawing calls that OpenGL has not got yet. Everything else is set already. Half of the game's calls need the same state as
 * the ones before them and become one call here: the PS5's library takes as long for a call with 2 triangles as for one with
 * 2000, 0.03 ms.
 */
struct PendingDraw {
    struct Strips {
        const StripList* m_pList;
        int32_t          m_firstVertex;
    };

    bool                  m_isWaiting;
    std::vector<Strips>   m_strips;                     // from hostRenderer_DrawIndexed
    int32_t               m_lowest, m_highest;          // vertices of them
    std::vector<Place>    m_places;                     // if the shader has a m_placeInput: the same strips at each of them

    // From hostRenderer_DrawVertices. The game writes the vertices of the last call after it.
    uint32_t              m_primitiveType, m_first, m_count, m_stride;    // of the last call
    std::vector<uint8_t>  m_vertices;
    std::vector<uint32_t> m_triangles;                  // indices of the calls before it
};

/**
 * Our build of the PS5's library counts this from the start on, see tools/ps5/library.patch: the nanoseconds and the number of
 * its waits for a place in the queue to the graphics chip and for the screen, and how often it has sent something to the chip.
 */
struct WaitTimes {
    uint64_t m_queue, m_queueCount, m_screen, m_screenCount, m_batches;
};

struct PictureTime {
    int64_t   m_ticks;      // from the end of the last picture to its own
    int64_t   m_thread;     // of these, the wait for the library's thread
    int64_t   m_show;       // and for the rest until the picture is on its way
    WaitTimes m_waits;
};

/** How long each of several pictures took, for the log. */
class PictureTimes {
public:
    void Add(uint32_t number, const PictureTime& time, uint32_t callCount);
    /** Then it is empty again. `length`: of a tick, in milliseconds. */
    void Print(const char* pWhich, double length);

private:
    void PrintParts(double length) const;

    std::vector<PictureTime> m_pictures;
    uint64_t                 m_callCount;       // that OpenGL got
    int64_t                  m_longest;
    uint32_t                 m_longestNumber, m_longestCallCount;
};

struct State {
    std::recursive_mutex                               m_mutex;
    std::thread::id                                    m_owner;          // the thread with the context
    bool                                               m_isReady, m_hasFailed;

    std::vector<Block>                                 m_free, m_used;   // the last one of m_used is being filled
    std::vector<Sent>                                  m_sent;
    std::map<std::pair<uint32_t, uint32_t>, Upload>    m_streams;        // of this picture, by address and size
    std::map<std::pair<uint32_t, uint32_t>, GLuint>    m_streamTextures; // the same vertices, for shaders that look them up
    std::vector<GLuint>                                m_bufferTextures;
    size_t                                             m_usedBufferTextures;    // in this picture
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, StripList> m_stripLists;    // by address, number and primitive
    size_t                                             m_stripBytes;     // of all of them
    std::atomic<bool>                                  m_hasNewStreams;  // the game may write to those that were read
    size_t                                             m_uploaded;       // bytes in this picture

    std::deque<Shader>                                 m_shaders;        // by number - 1; they stay where they are
    std::unordered_map<std::string, uint32_t>          m_shaderNumbers;  // by content
    std::unordered_map<uint64_t, Program>              m_programs;       // by the numbers of both shaders

    std::map<TargetKey, Target>                        m_targets;
    std::map<Attachments, GLuint>                      m_framebuffers;
    uint32_t                                           m_tiledWidth, m_tiledHeight;
    std::vector<Clear>                                 m_clears;         // that nothing has needed yet, in their order
    uint32_t                                           m_width, m_height;    // of the targets in use, for the game
    float                                              m_scale;              // of the same
    float                                              m_pictureScale;       // of what is as large as the screen
    const Target*                                      m_pLastColor;         // that was drawn to
    int                                                m_wantedSize, m_size; // of the setting, and what there is memory for
    bool                                               m_lacksMemory;        // for a texture of the last picture
    bool                                               m_isUpscaled;         // this picture, with DrawUpscaled

    Constants                                          m_vertexConstants, m_pixelConstants;     // of the last call
    LastDraw                                           m_last;
    PendingDraw                                        m_pending;

    GLuint                                             m_vertexArray, m_copyFramebuffer;
    GLuint                                             m_copyColor, m_copyDepth, m_show, m_fill, m_fillDepth;   // programs
    GLuint                                             m_gammaRamp, m_linearSampler;
    uint16_t                                           m_gamma[256][4];
    bool                                               m_hasNewGamma;

    bool                                               m_mergesDraws;    // HOST_SETTING_MERGE_DRAWS, for this picture
    bool                                               m_clearsFast;     // HOST_SETTING_FAST_CLEARS, the same
    bool                                               m_hasFewConstants;    // HOST_SETTING_FEW_CONSTANTS, the same
    std::atomic<uint32_t>                              m_pictureCount;
    uint32_t                                           m_drawCount, m_skippedCount, m_mergedCount;
    int64_t                                            m_drawTicks, m_showTicks;    // since the last line in the log
    PictureTime                                        m_time;                      // of this picture
    PictureTimes                                       m_times, m_slowTimes;        // since then, and of hostFrameTime_GetSlowPart
    const char*                                        m_pSlowPart;
};

// Never destroyed: at the end of the program other threads can still draw while the static objects go away.
State& s_state = *new State();

int64_t ReadTicks() {
#if defined(__x86_64__)
    return static_cast<int64_t>(__builtin_ia32_rdtsc());    // the PS5 needs almost 0.001 ms to tell the time
#else
    return std::chrono::steady_clock::now().time_since_epoch().count();
#endif
}

#if TT_PLATFORM_PS5
extern "C" __attribute__((weak)) WaitTimes ps5_wait_times;      // the library as it is published does not have it
#endif

/** Since the last call. The library's thread must have nothing to do. */
WaitTimes TakeWaitTimes() {
    WaitTimes times{};
#if TT_PLATFORM_PS5
    static WaitTimes s_last{};
    if (&ps5_wait_times != nullptr) {
        const WaitTimes now = ps5_wait_times;
        times = {now.m_queue - s_last.m_queue, now.m_queueCount - s_last.m_queueCount, now.m_screen - s_last.m_screen,
                 now.m_screenCount - s_last.m_screenCount, now.m_batches - s_last.m_batches};
        s_last = now;
    }
#endif
    return times;
}

constexpr double kLate = 17.5;      // milliseconds

void PictureTimes::Add(uint32_t number, const PictureTime& time, uint32_t callCount) {
    if (m_pictures.empty() || time.m_ticks > m_longest) {
        m_longest = time.m_ticks;
        m_longestNumber = number;
        m_longestCallCount = callCount;
    }
    m_callCount += callCount;
    m_pictures.push_back(time);
}

/** What takes longer in the late pictures than in the others is what makes them late. */
void PictureTimes::PrintParts(double length) const {
    for (const bool isLate : {false, true}) {
        double count = 0, whole = 0, thread = 0, show = 0, queue = 0, queueCount = 0, screen = 0, batches = 0;
        for (const PictureTime& time : m_pictures) {
            if ((static_cast<double>(time.m_ticks) * length > kLate) != isLate) {
                continue;
            }
            ++count;
            whole += static_cast<double>(time.m_ticks) * length;
            thread += static_cast<double>(time.m_thread) * length;
            show += static_cast<double>(time.m_show) * length;
            queue += static_cast<double>(time.m_waits.m_queue) / 1e6;
            queueCount += static_cast<double>(time.m_waits.m_queueCount);
            screen += static_cast<double>(time.m_waits.m_screen) / 1e6;
            batches += static_cast<double>(time.m_waits.m_batches);
        }
        if (count != 0) {
            std::fprintf(stderr, "[opengl] %.0f %s pictures: %.2f ms, %.2f of them the library's thread, %.2f until it is shown; "
                                 "the library waited %.2f for the queue (%.1f times), %.2f for the screen, and sent %.1f batches\n",
                         count, isLate ? "late" : "other", whole / count, thread / count, show / count, queue / count,
                         queueCount / count, screen / count, batches / count);
        }
    }
}

void PictureTimes::Print(const char* pWhich, double length) {
    if (m_pictures.empty()) {
        return;
    }
    const auto countLonger = [&](double limit) {
        return std::count_if(m_pictures.begin(), m_pictures.end(),
                             [&](const PictureTime& time) { return static_cast<double>(time.m_ticks) * length > limit; });
    };
    const double whole = std::accumulate(m_pictures.begin(), m_pictures.end(), 0.0, [&](double sum, const PictureTime& time) {
        return sum + static_cast<double>(time.m_ticks) * length;
    });
    const double count = static_cast<double>(m_pictures.size());
    std::fprintf(stderr, "[opengl] of %zu pictures %s %td took longer than 17.5 ms, %td longer than 25 ms, picture %u the "
                         "longest: %.1f ms, OpenGL got %u calls; on average %.0f; the screen went without a new one %.0f times\n",
                 m_pictures.size(), pWhich, countLonger(kLate), countLonger(25.0), m_longestNumber,
                 static_cast<double>(m_longest) * length, m_longestCallCount, static_cast<double>(m_callCount) / count,
                 std::max(whole * GetRefreshRate() / 1000.0 - count, 0.0));
    PrintParts(length);
    m_pictures.clear();
    m_callCount = 0;
}

/** Counts the time that the game's thread spends in the renderer. */
class Stopwatch {
public:
    ~Stopwatch() { s_state.m_drawTicks += ReadTicks() - m_start; }

private:
    const int64_t m_start = ReadTicks();
};

// ── The renderer's own shaders ───────────────────────────────────────────────────────────────────────────────────────

const char kCoverText[] = R"(#version 450 core
out gl_PerVertex { vec4 gl_Position; };
layout(location = 0) out vec2 v_Place;      // 0 to 1 over the viewport, from the upper left corner
void main() {
    v_Place = vec2(gl_VertexID << 1 & 2, gl_VertexID & 2);
    gl_Position = vec4(v_Place.x * 2.0 - 1.0, 1.0 - v_Place.y * 2.0, 0.0, 1.0);
}
)";

const char kCopyColorText[] = R"(#version 450 core
layout(binding = 0) uniform sampler2D s_Source;
layout(location = 0) uniform vec3 u_Place;      // offset and scale
layout(location = 1) uniform ivec4 u_Channels;
layout(location = 0) out vec4 o_Color;
void main() {
    ivec2 place = ivec2(gl_FragCoord.xy * u_Place.z + u_Place.xy);
    vec4 color = texelFetch(s_Source, clamp(place, ivec2(0), textureSize(s_Source, 0) - 1), 0);
    for (int i = 0; i < 4; ++i)
        o_Color[i] = u_Channels[i] >= 0 ? color[u_Channels[i]] : 0.0;
}
)";

const char kCopyDepthText[] = R"(#version 450 core
layout(binding = 0) uniform sampler2D s_Source;
layout(location = 0) uniform vec3 u_Place;
layout(location = 0) out vec4 o_Color;
void main() {
    ivec2 place = ivec2(gl_FragCoord.xy * u_Place.z + u_Place.xy);
    o_Color = vec4(texelFetch(s_Source, clamp(place, ivec2(0), textureSize(s_Source, 0) - 1), 0).x);
}
)";

const char kFillText[] = R"(#version 450 core
layout(location = 0) uniform vec4 u_Color;
layout(location = 0) out vec4 o_Color;
void main() { o_Color = u_Color; }
)";

/** The brightness curves of the console's screen: 256 values for each colour. */
const char kShowText[] = R"(#version 450 core
layout(binding = 0) uniform sampler2D s_Picture;
layout(binding = 1) uniform sampler2D s_Ramp;
layout(location = 0) uniform vec2 u_First;
layout(location = 0) in vec2 v_Place;
layout(location = 0) out vec4 o_Color;
void main() {
    vec3 place = (clamp(texture(s_Picture, max(v_Place, u_First)).rgb, 0.0, 1.0) * 255.0 + 0.5) / 256.0;
    o_Color = vec4(texture(s_Ramp, vec2(place.r, 0.5)).r, texture(s_Ramp, vec2(place.g, 0.5)).g,
                   texture(s_Ramp, vec2(place.b, 0.5)).b, 1.0);
}
)";

/** 0 if the driver does not accept it; it says why. */
GLuint CompileShader(GLenum kind, const char* pText, const char* pName) {
    const GLuint shader = glCreateShader(kind);
    glShaderSource(shader, 1, &pText, nullptr);
    glCompileShader(shader);
    GLint isGood = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &isGood);
    if (isGood == 0) {
        char message[1024] = {};
        glGetShaderInfoLog(shader, sizeof(message), nullptr, message);
        std::fprintf(stderr, "[opengl] shader %s: %s\n", pName, message);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

/** pixelShader 0: only depth is written. */
GLuint LinkProgram(GLuint vertexShader, GLuint pixelShader) {
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertexShader);
    if (pixelShader != 0) {
        glAttachShader(program, pixelShader);
    }
    glLinkProgram(program);
    GLint isGood = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &isGood);
    if (isGood == 0) {
        char message[1024] = {};
        glGetProgramInfoLog(program, sizeof(message), nullptr, message);
        std::fprintf(stderr, "[opengl] program: %s\n", message);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

// ── Start ────────────────────────────────────────────────────────────────────────────────────────────────────────────

void GLAPIENTRY OnMessage(GLenum /*source*/, GLenum type, GLuint /*id*/, GLenum severity, GLsizei /*length*/,
                          const GLchar* pMessage, const void* /*pUser*/) {
    static int s_count = 0;
    if ((type == GL_DEBUG_TYPE_ERROR || severity == GL_DEBUG_SEVERITY_HIGH) && ++s_count <= 20) {
        std::fprintf(stderr, "[opengl] %s\n", pMessage);
    }
}

/** 2 is for measurements: in turns off and on, for 600 pictures each. The log has a line after as many. */
bool IsSwitchedOn(hostSetting setting) {
    const int value = hostSettings_Get(setting);
    return value == 2 ? s_state.m_pictureCount / 600 % 2 != 0 : value != 0;
}

/** With motion blur it is not proven yet that the picture stays the same. Only 3 does it there. */
bool MergesDraws() {
    const bool isProven = hostScene_ReplacesMotionBlur() || hostSettings_Get(HOST_SETTING_MERGE_DRAWS) == 3;
    return isProven && IsSwitchedOn(HOST_SETTING_MERGE_DRAWS);
}

void ChoosePictureSize();

void Prepare() {
    s_state.m_isReady = true;
    s_state.m_mergesDraws = MergesDraws();
    s_state.m_clearsFast = IsSwitchedOn(HOST_SETTING_FAST_CLEARS);
    s_state.m_hasFewConstants = IsSwitchedOn(HOST_SETTING_FEW_CONSTANTS);
    std::fprintf(stderr, "[opengl] %s, %s\n", reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
                 reinterpret_cast<const char*>(glGetString(GL_VERSION)));
    glDebugMessageCallback(OnMessage, nullptr);
    glEnable(GL_DEBUG_OUTPUT);
    glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
    glEnable(GL_SCISSOR_TEST);
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    ChoosePictureSize();
    glCreateVertexArrays(1, &s_state.m_vertexArray);
    glBindVertexArray(s_state.m_vertexArray);
    glVertexBindingDivisor(kPlaceStream, 1);
    glCreateFramebuffers(1, &s_state.m_copyFramebuffer);
    glCreateSamplers(1, &s_state.m_linearSampler);
    glSamplerParameteri(s_state.m_linearSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(s_state.m_linearSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(s_state.m_linearSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    s_state.m_copyColor = MakeCoverProgram(kCopyColorText, "copy of a colour");
    s_state.m_copyDepth = MakeCoverProgram(kCopyDepthText, "copy of the depth");
    s_state.m_show = MakeCoverProgram(kShowText, "picture");
    s_state.m_fill = MakeCoverProgram(kFillText, "clear");
    s_state.m_fillDepth = LinkProgram(CompileShader(GL_VERTEX_SHADER, kCoverText, "cover"), 0);
    glCreateTextures(GL_TEXTURE_2D, 1, &s_state.m_gammaRamp);
    glTextureStorage2D(s_state.m_gammaRamp, 1, GL_RGBA16, 256, 1);
    if (!s_state.m_hasNewGamma) {
        for (int i = 0; i < 256; ++i) {    // what the console has before the game sets its own: nothing changes
            std::fill_n(s_state.m_gamma[i], 4, static_cast<uint16_t>(i * 0x101));
        }
        s_state.m_hasNewGamma = true;
    }
}

void SendBlocks();

/** With a thread of the library, as on the PS5, this waits until that has done all drawing calls. */
void ShowPicture() {
    const int64_t start = ReadTicks();
    glGetError();       // the first half of the wait: OpenGL can only answer when its thread has done everything
    const int64_t middle = ReadTicks();
    SwapWindow();
    SendBlocks();
    const int64_t ticks = ReadTicks() - start;
    s_state.m_time.m_thread = middle - start;
    s_state.m_time.m_show = ticks - s_state.m_time.m_thread;
    s_state.m_showTicks += ticks;
    s_state.m_drawTicks -= ticks;       // the function that is running now counts them too
}

/** False if this thread cannot draw. The first one that asks gets the context, until hostRenderer_ReleaseThread. */
bool UseContext() {
    const std::thread::id self = std::this_thread::get_id();
    if (s_state.m_owner == self) {
        return true;
    }
    if (s_state.m_owner != std::thread::id() || s_state.m_hasFailed) {
        static bool s_wasReported = false;
        if (!std::exchange(s_wasReported, true)) {
            std::fprintf(stderr, "[opengl] a drawing call from a thread without the context\n");
        }
        return false;
    }
    if (!MakeCurrent()) {
        std::fprintf(stderr, "[opengl] the context cannot be used\n");
        s_state.m_hasFailed = true;
        return false;
    }
    s_state.m_owner = self;
    if (!s_state.m_isReady) {
        Prepare();
    }
    return true;
}

// ── Memory for the graphics chip ─────────────────────────────────────────────────────────────────────────────────────

Block CreateBlock(size_t size) {
    Block block{};
    block.m_size = size;
    const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glCreateBuffers(1, &block.m_buffer);
    glNamedBufferStorage(block.m_buffer, static_cast<GLsizeiptr>(size), nullptr, flags);
    block.m_pMemory =
        static_cast<uint8_t*>(glMapNamedBufferRange(block.m_buffer, 0, static_cast<GLsizeiptr>(size), flags));
    if (block.m_pMemory == nullptr) {
        std::fprintf(stderr, "[opengl] there is no memory for the drawing calls\n");
        std::abort();
    }
    return block;
}

/** Valid until the picture is shown. */
Upload TakeUpload(size_t size, size_t alignment = kAlignment) {
    const auto align = [alignment](size_t place) { return (place + alignment - 1) / alignment * alignment; };
    if (s_state.m_used.empty() || align(s_state.m_used.back().m_used) + size > s_state.m_used.back().m_size) {
        const auto found = std::find_if(s_state.m_free.begin(), s_state.m_free.end(),
                                        [size](const Block& block) { return block.m_size >= size; });
        if (found != s_state.m_free.end()) {
            s_state.m_used.push_back(*found);
            s_state.m_used.back().m_used = 0;
            s_state.m_free.erase(found);
        } else {
            s_state.m_used.push_back(CreateBlock(std::max(size, kBlockSize)));
        }
    }
    Block& block = s_state.m_used.back();
    const size_t place = align(block.m_used);
    const Upload upload = {block.m_buffer, static_cast<GLintptr>(place), block.m_pMemory + place};
    block.m_used = place + size;
    s_state.m_uploaded += size;
    return upload;
}

Upload UploadBytes(const void* pData, size_t size) {
    const Upload upload = TakeUpload(size);
    std::memcpy(upload.m_pMemory, pData, size);
    return upload;
}

GLuint TakeBufferTexture() {
    if (s_state.m_usedBufferTextures == s_state.m_bufferTextures.size()) {
        glCreateTextures(GL_TEXTURE_BUFFER, 1, &s_state.m_bufferTextures.emplace_back());
    }
    return s_state.m_bufferTextures[s_state.m_usedBufferTextures++];
}

/** After the last command of a picture. */
void SendBlocks() {
    if (!s_state.m_used.empty()) {
        s_state.m_sent.push_back({glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0), std::move(s_state.m_used)});
        s_state.m_used.clear();
    }
    s_state.m_streams.clear();
    s_state.m_streamTextures.clear();
    s_state.m_usedBufferTextures = 0;
    s_state.m_vertexConstants = s_state.m_pixelConstants = {};
    // Never more than two pictures behind the game.
    constexpr size_t kMostSent = 2;
    constexpr GLuint64 kOneSecond = 1000000000;
    while (!s_state.m_sent.empty()) {
        Sent& sent = s_state.m_sent.front();
        const bool mustWait = s_state.m_sent.size() > kMostSent;
        const GLenum result = glClientWaitSync(sent.m_sync, GL_SYNC_FLUSH_COMMANDS_BIT, mustWait ? kOneSecond : 0);
        if (result != GL_ALREADY_SIGNALED && result != GL_CONDITION_SATISFIED) {
            break;
        }
        glDeleteSync(sent.m_sync);
        s_state.m_free.insert(s_state.m_free.end(), sent.m_blocks.begin(), sent.m_blocks.end());
        s_state.m_sent.erase(s_state.m_sent.begin());
    }
}

// ── Targets ──────────────────────────────────────────────────────────────────────────────────────────────────────────

GLenum GetTargetFormat(uint32_t dataFormat) {
    switch (dataFormat) {
    case 0x04:                                      // 5, 6, 5 bits
    case 0x06: return GL_RGBA8;
    case 0x07: case 0x36: case 0x3F:                // 10 bits, integer or floating point
    case 0x1D: case 0x20: return GL_RGBA16F;
    case 0x0D: case 0x1F: return GL_RG16F;          // the first one has numbers from -32 to 32
    case 0x1E: return GL_R16F;
    case 0x24: return GL_R32F;
    case 0x26: return GL_RGBA32F;
    default:
        std::fprintf(stderr, "[opengl] targets of the format 0x%02X are not known\n", dataFormat);
        return GL_RGBA8;
    }
}

void CreateTargetTexture(Target& target) {
    target.m_scale = GetScale(target.m_width, target.m_height);
    glCreateTextures(GL_TEXTURE_2D, 1, &target.m_name);
    CreateStorage(target.m_name, 1, target.m_format, ToPixels(static_cast<int32_t>(target.m_width), target.m_scale),
                  ToPixels(static_cast<int32_t>(target.m_height), target.m_scale));
    if (target.m_format == GL_DEPTH32F_STENCIL8) {
        const float depth = 1.0f;
        glClearTexImage(target.m_name, 0, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
    } else {
        glClearTexImage(target.m_name, 0, GL_RGBA, GL_FLOAT, nullptr);
    }
}

/** Between two pictures: does what the player has chosen. */
void ChoosePictureSize() {
    static const float kScales[] = {1.0f, 1.5f, 2.0f, 3.0f};    // 720, 1080, 1440 and 2160 lines
    const int wanted = hostSettings_Get(HOST_SETTING_RESOLUTION);
    if (std::exchange(s_state.m_wantedSize, wanted) != wanted) {
        s_state.m_size = wanted;
    }
    for (;;) {
        if (std::exchange(s_state.m_lacksMemory, false) && s_state.m_size > 0) {
            --s_state.m_size;
            std::fprintf(stderr, "[opengl] there is not enough memory, the picture gets %d lines\n",
                         ToPixels(kScreenHeight, kScales[s_state.m_size]));
        }
        const float scale = kScales[s_state.m_size];
        if (scale == s_state.m_pictureScale) {
            break;
        }
        s_state.m_pictureScale = scale;
        for (const auto& [attachments, framebuffer] : std::exchange(s_state.m_framebuffers, {})) {
            glDeleteFramebuffers(1, &framebuffer);
        }
        for (auto& [key, target] : s_state.m_targets) {
            if (target.m_scale != GetScale(target.m_width, target.m_height)) {
                glDeleteTextures(1, &target.m_name);
                CreateTargetTexture(target);
            }
        }
        ResizeTargetTextures();
    }
    int width, height;
    GetWindowSize(width, height);
    s_state.m_isUpscaled = hostSettings_Get(HOST_SETTING_UPSCALER) != 0 &&
                           std::min(width, height * 16 / 9) > ToPixels(kScreenWidth, s_state.m_pictureScale);
}

const Target* GetTarget(D3DResource* pSurface, bool isDepthStencil) {
    if (pSurface == nullptr) {
        return nullptr;
    }
    host::Size size = host::GetSize(*pSurface);
    if (s_state.m_tiledWidth != 0) {
        size.m_width = s_state.m_tiledWidth;
        size.m_height = s_state.m_tiledHeight;
    }
    const uint32_t dataFormat = host::Field(pSurface->m_address, 0, 6);
    Target& target = s_state.m_targets[{pSurface->m_base & 0xFFF, dataFormat, size.m_width, size.m_height}];
    if (target.m_name == 0) {
        target.m_width = size.m_width;
        target.m_height = size.m_height;
        // The game asks for 4 samples for each pixel of the court. They are never made.
        target.m_format = isDepthStencil ? GL_DEPTH32F_STENCIL8 : GetTargetFormat(dataFormat);
        CreateTargetTexture(target);
    }
    return &target;
}

Attachments GetAttachments(const hostDrawState& state) {
    Attachments attachments{};
    for (int i = 0; i < 4; ++i) {
        attachments.m_pColors[i] = GetTarget(state.m_ppRenderTargets[i], false);
    }
    attachments.m_pDepthStencil = GetTarget(state.m_pDepthStencil, true);
    return attachments;
}

/** False if there is no target. */
bool BindTargets(const Attachments& attachments) {
    uint32_t width = 0x4000;
    uint32_t height = 0x4000;
    const auto limit = [&](const Target* pTarget) {
        if (pTarget != nullptr) {
            width = std::min(width, pTarget->m_width);
            height = std::min(height, pTarget->m_height);
            s_state.m_scale = pTarget->m_scale;    // the same for all of them
        }
    };
    std::for_each_n(attachments.m_pColors, 4, limit);
    limit(attachments.m_pDepthStencil);
    if (width == 0x4000) {
        return false;
    }
    if (attachments.m_pColors[0] != nullptr) {
        s_state.m_pLastColor = attachments.m_pColors[0];
    }
    s_state.m_width = width;
    s_state.m_height = height;
    GLuint& framebuffer = s_state.m_framebuffers[attachments];
    if (framebuffer == 0) {
        glCreateFramebuffers(1, &framebuffer);
        GLenum buffers[4] = {GL_NONE, GL_NONE, GL_NONE, GL_NONE};
        for (GLenum i = 0; i < 4; ++i) {
            if (attachments.m_pColors[i] != nullptr) {
                buffers[i] = GL_COLOR_ATTACHMENT0 + i;
                glNamedFramebufferTexture(framebuffer, buffers[i], attachments.m_pColors[i]->m_name, 0);
            }
        }
        glNamedFramebufferDrawBuffers(framebuffer, 4, buffers);
        if (attachments.m_pDepthStencil != nullptr) {
            glNamedFramebufferTexture(framebuffer, GL_DEPTH_STENCIL_ATTACHMENT, attachments.m_pDepthStencil->m_name, 0);
        }
        const GLenum status = glCheckNamedFramebufferStatus(framebuffer, GL_DRAW_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            std::fprintf(stderr, "[opengl] targets of %ux%u cannot be used: %x\n", width, height, status);
        }
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
    return true;
}

void SetColorMask(GLuint target, uint32_t mask) {
    glColorMaski(target, (mask & 1) != 0, (mask & 2) != 0, (mask & 4) != 0, (mask & 8) != 0);
}

// ── Shaders ──────────────────────────────────────────────────────────────────────────────────────────────────────────

/** Translated and compiled at the first use. */
Shader* GetShader(uint32_t number, bool isPixelShader) {
    Shader& shader = s_state.m_shaders[number - 1];
    if (!shader.m_isTranslated) {
        shader.m_isTranslated = true;
        try {
            shader.m_glsl = TranslateShader(shader.m_pContainer, shader.m_size);
            shader.m_name = CompileShader(isPixelShader ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER, shader.m_glsl.m_text.c_str(),
                                          std::to_string(number).c_str());
        } catch (const std::exception& error) {
            std::fprintf(stderr, "[opengl] shader %u: %s\n", number, error.what());
        }
    }
    return shader.m_name != 0 ? &shader : nullptr;
}

const Program& GetProgram(uint32_t vertexShader, uint32_t pixelShader) {
    const uint64_t key = static_cast<uint64_t>(vertexShader) << 32 | pixelShader;
    const auto [found, isNew] = s_state.m_programs.try_emplace(key);
    Program& program = found->second;
    if (!isNew || vertexShader == 0) {
        return program;
    }
    const Shader* const pVertex = GetShader(vertexShader, false);
    const Shader* const pPixel = pixelShader != 0 ? GetShader(pixelShader, true) : nullptr;
    if (pVertex == nullptr || (pixelShader != 0 && pPixel == nullptr)) {
        return program;
    }
    program.m_name = LinkProgram(pVertex->m_name, pPixel != nullptr ? pPixel->m_name : 0);
    program.m_pVertex = &pVertex->m_glsl;
    program.m_samplers = pVertex->m_glsl.m_samplers;
    if (pPixel != nullptr) {
        program.m_samplers.insert(program.m_samplers.end(), pPixel->m_glsl.m_samplers.begin(), pPixel->m_glsl.m_samplers.end());
        program.m_pixelConstantCount = pPixel->m_glsl.m_constantCount;
    }
    return program;
}

// ── The state of a drawing call ──────────────────────────────────────────────────────────────────────────────────────

/** The number of an input in USAGE_LOCATIONS of XenosRecomp. */
int GetInputNumber(uint32_t usage, uint32_t usageIndex) {
    struct Range {
        uint8_t m_usage, m_firstIndex, m_count, m_number;
    };
    static const Range kRanges[] = {
        {0, 0, 4, 0},     // position
        {3, 0, 4, 4},     // normal
        {6, 0, 4, 8},     // tangent
        {7, 0, 1, 12},    // binormal
        {5, 0, 4, 13},    // texture coordinates
        {10, 0, 1, 17},   // colour
        {2, 0, 1, 18},    // numbers of the bones
        {1, 0, 1, 19},    // weights of the bones
        {5, 4, 11, 20},
    };
    for (const Range& range : kRanges) {
        if (usage == range.m_usage && usageIndex >= range.m_firstIndex &&
            usageIndex < static_cast<uint32_t>(range.m_firstIndex + range.m_count)) {
            return static_cast<int>(range.m_number + usageIndex - range.m_firstIndex);
        }
    }
    return -1;
}

struct VertexFormat {
    uint32_t m_type;
    GLint    m_size;
    GLenum   m_partType;
    bool     m_isNormalized;
    uint8_t  m_floatCount;    // parts that are floating point numbers of 32 bits
};
constexpr uint32_t kPackedIntegers = 0x1A2387;    // 10, 10, 10 and 2 bits, signed, not divided by anything
const VertexFormat kVertexFormats[] = {
    {0x2C83A4, 1, GL_FLOAT, false, 1},
    {0x2C23A5, 2, GL_FLOAT, false, 2},
    {0x2A23B9, 3, GL_FLOAT, false, 3},
    {0x1A23A6, 4, GL_FLOAT, false, 4},
    {0x182886, GL_BGRA, GL_UNSIGNED_BYTE, true, 0},
    {kPackedIntegers, 4, GL_INT_2_10_10_10_REV, true, 0},
    {0x2C235F, 2, GL_HALF_FLOAT, false, 0},
    {0x1A2360, 4, GL_HALF_FLOAT, false, 0},
};

const VertexFormat* FindVertexFormat(uint32_t type) {
    for (const VertexFormat& format : kVertexFormats) {
        if (format.m_type == type) {
            return &format;
        }
    }
    static bool s_wasReported = false;
    if (!std::exchange(s_wasReported, true)) {
        std::fprintf(stderr, "[opengl] vertex inputs of the type 0x%X are not known\n", type);
    }
    return nullptr;
}

void MarkInteger(SharedConstants& constants, uint32_t usage, uint32_t usageIndex) {
    const uint32_t bit = 1u << usageIndex;
    switch (usage) {
    case 1: constants.m_integerBlendWeights |= bit; break;
    case 3: constants.m_integerNormals |= bit; break;
    case 5: constants.m_integerTexCoords |= bit; break;
    case 6: constants.m_integerTangents |= bit; break;
    case 7: constants.m_integerBinormals |= bit; break;
    default: break;
    }
}

/** Where the shader finds each of its inputs. An input that the game does not give is 0, 0, 0, 1. */
void SetInputs(const hostDrawState& state, const Program& program, SharedConstants& constants) {
    static uint32_t s_enabled = 0;
    uint32_t enabled = 0;
    const std::vector<uint8_t>& inputs = program.m_pVertex->m_inputs;
    for (uint32_t i = 0; i < state.m_vertexElementCount; ++i) {
        const D3DVERTEXELEMENT9& element = state.m_pVertexElements[i];
        if (element.m_type == kPackedIntegers) {
            MarkInteger(constants, element.m_usage, element.m_usageIndex);
        }
        const auto found = std::find(inputs.begin(), inputs.end(), GetInputNumber(element.m_usage, element.m_usageIndex));
        const VertexFormat* const pFormat = found != inputs.end() ? FindVertexFormat(element.m_type) : nullptr;
        if (pFormat == nullptr || element.m_stream >= kStreamCount) {
            continue;
        }
        const GLuint location = static_cast<GLuint>(found - inputs.begin());
        glVertexAttribFormat(location, pFormat->m_size, pFormat->m_partType, pFormat->m_isNormalized, element.m_offset);
        glVertexAttribBinding(location, element.m_stream);
        enabled |= 1u << location;
    }
    for (uint32_t i = 0; program.m_pVertex->m_placeInput >= 0 && i < 4; ++i) {
        const GLuint location = static_cast<GLuint>(program.m_pVertex->m_placeInput) + i;
        glVertexAttribFormat(location, 4, GL_FLOAT, GL_FALSE, i * sizeof(float[4]));
        glVertexAttribBinding(location, kPlaceStream);
        enabled |= 1u << location;
    }
    for (uint32_t changed = enabled ^ s_enabled; changed != 0; changed &= changed - 1) {
        const GLuint location = static_cast<GLuint>(__builtin_ctz(changed));
        (enabled >> location & 1) != 0 ? glEnableVertexAttribArray(location) : glDisableVertexAttribArray(location);
    }
    s_enabled = enabled;
}

bool IsInput(const Program& program, const D3DVERTEXELEMENT9& element) {
    const std::vector<uint8_t>& inputs = program.m_pVertex->m_inputs;
    return std::find(inputs.begin(), inputs.end(), GetInputNumber(element.m_usage, element.m_usageIndex)) != inputs.end();
}

/** The shader looks up any vertex of the stream. */
bool IsIndexed(const Program& program, const D3DVERTEXELEMENT9& element) {
    return element.m_usage == 0 && element.m_usageIndex < 8 &&
           (program.m_pVertex->m_indexedVertices >> element.m_usageIndex & 1) != 0;
}

void ForgetOldStreams() {
    if (s_state.m_hasNewStreams.exchange(false)) {
        s_state.m_streams.clear();
        s_state.m_streamTextures.clear();
    }
}

/**
 * The vertices are copied once in each picture. A further stream can have fewer of them than the first, as Solayman's hair has
 * it: behind its end the console reads zeros
 * (github.com/xenia-canary/xenia-canary, src/xenia/gpu/dxbc_shader_translator_fetch.cc).
 */
const std::pair<const std::pair<uint32_t, uint32_t>, Upload>& GetStream(const hostDrawState& state, const Program& program,
                                                                        uint32_t number) {
    const hostDrawState::Stream& first = state.m_streams[0];
    const hostDrawState::Stream& stream = state.m_streams[number];
    size_t size = stream.m_size;
    // The shader looks bones up by their numbers, there is not one for each vertex.
    const bool isInput = std::any_of(state.m_pVertexElements, state.m_pVertexElements + state.m_vertexElementCount,
                                     [&](const D3DVERTEXELEMENT9& element) {
                                         return element.m_stream == number && IsInput(program, element);
                                     });
    if (isInput && number != 0 && first.m_stride != 0) {
        size = std::max<size_t>(size, static_cast<size_t>(first.m_size / first.m_stride) * stream.m_stride);
    }
    const auto [found, isNew] = s_state.m_streams.try_emplace({stream.m_address, static_cast<uint32_t>(size)});
    if (isNew) {
        // A whole number of vertices from the beginning of the block, so that one call can draw several meshes
        found->second = TakeUpload(size, std::lcm(kAlignment, static_cast<size_t>(stream.m_stride)));
        std::memcpy(found->second.m_pMemory, HostPointerTo<const uint8_t>(stream.m_address), stream.m_size);
        std::memset(found->second.m_pMemory + stream.m_size, 0, size - stream.m_size);
    }
    return *found;
}

void SetStreams(const hostDrawState& state, bool hasOwnVertices, const Program& program, SharedConstants& constants) {
    static uint32_t s_bound = 1;    // the first one is also set by FinishPendingDraw
    LastDraw& last = s_state.m_last;
    uint32_t used = 0;
    for (uint32_t i = 0; i < state.m_vertexElementCount; ++i) {
        const D3DVERTEXELEMENT9& element = state.m_pVertexElements[i];
        used |= IsInput(program, element) || IsIndexed(program, element) ? 1u << (element.m_stream & 0xF) : 0;
    }
    last.m_firstVertex = hasOwnVertices ? 0 : INT32_MAX;
    for (uint32_t i = 0; i < kStreamCount; ++i) {
        const hostDrawState::Stream& stream = state.m_streams[i];
        last.m_strides[i] = 0;
        if ((used >> i & 1) == 0 || stream.m_address == 0 || stream.m_stride == 0 || (i == 0 && hasOwnVertices)) {
            if ((s_bound >> i & 1) != 0 && !(i == 0 && hasOwnVertices)) {
                glBindVertexBuffer(i, 0, 0, 0);
                s_bound &= ~(1u << i);
            }
            continue;
        }
        const auto& [key, upload] = GetStream(state, program, i);
        last.m_streams[i] = upload;
        last.m_strides[i] = stream.m_stride;
        last.m_firstVertex = std::min(last.m_firstVertex, static_cast<int32_t>(upload.m_offset / stream.m_stride));
        for (uint32_t j = 0; program.m_pVertex->m_indexedVertices != 0 && j < state.m_vertexElementCount; ++j) {
            const D3DVERTEXELEMENT9& element = state.m_pVertexElements[j];
            if (element.m_stream == i && IsIndexed(program, element)) {
                GLuint& texture = s_state.m_streamTextures[key];
                if (texture == 0) {
                    texture = TakeBufferTexture();
                    glTextureBufferRange(texture, GL_R32F, upload.m_buffer, upload.m_offset,
                                         static_cast<GLsizeiptr>((key.second + 3) / 4 * 4));
                }
                glBindTextureUnit(kIndexedVerticesUnit + element.m_usageIndex, texture);
                constants.m_indexedVertices[element.m_usageIndex] = {element.m_offset / 4u, stream.m_stride / 4, {}};
            }
        }
    }
    if (last.m_firstVertex == INT32_MAX) {
        last.m_firstVertex = 0;    // no stream
    }
    s_bound |= hasOwnVertices ? 1 : 0;
    for (uint32_t i = 0; i < kStreamCount; ++i) {
        if (last.m_strides[i] != 0) {
            glBindVertexBuffer(i, last.m_streams[i].m_buffer,
                               last.m_streams[i].m_offset - static_cast<GLintptr>(last.m_firstVertex) * last.m_strides[i],
                               static_cast<GLsizei>(last.m_strides[i]));
            s_bound |= 1u << i;
        }
    }
}

/** The first vertex of the next mesh, counted from where the streams begin that OpenGL has. False: that is not possible. */
bool FindFirstVertex(const hostDrawState& state, const Program& program, int32_t& firstVertex) {
    const LastDraw& last = s_state.m_last;
    firstVertex = -1;
    for (uint32_t i = 0; i < state.m_vertexElementCount; ++i) {
        const D3DVERTEXELEMENT9& element = state.m_pVertexElements[i];
        const bool isIndexed = IsIndexed(program, element);
        const bool isInput = IsInput(program, element);
        if (!isIndexed && !isInput) {
            continue;
        }
        const uint32_t number = element.m_stream & 0xF;
        const hostDrawState::Stream& stream = state.m_streams[number];
        if (stream.m_address == 0 || stream.m_stride == 0 || stream.m_stride != last.m_strides[number]) {
            return false;
        }
        const Upload& upload = GetStream(state, program, number).second;
        const int64_t distance = upload.m_offset - last.m_streams[number].m_offset;
        if (upload.m_buffer != last.m_streams[number].m_buffer || distance % stream.m_stride != 0 ||
            (isIndexed && distance != 0)) {
            return false;
        }
        if (!isInput) {
            continue;
        }
        const int64_t first = last.m_firstVertex + distance / stream.m_stride;
        if (first < 0 || (firstVertex >= 0 && first != firstVertex)) {
            return false;
        }
        firstVertex = static_cast<int32_t>(first);
    }
    return firstVertex >= 0;
}

/** rect: in pixels of the game. */
void SetScissor(const hostRect& rect, float scale) {
    const GLint left = ToPixels(rect.m_left, scale);
    const GLint top = ToPixels(rect.m_top, scale);
    glScissor(left, top, ToPixels(rect.m_right, scale) - left, ToPixels(rect.m_bottom, scale) - top);
}

/** Puts pixels and the two conventions for the centre of a pixel right. */
void SetPosition(const hostDrawState& state, SharedConstants& constants) {
    const auto get = [&state](uint32_t renderState) { return state.m_pRenderStates[renderState / 4]; };
    const float width = static_cast<float>(s_state.m_width);
    const float height = static_cast<float>(s_state.m_height);
    // Without D3DRS_HALFPIXELOFFSET a pixel has its centre at a whole number; in OpenGL it is half a pixel further.
    const float half = get(D3DRS_HALFPIXELOFFSET) == 0 ? 1.0f : 0.0f;
    D3DVIEWPORT9 area = {0, 0, s_state.m_width, s_state.m_height, 0.0f, 1.0f};
    if (get(D3DRS_VIEWPORTENABLE) != 0) {
        area = state.m_viewport;
        area.m_x = std::min(area.m_x, s_state.m_width);
        area.m_y = std::min(area.m_y, s_state.m_height);
        area.m_width = std::min(area.m_width, s_state.m_width - area.m_x);
        area.m_height = std::min(area.m_height, s_state.m_height - area.m_y);
        constants.m_positionScale[0] = 1.0f;
        constants.m_positionScale[1] = 1.0f;
        constants.m_positionOffset[0] = half / static_cast<float>(std::max(area.m_width, 1u));
        constants.m_positionOffset[1] = -half / static_cast<float>(std::max(area.m_height, 1u));
    } else {
        constants.m_positionScale[0] = 2.0f / width;
        constants.m_positionScale[1] = -2.0f / height;
        constants.m_positionOffset[0] = -1.0f + half / width;
        constants.m_positionOffset[1] = 1.0f - half / height;
    }
    // The offsets above stay half a pixel of the game: its shaders count on that when they read another target.
    const float scale = s_state.m_scale;
    glViewportIndexedf(0, static_cast<float>(area.m_x) * scale, static_cast<float>(area.m_y) * scale,
                       static_cast<float>(area.m_width) * scale, static_cast<float>(area.m_height) * scale);
    const GLint left = static_cast<GLint>(area.m_x);
    const GLint top = static_cast<GLint>(area.m_y);
    SetScissor({left, top, left + static_cast<GLint>(area.m_width), top + static_cast<GLint>(area.m_height)}, scale);
    glDepthRangef(area.m_minZ, area.m_maxZ);
    constants.m_positionStep = 1.0f / scale;
    constants.m_pictureSize[0] = static_cast<float>(kScreenWidth) * s_state.m_pictureScale;
    constants.m_pictureSize[1] = static_cast<float>(kScreenHeight) * s_state.m_pictureScale;
}

void SetTextures(const hostDrawState& state, const Program& program) {
    for (const GlslShader::Sampler& sampler : program.m_samplers) {
        D3DResource* const pResource = state.m_ppTextures[sampler.m_slot];
        const Texture* const pTexture = pResource != nullptr ? GetTexture(pResource) : nullptr;
        const bool fits = pTexture != nullptr && pTexture->m_kind == sampler.m_kind;
        glBindTextureUnit(sampler.m_slot, fits ? pTexture->m_name : GetEmptyTexture(sampler.m_kind));
        glBindSampler(sampler.m_slot, GetSampler(state.m_pSamplerStates[sampler.m_slot]));
    }
}

void Enable(GLenum capability, bool isOn) {
    isOn ? glEnable(capability) : glDisable(capability);
}

GLenum GetComparison(uint32_t function) {
    return GL_NEVER + (function & 7);    // the same order as D3DCMPFUNC
}

GLenum GetStencilOperation(uint32_t operation) {
    static const GLenum kOperations[8] = {GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
    return kOperations[operation & 7];
}

GLenum GetBlendFactor(uint32_t blend) {
    switch (blend) {
    case 0:  return GL_ZERO;
    case 4:  return GL_SRC_COLOR;
    case 5:  return GL_ONE_MINUS_SRC_COLOR;
    case 6:  return GL_SRC_ALPHA;
    case 7:  return GL_ONE_MINUS_SRC_ALPHA;
    case 8:  return GL_DST_COLOR;
    case 9:  return GL_ONE_MINUS_DST_COLOR;
    case 10: return GL_DST_ALPHA;
    case 11: return GL_ONE_MINUS_DST_ALPHA;
    case 12: return GL_CONSTANT_COLOR;
    case 13: return GL_ONE_MINUS_CONSTANT_COLOR;
    case 14: return GL_CONSTANT_ALPHA;
    case 15: return GL_ONE_MINUS_CONSTANT_ALPHA;
    case 16: return GL_SRC_ALPHA_SATURATE;
    default: return GL_ONE;
    }
}

GLenum GetBlendOperation(uint32_t operation) {
    switch (operation) {
    case 1:  return GL_FUNC_SUBTRACT;
    case 2:  return GL_MIN;
    case 3:  return GL_MAX;
    case 4:  return GL_FUNC_REVERSE_SUBTRACT;
    default: return GL_FUNC_ADD;
    }
}

void SetBlending(const uint32_t* pRenderStates) {
    const auto get = [pRenderStates](uint32_t renderState) { return pRenderStates[renderState / 4]; };
    const uint32_t kSeparateAlpha = 0x40;
    const uint32_t kSourceAlpha = 0x54;
    const uint32_t kDestinationAlpha = 0x58;
    const uint32_t kAlphaOperation = 0x5C;
    const bool isBlending = get(D3DRS_ALPHABLENDENABLE) != 0;
    Enable(GL_BLEND, isBlending);
    if (isBlending) {
        const bool isSeparate = get(kSeparateAlpha) != 0;
        glBlendFuncSeparate(GetBlendFactor(get(D3DRS_SRCBLEND)), GetBlendFactor(get(D3DRS_DESTBLEND)),
                            GetBlendFactor(get(isSeparate ? kSourceAlpha : D3DRS_SRCBLEND)),
                            GetBlendFactor(get(isSeparate ? kDestinationAlpha : D3DRS_DESTBLEND)));
        glBlendEquationSeparate(GetBlendOperation(get(D3DRS_BLENDOP)),
                                GetBlendOperation(get(isSeparate ? kAlphaOperation : D3DRS_BLENDOP)));
    }
    for (GLuint i = 0; i < 4; ++i) {
        SetColorMask(i, get(D3DRS_COLORWRITEENABLE + i * 4));
    }
}

void SetDepthStencil(const uint32_t* pRenderStates) {
    const auto get = [pRenderStates](uint32_t renderState) { return pRenderStates[renderState / 4]; };
    const uint32_t kStencilFail = 0x74;
    const uint32_t kStencilDepthFail = 0x78;
    const uint32_t kStencilMask = 0x88;
    const uint32_t kStencilWriteMask = 0x8C;
    const uint32_t kOne = 1;
    const bool testsDepth = get(D3DRS_ZENABLE) != 0;
    // Light that is added hides nothing. The game lets the flash of a hit write depth, and the fog behind it is missing in a
    // whole square then.
    const bool addsLight = get(D3DRS_ALPHABLENDENABLE) != 0 && get(D3DRS_DESTBLEND) == kOne;
    Enable(GL_DEPTH_TEST, testsDepth);
    glDepthFunc(GetComparison(get(D3DRS_ZFUNC)));
    glDepthMask(testsDepth && get(D3DRS_ZWRITEENABLE) != 0 && !addsLight);
    const bool usesStencil = get(D3DRS_STENCILENABLE) != 0;
    Enable(GL_STENCIL_TEST, usesStencil);
    if (usesStencil) {
        glStencilFunc(GetComparison(get(D3DRS_STENCILFUNC)), static_cast<GLint>(get(D3DRS_STENCILREF) & 0xFF),
                      get(kStencilMask) & 0xFF);
        glStencilOp(GetStencilOperation(get(kStencilFail)), GetStencilOperation(get(kStencilDepthFail)),
                    GetStencilOperation(get(D3DRS_STENCILPASS)));
        glStencilMask(get(kStencilWriteMask) & 0xFF);
    }
}

/**
 * With alpha to mask, for long hair and the net, the console covers as many of the four samples of a pixel as the alpha says.
 * The scene has one sample here, so a pixel is covered if at least half of them would be.
 */
void SetAlphaTest(const uint32_t* pRenderStates, SharedConstants& constants) {
    constexpr float kHalf = 0.5f;
    constexpr uint32_t kIsOn = 8;
    constexpr uint32_t kGreaterOrEqual = 6;
    const auto get = [pRenderStates](uint32_t renderState) { return pRenderStates[renderState / 4]; };
    const bool isOn = get(D3DRS_ALPHATESTENABLE) != 0;
    constants.m_alphaThreshold = static_cast<float>(get(D3DRS_ALPHAREF) & 0xFF) / 255.0f;
    if (get(D3DRS_ALPHATOMASKENABLE) != 0) {
        constants.m_alphaTest = kIsOn | kGreaterOrEqual;
        constants.m_alphaThreshold = isOn ? std::max(constants.m_alphaThreshold, kHalf) : kHalf;
    } else if (isOn) {
        constants.m_alphaTest = kIsOn | (get(D3DRS_ALPHAFUNC) & 7);
    }
}

/** Before each drawing call: also one that draws nothing has new constants, and the game sends them only once. */
void ForgetOldConstants(const hostDrawState& state) {
    s_state.m_vertexConstants.m_isOld |= state.m_hasNewVertexConstants;
    s_state.m_pixelConstants.m_isOld |= state.m_hasNewPixelConstants;
}

const Place& GetPlace(const hostDrawState& state) {
    return *static_cast<const Place*>(static_cast<const void*>(state.m_pVertexConstants[kPlaceRegister]));
}

void BindPlaces(const Place* pPlaces, size_t count) {
    const Upload places = UploadBytes(pPlaces, count * sizeof(Place));
    glBindVertexBuffer(kPlaceStream, places.m_buffer, places.m_offset, sizeof(Place));
}

/** Whether the game has sent other vertex constants than those of the last call. The place of a spectator does not count. */
bool HasOtherVertexConstants(const hostDrawState& state) {
    const std::vector<uint8_t>& last = s_state.m_last.m_vertexConstants;
    if (!s_state.m_vertexConstants.m_isOld || last.empty()) {
        return s_state.m_vertexConstants.m_isOld;
    }
    constexpr size_t kPlace = kPlaceRegister * sizeof(float[4]);
    constexpr size_t kBehind = kPlace + sizeof(Place);
    const uint8_t* const pNew = static_cast<const uint8_t*>(static_cast<const void*>(state.m_pVertexConstants));
    return std::memcmp(pNew, last.data(), kPlace) != 0 || std::memcmp(pNew + kBehind, &last[kBehind], last.size() - kBehind) != 0;
}

/**
 * Whether PrepareToDraw would set everything as it is, but for the vertices. So the calls differ in nothing that the shaders
 * read. Clears and resolves finish the calls that wait. After a fence, or when the game says that it has written to them,
 * vertices are copied anew; the calls that wait keep the copies from before.
 */
bool NeedsSameState(const hostDrawState& state) {
    const LastDraw& last = s_state.m_last;
    if (!s_state.m_mergesDraws || s_state.m_pixelConstants.m_isOld || state.m_vertexShader != last.m_vertexShader ||
        HasOtherVertexConstants(state) || state.m_pixelShader != last.m_pixelShader || state.m_booleans != last.m_booleans ||
        state.m_vertexElementCount != last.m_elements.size() ||
        std::memcmp(&state.m_viewport, &last.m_viewport, sizeof(last.m_viewport)) != 0 ||
        std::memcmp(state.m_pRenderStates, last.m_renderStates, sizeof(last.m_renderStates)) != 0 ||
        std::memcmp(state.m_pClipPlanes, last.m_clipPlanes, sizeof(last.m_clipPlanes)) != 0 ||
        std::memcmp(state.m_pVertexElements, last.m_elements.data(), last.m_elements.size() * sizeof(D3DVERTEXELEMENT9)) != 0) {
        return false;
    }
    for (const GlslShader::Sampler& sampler : GetProgram(state.m_vertexShader, state.m_pixelShader).m_samplers) {
        const uint8_t slot = sampler.m_slot;
        if (state.m_ppTextures[slot] != last.m_pTextures[slot] ||
            (state.m_ppTextures[slot] != nullptr && !IsUnchanged(state.m_ppTextures[slot])) ||
            std::memcmp(state.m_pSamplerStates[slot], last.m_samplerStates[slot], sizeof(last.m_samplerStates[slot])) != 0) {
            return false;
        }
    }
    const Attachments attachments = GetAttachments(state);
    return !(attachments < last.m_attachments) && !(last.m_attachments < attachments);
}

void KeepState(const hostDrawState& state, const Attachments& attachments) {
    LastDraw& last = s_state.m_last;
    last.m_attachments = attachments;
    last.m_vertexShader = state.m_vertexShader;
    last.m_pixelShader = state.m_pixelShader;
    last.m_booleans = state.m_booleans;
    last.m_viewport = state.m_viewport;
    std::memcpy(last.m_renderStates, state.m_pRenderStates, sizeof(last.m_renderStates));
    std::memcpy(last.m_samplerStates, state.m_pSamplerStates, sizeof(last.m_samplerStates));
    std::copy_n(state.m_ppTextures, std::size(last.m_pTextures), last.m_pTextures);
    std::memcpy(last.m_clipPlanes, state.m_pClipPlanes, sizeof(last.m_clipPlanes));
    last.m_elements.assign(state.m_pVertexElements, state.m_pVertexElements + state.m_vertexElementCount);
}

void FinishClears(const Attachments& attachments);
void FinishPendingDraw();

/** Sets everything but the vertices of hostRenderer_DrawVertices. False if nothing can be drawn. */
bool PrepareToDraw(const hostDrawState& state, bool hasOwnVertices) {
    const auto get = [&state](uint32_t renderState) { return state.m_pRenderStates[renderState / 4]; };
    ++s_state.m_drawCount;
    const Attachments attachments = GetAttachments(state);
    FinishClears(attachments);
    const Program& program = GetProgram(state.m_vertexShader, state.m_pixelShader);
    if (program.m_name == 0 || !BindTargets(attachments)) {
        ++s_state.m_skippedCount;
        return false;
    }
    glUseProgram(program.m_name);
    SetBlending(state.m_pRenderStates);
    if (attachments.m_pDepthStencil != nullptr) {
        SetDepthStencil(state.m_pRenderStates);
    } else {
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
    }
    const uint32_t cullMode = get(D3DRS_CULLMODE);    // bit 0 the front, 1 the back, 2 clockwise is the front
    glFrontFace((cullMode & 4) != 0 ? GL_CW : GL_CCW);
    Enable(GL_CULL_FACE, (cullMode & 3) != 0);
    glCullFace((cullMode & 2) != 0 ? GL_BACK : GL_FRONT);
    const uint32_t kLines = 0x25;
    glPolygonMode(GL_FRONT_AND_BACK, get(D3DRS_FILLMODE) == kLines ? GL_LINE : GL_FILL);

    SharedConstants constants{};
    constants.m_booleans = state.m_booleans;
    SetAlphaTest(state.m_pRenderStates, constants);
    const uint32_t planes = get(D3DRS_CLIPPLANEENABLE) & 0x3F;
    Enable(GL_CLIP_DISTANCE0, planes != 0);
    if (planes != 0) {
        constants.m_isClipPlaneEnabled = 1;    // the shaders know one plane, and the game never uses more
        std::memcpy(constants.m_clipPlane, state.m_pClipPlanes[__builtin_ctz(planes)], sizeof(constants.m_clipPlane));
    }
    SetPosition(state, constants);
    SetTextures(state, program);
    SetInputs(state, program, constants);
    SetStreams(state, hasOwnVertices, program, constants);

    const auto bind = [](GLuint binding, const Upload& upload, size_t size) {
        glBindBufferRange(GL_UNIFORM_BUFFER, binding, upload.m_buffer, upload.m_offset, static_cast<GLsizeiptr>(size));
    };
    // Only as many as the shader reads: before each call the PS5's library goes through all bytes that are bound.
    const auto bindConstants = [&bind](GLuint binding, Constants& kept, const void* pConstants, uint32_t count) {
        const size_t size = (s_state.m_hasFewConstants ? count : 256) * sizeof(float[4]);
        if (kept.m_isOld || kept.m_size < size) {
            kept = {size != 0 ? UploadBytes(pConstants, size) : Upload{}, size, false};
        }
        if (size != 0) {    // 0: no pixel shader
            bind(binding, kept.m_upload, size);
        }
    };
    bindConstants(kVertexConstantsBinding, s_state.m_vertexConstants, state.m_pVertexConstants,
                  program.m_pVertex->m_constantCount);
    s_state.m_last.m_vertexConstants.clear();
    if (program.m_pVertex->m_placeInput >= 0 && !hasOwnVertices) {
        const uint8_t* const pConstants = static_cast<const uint8_t*>(static_cast<const void*>(state.m_pVertexConstants));
        s_state.m_last.m_vertexConstants.assign(pConstants, pConstants + program.m_pVertex->m_constantCount * sizeof(float[4]));
    }
    if (program.m_pVertex->m_placeInput >= 0) {
        BindPlaces(&GetPlace(state), 1);
    }
    bindConstants(kPixelConstantsBinding, s_state.m_pixelConstants, state.m_pPixelConstants,
                  program.m_pixelConstantCount);
    bind(kSharedConstantsBinding, UploadBytes(&constants, sizeof(constants)), sizeof(constants));
    KeepState(state, attachments);
    return true;
}

// ── Drawing ──────────────────────────────────────────────────────────────────────────────────────────────────────────

/** The primitive types of the console. */
enum Primitive : uint32_t {
    kPoints = 1, kLines = 2, kLineStrip = 3, kTriangles = 4, kTriangleFan = 5, kTriangleStrip = 6, kRectangles = 8,
    kQuads = 13
};

/**
 * False if it has to become single triangles; see MakeTriangles. OpenGL does not have all of them. It does have strips and
 * fans, but before and after each of those the PS5's library waits until the graphics chip has nothing left to do.
 */
bool GetPrimitiveType(uint32_t primitive, GLenum& type) {
    switch (primitive) {
    case kPoints:        type = GL_POINTS; return true;
    case kLines:         type = GL_LINES; return true;
    case kLineStrip:     type = GL_LINE_STRIP; return true;
    case kTriangles:     type = GL_TRIANGLES; return true;
    default:             type = GL_TRIANGLES; return false;
    }
}

/** Indices of single triangles. Rectangles have their fourth corners behind the others. */
template <typename GetIndex>
std::vector<uint32_t> MakeTriangles(uint32_t primitive, uint32_t count, GetIndex getIndex) {
    std::vector<uint32_t> triangles;
    const auto add = [&triangles](uint32_t a, uint32_t b, uint32_t c) { triangles.insert(triangles.end(), {a, b, c}); };
    switch (primitive) {
    case kTriangles:
        for (uint32_t i = 0; i + 2 < count; i += 3) {
            add(getIndex(i), getIndex(i + 1), getIndex(i + 2));
        }
        break;
    case kQuads:
        for (uint32_t i = 0; i + 3 < count; i += 4) {
            add(getIndex(i), getIndex(i + 1), getIndex(i + 2));
            add(getIndex(i), getIndex(i + 2), getIndex(i + 3));
        }
        break;
    case kRectangles:
        for (uint32_t i = 0; i < count / 3; ++i) {
            add(i * 3, i * 3 + 1, i * 3 + 2);
            add(i * 3 + 2, i * 3 + 1, count + i);
        }
        break;
    case kTriangleStrip:
        for (uint32_t i = 0; i + 2 < count; ++i) {
            const uint32_t odd = i & 1;     // every second triangle of a strip has the other direction
            add(getIndex(i + odd), getIndex(i + 1 - odd), getIndex(i + 2));
        }
        break;
    case kTriangleFan:
        for (uint32_t i = 1; i + 1 < count; ++i) {
            add(getIndex(0), getIndex(i), getIndex(i + 1));
        }
        break;
    default:
        std::fprintf(stderr, "[opengl] primitives of the type %u are not known\n", primitive);
        break;
    }
    return triangles;
}

/**
 * The highest index ends a strip and the next one begins. OpenGL can do that too, but the PS5's library then draws each strip
 * by itself and writes a line to the log for it, hundreds in a picture. So strips become single triangles, or lines.
 */
template <typename Index>
std::vector<Index> SplitStrips(const Index* pIndices, uint32_t count, bool isTriangles) {
    constexpr Index kCut = static_cast<Index>(~Index{0});
    const uint32_t cornerCount = isTriangles ? 3 : 2;
    std::vector<Index> list;
    list.reserve(static_cast<size_t>(count) * cornerCount);
    uint32_t length = 0;    // of the strip so far
    for (uint32_t i = 0; i < count; ++i) {
        if (pIndices[i] == kCut) {
            length = 0;
            continue;
        }
        if (++length < cornerCount) {
            continue;
        }
        const Index* const p = pIndices + i - (cornerCount - 1);
        if (!isTriangles) {
            list.insert(list.end(), {p[0], p[1]});
        } else if (p[0] != p[1] && p[1] != p[2] && p[0] != p[2]) {
            const bool isOdd = (length & 1) == 0;    // every second triangle of a strip has the other direction
            list.insert(list.end(), {p[isOdd ? 1 : 0], p[isOdd ? 0 : 1], p[2]});
        }
    }
    return list;
}

void DrawElements(GLenum type, uint32_t count, bool isLong, const Upload& indices, int32_t baseVertex, size_t placeCount = 1) {
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices.m_buffer);
    const GLenum kind = isLong ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
    const void* const pFirst = reinterpret_cast<const void*>(indices.m_offset);
    if (placeCount == 1) {
        glDrawElementsBaseVertex(type, static_cast<GLsizei>(count), kind, pFirst, baseVertex);
    } else {
        glDrawElementsInstancedBaseVertex(type, static_cast<GLsizei>(count), kind, pFirst, static_cast<GLsizei>(placeCount),
                                          baseVertex);
    }
}

template <typename Index>
const StripList& GetStripList(uint32_t address, uint32_t count, bool isTriangles) {
    constexpr size_t kMostBytes = 64 << 20;
    constexpr uint32_t kMostChanges = 3;
    if (s_state.m_stripBytes > kMostBytes) {    // those of other courts and players are in there too
        FinishPendingDraw();
        for (const auto& [key, list] : s_state.m_stripLists) {
            glDeleteBuffers(1, &list.m_buffer);
        }
        s_state.m_stripLists.clear();
        s_state.m_stripBytes = 0;
    }
    const Index* const pIndices = HostPointerTo<const Index>(address);
    const size_t size = count * sizeof(Index);
    StripList& kept = s_state.m_stripLists[{address, count, sizeof(Index) * 2 + isTriangles}];
    if (kept.m_buffer != 0 && std::memcmp(kept.m_source.data(), pIndices, size) == 0) {
        return kept;
    }
    FinishPendingDraw();    // it can need the old one
    if (kept.m_buffer != 0) {
        glDeleteBuffers(1, &kept.m_buffer);     // OpenGL keeps it until it has been drawn
        kept.m_buffer = 0;
    }
    const std::vector<Index> list = SplitStrips(pIndices, count, isTriangles);
    const uint8_t* const pList = reinterpret_cast<const uint8_t*>(list.data());
    const size_t listSize = list.size() * sizeof(Index);
    kept.m_count = static_cast<uint32_t>(list.size());
    kept.m_list.assign(pList, pList + listSize);
    if (list.empty()) {
        return kept;
    }
    const auto [lowest, highest] = std::minmax_element(list.begin(), list.end());
    kept.m_lowest = *lowest;
    kept.m_highest = *highest;
    if (++kept.m_changes <= kMostChanges) {
        const uint8_t* const pBytes = reinterpret_cast<const uint8_t*>(pIndices);
        kept.m_source.assign(pBytes, pBytes + size);
        glCreateBuffers(1, &kept.m_buffer);
        glNamedBufferStorage(kept.m_buffer, static_cast<GLsizeiptr>(listSize), pList, 0);
        s_state.m_stripBytes += size + listSize * 2;
    }
    return kept;
}

void DrawList(GLenum type, bool isLong, const StripList& list, int32_t baseVertex, size_t placeCount = 1) {
    const Upload indices = list.m_buffer != 0 ? Upload{list.m_buffer, 0, nullptr}
                                              : UploadBytes(list.m_list.data(), list.m_list.size());
    DrawElements(type, list.m_count, isLong, indices, baseVertex, placeCount);
}

/** Together with the calls before it, if it needs the same state. */
void DrawTriangleStrips(const hostDrawState& state, const StripList& list, int32_t baseVertex) {
    // The indices have 16 bits, and the last value can mean the end of a strip. And before each call the PS5's library goes
    // through all memory between its first and its last vertex: 0.5 MB take it 0.02 ms, a call of its own 0.03 ms.
    constexpr int32_t kMostVertices = 0xFFFF;
    constexpr int64_t kMostUnusedBytes = 512 << 10;
    PendingDraw& draw = s_state.m_pending;
    const GlslShader* const pVertexShader = GetProgram(state.m_vertexShader, state.m_pixelShader).m_pVertex;
    const bool hasPlace = pVertexShader != nullptr && pVertexShader->m_placeInput >= 0;
    const auto add = [&](int32_t firstVertex) {
        firstVertex += baseVertex;
        if (hasPlace) {
            if (!draw.m_strips.empty() && (draw.m_strips[0].m_pList != &list || draw.m_strips[0].m_firstVertex != firstVertex)) {
                return false;
            }
            draw.m_places.push_back(GetPlace(state));
            if (!draw.m_strips.empty()) {
                return true;
            }
        }
        const int32_t lowest = std::min(draw.m_lowest, firstVertex + static_cast<int32_t>(list.m_lowest));
        const int32_t highest = std::max(draw.m_highest, firstVertex + static_cast<int32_t>(list.m_highest));
        if (!draw.m_strips.empty()) {
            const uint32_t* const pStrides = s_state.m_last.m_strides;
            const int64_t unused = static_cast<int64_t>(highest) - lowest - (draw.m_highest - draw.m_lowest) -
                                   (list.m_highest - list.m_lowest);
            if (highest - lowest >= kMostVertices ||
                unused * std::accumulate(pStrides, pStrides + kStreamCount, 0) > kMostUnusedBytes) {
                return false;
            }
        }
        draw.m_strips.push_back({&list, firstVertex});
        draw.m_lowest = lowest;
        draw.m_highest = highest;
        return true;
    };
    int32_t firstVertex;
    if (draw.m_isWaiting && !draw.m_strips.empty() && NeedsSameState(state) &&
        FindFirstVertex(state, GetProgram(state.m_vertexShader, state.m_pixelShader), firstVertex) && add(firstVertex)) {
        ++s_state.m_drawCount;
        ++s_state.m_mergedCount;
        return;
    }
    FinishPendingDraw();
    if (PrepareToDraw(state, false) && list.m_count != 0) {
        draw.m_strips.clear();
        draw.m_places.clear();
        draw.m_lowest = INT32_MAX;
        draw.m_highest = INT32_MIN;
        draw.m_isWaiting = add(s_state.m_last.m_firstVertex);
    }
}

/** The position is a sum of the others because a rectangle on the screen is meant. */
void CompleteRectangles(PendingDraw& draw) {
    const uint32_t stride = draw.m_stride;
    uint8_t* const pVertices = draw.m_vertices.data() + static_cast<size_t>(draw.m_first) * stride;
    for (uint32_t i = 0; i < draw.m_count / 3; ++i) {
        const uint8_t* const pCorners = pVertices + static_cast<size_t>(i) * 3 * stride;
        uint8_t* const pFourth = pVertices + static_cast<size_t>(draw.m_count + i) * stride;
        std::memcpy(pFourth, pCorners + stride, stride);
        for (const D3DVERTEXELEMENT9& element : s_state.m_last.m_elements) {
            const VertexFormat* const pFormat = FindVertexFormat(element.m_type);
            for (uint32_t part = 0; pFormat != nullptr && part < pFormat->m_floatCount; ++part) {
                float corners[3];
                for (uint32_t corner = 0; corner < 3; ++corner) {
                    std::memcpy(&corners[corner], pCorners + corner * stride + element.m_offset + part * 4, 4);
                }
                const float fourth = corners[1] + corners[2] - corners[0];
                std::memcpy(pFourth + element.m_offset + part * 4, &fourth, 4);
            }
        }
    }
}

/** The vertices of the last hostRenderer_DrawVertices are there now. */
void AddTriangles(PendingDraw& draw) {
    if (draw.m_primitiveType == kRectangles) {
        CompleteRectangles(draw);
    }
    for (const uint32_t index : MakeTriangles(draw.m_primitiveType, draw.m_count, [](uint32_t i) { return i; })) {
        draw.m_triangles.push_back(draw.m_first + index);
    }
}

void FinishStrips(const PendingDraw& draw) {
    const PendingDraw::Strips& first = draw.m_strips[0];
    if (draw.m_strips.size() == 1) {
        if (draw.m_places.size() > 1) {
            BindPlaces(draw.m_places.data(), draw.m_places.size());
        }
        DrawList(GL_TRIANGLES, false, *first.m_pList, first.m_firstVertex, std::max<size_t>(draw.m_places.size(), 1));
        return;
    }
    uint32_t count = 0;
    for (const PendingDraw::Strips& strips : draw.m_strips) {
        count += strips.m_pList->m_count;
    }
    const Upload indices = TakeUpload(count * sizeof(uint16_t));
    uint16_t* pTo = reinterpret_cast<uint16_t*>(indices.m_pMemory);
    for (const PendingDraw::Strips& strips : draw.m_strips) {
        const uint16_t* const pFrom = reinterpret_cast<const uint16_t*>(strips.m_pList->m_list.data());
        const int32_t distance = strips.m_firstVertex - draw.m_lowest;
        pTo = std::transform(pFrom, pFrom + strips.m_pList->m_count, pTo,
                             [distance](uint16_t index) { return static_cast<uint16_t>(index + distance); });
    }
    DrawElements(GL_TRIANGLES, count, false, indices, draw.m_lowest);
}

/** Every command begins with it, unless it is a drawing call that needs the same state. */
void FinishPendingDraw() {
    PendingDraw& draw = s_state.m_pending;
    if (!std::exchange(draw.m_isWaiting, false)) {
        return;
    }
    if (!draw.m_strips.empty()) {
        FinishStrips(draw);
        return;
    }
    GLenum type;
    const bool isWhole = GetPrimitiveType(draw.m_primitiveType, type) && draw.m_first == 0;
    if (!isWhole) {
        AddTriangles(draw);
    }
    const Upload vertices = UploadBytes(draw.m_vertices.data(), draw.m_vertices.size());
    glBindVertexBuffer(0, vertices.m_buffer, vertices.m_offset, static_cast<GLsizei>(draw.m_stride));
    if (isWhole) {
        glDrawArrays(type, 0, static_cast<GLsizei>(draw.m_count));
    } else if (!draw.m_triangles.empty()) {
        DrawElements(type, static_cast<uint32_t>(draw.m_triangles.size()), true,
                     UploadBytes(draw.m_triangles.data(), draw.m_triangles.size() * sizeof(uint32_t)), 0);
    }
}

// ── Copies and clears ────────────────────────────────────────────────────────────────────────────────────────────────

/** glClearBuffer takes the PS5's library two calls for colour and depth, and small targets its processor. So this draws. */
void ClearWithTriangle(const Clear& clear) {
    glViewport(0, 0, ToPixels(static_cast<int32_t>(s_state.m_width), s_state.m_scale),
               ToPixels(static_cast<int32_t>(s_state.m_height), s_state.m_scale));
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_CLIP_DISTANCE0);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glUseProgram(clear.m_colorMask != 0 ? s_state.m_fill : s_state.m_fillDepth);
    glProgramUniform4fv(s_state.m_fill, 0, 1, clear.m_color);
    SetColorMask(0, clear.m_colorMask);
    for (GLint i = 1; i < 4; ++i) {
        SetColorMask(static_cast<GLuint>(i), clear.m_colorMask);
        if (clear.m_attachments.m_pColors[i] != nullptr) {
            glClearBufferfv(GL_COLOR, i, clear.m_color);
        }
        SetColorMask(static_cast<GLuint>(i), 0);
    }
    Enable(GL_DEPTH_TEST, clear.m_clearsDepth);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_TRUE);
    glDepthRangef(clear.m_depth, clear.m_depth);
    Enable(GL_STENCIL_TEST, clear.m_clearsStencil);
    glStencilFunc(GL_ALWAYS, static_cast<GLint>(clear.m_stencil & 0xFF), 0xFF);
    glStencilOp(GL_REPLACE, GL_REPLACE, GL_REPLACE);
    glStencilMask(0xFF);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void ClearNow(const Clear& clear) {
    if (!BindTargets(clear.m_attachments)) {
        return;
    }
    SetScissor(clear.m_rect, s_state.m_scale);
    if (s_state.m_clearsFast) {
        ClearWithTriangle(clear);
        return;
    }
    for (GLint i = 0; clear.m_colorMask != 0 && i < 4; ++i) {
        if (clear.m_attachments.m_pColors[i] != nullptr) {
            SetColorMask(static_cast<GLuint>(i), clear.m_colorMask);
            glClearBufferfv(GL_COLOR, i, clear.m_color);
        }
    }
    if (clear.m_attachments.m_pDepthStencil == nullptr) {
        return;
    }
    const GLint stencil = static_cast<GLint>(clear.m_stencil & 0xFF);
    glDepthMask(GL_TRUE);
    glStencilMask(0xFF);
    if (clear.m_clearsDepth && clear.m_clearsStencil) {
        glClearBufferfi(GL_DEPTH_STENCIL, 0, clear.m_depth, stencil);
    } else if (clear.m_clearsDepth) {
        glClearBufferfv(GL_DEPTH, 0, &clear.m_depth);
    } else if (clear.m_clearsStencil) {
        glClearBufferiv(GL_STENCIL, 0, &stencil);
    }
}

bool HasCommonTarget(const Attachments& a, const Attachments& b) {
    for (const Target* const pColor : a.m_pColors) {
        if (pColor != nullptr && std::find(b.m_pColors, b.m_pColors + 4, pColor) != b.m_pColors + 4) {
            return true;
        }
    }
    return a.m_pDepthStencil != nullptr && a.m_pDepthStencil == b.m_pDepthStencil;
}

/** Before the targets are used. */
void FinishClears(const Attachments& attachments) {
    std::vector<Clear>& clears = s_state.m_clears;
    const auto last = std::find_if(clears.rbegin(), clears.rend(),
                                   [&](const Clear& clear) { return HasCommonTarget(clear.m_attachments, attachments); });
    const Target* const pLastColor = s_state.m_pLastColor;
    std::for_each(clears.begin(), last.base(), ClearNow);
    s_state.m_pLastColor = pLastColor;
    clears.erase(clears.begin(), last.base());
}

/** Nothing of the older one is left after the newer one. */
bool Replaces(const Clear& newer, const Clear& older) {
    const auto covers = [&](const Target* pTarget) {
        return newer.m_rect.m_left <= std::max(older.m_rect.m_left, 0) && newer.m_rect.m_top <= std::max(older.m_rect.m_top, 0) &&
               newer.m_rect.m_right >= std::min(older.m_rect.m_right, static_cast<int32_t>(pTarget->m_width)) &&
               newer.m_rect.m_bottom >= std::min(older.m_rect.m_bottom, static_cast<int32_t>(pTarget->m_height));
    };
    for (int i = 0; i < 4; ++i) {
        const Target* const pColor = older.m_attachments.m_pColors[i];
        if (pColor != nullptr && (pColor != newer.m_attachments.m_pColors[i] || newer.m_colorMask != 0xF || !covers(pColor))) {
            return false;
        }
    }
    const Target* const pDepthStencil = older.m_attachments.m_pDepthStencil;
    return pDepthStencil == nullptr ||
           (pDepthStencil == newer.m_attachments.m_pDepthStencil && covers(pDepthStencil) &&
            newer.m_clearsDepth >= older.m_clearsDepth && newer.m_clearsStencil >= older.m_clearsStencil);
}

}  // namespace

GLuint MakeCoverProgram(const char* pPixelText, const char* pName) {
    static const GLuint s_cover = CompileShader(GL_VERTEX_SHADER, kCoverText, "cover");
    return LinkProgram(s_cover, CompileShader(GL_FRAGMENT_SHADER, pPixelText, pName));
}

void Cover(GLuint program, GLint x, GLint y, GLsizei width, GLsizei height) {
    static const uint32_t kNoStates[97] = {};
    glUseProgram(program);
    SetDepthStencil(kNoStates);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_CLIP_DISTANCE0);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    SetColorMask(0, 0xF);
    glViewport(x, y, width, height);
    glScissor(x, y, width, height);
    glDepthRangef(0.0f, 1.0f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

namespace {

// ── Checks ───────────────────────────────────────────────────────────────────────────────────────────────────────────

/** pList: "60,300" */
bool IsInList(const char* pList, uint32_t number) {
    return pList != nullptr && (',' + std::string(pList) + ',').find(',' + std::to_string(number) + ',') != std::string::npos;
}

/** The pictures with the numbers in TT_PICTURES are written to the folder TT_PICTURE_PATH, as the window shows them. */
void SavePicture(uint32_t number, int width, int height) {
    static const char* const s_pFolder = std::getenv("TT_PICTURE_PATH");
    if (s_pFolder == nullptr || !IsInList(std::getenv("TT_PICTURES"), number)) {
        return;
    }
    std::vector<uint8_t> pixels(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
    const std::string path = std::string(s_pFolder) + "/picture" + std::to_string(number) + ".bmp";
    std::FILE* const pFile = std::fopen(path.c_str(), "wb");
    if (pFile == nullptr) {
        return;
    }
    // A bitmap with 32 bits for a pixel, last row first as in OpenGL
    const uint32_t size = static_cast<uint32_t>(pixels.size());
    const uint32_t header[3] = {54 + size, 0, 54};
    const uint32_t info[3] = {40, static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
    const uint16_t planes[2] = {1, 32};
    const uint32_t rest[6] = {0, size, 2835, 2835, 0, 0};
    std::fwrite("BM", 1, 2, pFile);
    std::fwrite(header, 1, sizeof(header), pFile);
    std::fwrite(info, 1, sizeof(info), pFile);
    std::fwrite(planes, 1, sizeof(planes), pFile);
    std::fwrite(rest, 1, sizeof(rest), pFile);
    std::fwrite(pixels.data(), 1, size, pFile);
    std::fclose(pFile);
}

}  // namespace

bool CreateStorage(GLuint texture, GLsizei levels, GLenum format, GLsizei width, GLsizei height) {
    glGetError();    // an old one
    glTextureStorage2D(texture, levels, format, width, height);
    if (glGetError() == GL_OUT_OF_MEMORY) {
        s_state.m_lacksMemory = true;
        return false;
    }
    return true;
}

void CopyPixels(GLuint from, GLuint to, GLsizei width, GLsizei height, float scale) {
    static const GLint kChannels[] = {GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA};    // as they are in the memory
    glTextureParameteriv(from, GL_TEXTURE_SWIZZLE_RGBA, kChannels);
    glNamedFramebufferTexture(s_state.m_copyFramebuffer, GL_COLOR_ATTACHMENT0, to, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_state.m_copyFramebuffer);
    glBindTextureUnit(0, from);
    glBindSampler(0, 0);
    glProgramUniform3f(s_state.m_copyColor, 0, 0.0f, 0.0f, scale);
    glProgramUniform4i(s_state.m_copyColor, 1, 0, 1, 2, 3);
    Cover(s_state.m_copyColor, 0, 0, width, height);
}

float GetScale(uint32_t width, uint32_t height) {
    return width == kScreenWidth && height == kScreenHeight ? s_state.m_pictureScale : 1.0f;
}

}  // namespace opengl

// ── The interface ────────────────────────────────────────────────────────────────────────────────────────────────────

using namespace opengl;

static bool IsMotionBlurOff() {
    static const char* const s_pText = std::getenv("TT_MOTION_BLUR");
    return s_pText != nullptr ? std::strcmp(s_pText, "0") == 0 : hostSettings_Get(HOST_SETTING_MOTION_BLUR) == 0;
}

/** Changes only between two pictures: the game asks several times while it draws one. */
static std::atomic<bool>& GetMotionBlurOff() {
    static std::atomic<bool> s_isOff = IsMotionBlurOff();
    return s_isOff;
}

bool hostScene_ReplacesMotionBlur() { return GetMotionBlurOff(); }

/** The court and its effects are finished; texts and menus come after this. */
void hostScene_KeepPicture() {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    const Stopwatch stopwatch;
    if (!UseContext()) {
        return;
    }
    FinishPendingDraw();
    const Target* const pTarget = s_state.m_pLastColor;
    if (pTarget != nullptr && pTarget->m_width == kScreenWidth && pTarget->m_height == kScreenHeight) {
        FinishClears({{pTarget}, nullptr});
        DrawEffects(pTarget->m_name, pTarget->m_format, ToPixels(kScreenWidth, pTarget->m_scale),
                    ToPixels(kScreenHeight, pTarget->m_scale), pTarget->m_scale > 1.0f,
                    s_state.m_isUpscaled ? 0 : hostSettings_Get(HOST_SETTING_SHARPENING));
    }
}

uint32_t hostRenderer_AddShader(const void* pContainer, size_t size) {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    const auto [found, isNew] =
        s_state.m_shaderNumbers.try_emplace(std::string(static_cast<const char*>(pContainer), size),
                                            static_cast<uint32_t>(s_state.m_shaders.size() + 1));
    if (isNew) {
        s_state.m_shaders.push_back({found->first.data(), size, 0, false, {}});    // the map keeps the copy where it is
    }
    return found->second;
}

void hostRenderer_DrawIndexed(const hostDrawState& state, uint32_t primitiveType, int32_t baseVertex,
                              uint32_t firstIndex, uint32_t indexCount) {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    const Stopwatch stopwatch;
    ForgetOldConstants(state);
    if (state.m_indexAddress == 0 || indexCount == 0 || !UseContext()) {
        return;
    }
    ForgetOldStreams();
    const bool isLong = state.m_hasLongIndices;
    const uint32_t indexSize = isLong ? 4 : 2;
    const uint32_t address = state.m_indexAddress + firstIndex * indexSize;
    if (primitiveType == kTriangleStrip && !isLong) {
        DrawTriangleStrips(state, GetStripList<uint16_t>(address, indexCount, true), baseVertex);
        return;
    }
    FinishPendingDraw();
    if (!PrepareToDraw(state, false)) {
        return;
    }
    baseVertex += s_state.m_last.m_firstVertex;
    GLenum type;
    if (primitiveType == kTriangleStrip || primitiveType == kLineStrip) {
        const bool isTriangles = primitiveType == kTriangleStrip;
        DrawList(isTriangles ? GL_TRIANGLES : GL_LINES, isLong,
                 isLong ? GetStripList<uint32_t>(address, indexCount, isTriangles)
                        : GetStripList<uint16_t>(address, indexCount, isTriangles), baseVertex);
        return;
    }
    if (GetPrimitiveType(primitiveType, type)) {
        DrawElements(type, indexCount, isLong,
                     UploadBytes(HostPointerTo<const void>(address), static_cast<size_t>(indexCount) * indexSize), baseVertex);
        return;
    }
    const std::vector<uint32_t> triangles = MakeTriangles(primitiveType, indexCount, [address, isLong](uint32_t i) {
        return isLong ? HostPointerTo<const uint32_t>(address)[i] : HostPointerTo<const uint16_t>(address)[i];
    });
    if (!triangles.empty()) {
        DrawElements(type, static_cast<uint32_t>(triangles.size()), true,
                     UploadBytes(triangles.data(), triangles.size() * sizeof(uint32_t)), baseVertex);
    }
}

void* hostRenderer_DrawVertices(const hostDrawState& state, uint32_t primitiveType, uint32_t count, uint32_t stride) {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    const Stopwatch stopwatch;
    ForgetOldConstants(state);
    PendingDraw& draw = s_state.m_pending;
    const uint32_t cornerCount = primitiveType == kRectangles ? count / 3 : 0;
    const size_t size = static_cast<size_t>(count + cornerCount) * stride + 1;
    if (!UseContext()) {
        static thread_local void* s_pUnused = nullptr;    // the other one belongs to the thread that draws
        s_pUnused = std::realloc(s_pUnused, size);
        return s_pUnused;
    }
    const auto usesOtherStreams = [&state] {
        return std::any_of(state.m_pVertexElements, state.m_pVertexElements + state.m_vertexElementCount,
                           [](const D3DVERTEXELEMENT9& element) { return element.m_stream != 0; });
    };
    if (draw.m_isWaiting && draw.m_strips.empty() && count != 0 && stride == draw.m_stride && primitiveType >= kTriangles &&
        draw.m_primitiveType >= kTriangles && (primitiveType == kRectangles) == (draw.m_primitiveType == kRectangles) &&
        !usesOtherStreams() && NeedsSameState(state)) {
        AddTriangles(draw);
        draw.m_first += draw.m_count + (primitiveType == kRectangles ? draw.m_count / 3 : 0);
        ++s_state.m_drawCount;
        ++s_state.m_mergedCount;
    } else {
        FinishPendingDraw();
        ForgetOldStreams();
        draw.m_vertices.resize(size);
        if (count == 0 || !PrepareToDraw(state, true)) {
            return draw.m_vertices.data();
        }
        if (cornerCount != 0) {
            glDisable(GL_CULL_FACE);    // the console does not cull rectangles
        }
        draw.m_isWaiting = true;
        draw.m_strips.clear();
        draw.m_triangles.clear();
        draw.m_first = 0;
        draw.m_stride = stride;
    }
    draw.m_primitiveType = primitiveType;
    draw.m_count = count;
    const size_t place = static_cast<size_t>(draw.m_first) * stride;
    draw.m_vertices.resize(place + size);
    return draw.m_vertices.data() + place;
}

void hostRenderer_Clear(const hostDrawState& state, const hostRect& rect, uint32_t colorMask, bool clearsDepth,
                        bool clearsStencil, const float* pColor, float depth, uint32_t stencil) {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    const Stopwatch stopwatch;
    if (!UseContext()) {
        return;
    }
    FinishPendingDraw();
    Clear clear = {GetAttachments(state), rect, colorMask, clearsDepth, clearsStencil,
                   {pColor[0], pColor[1], pColor[2], pColor[3]}, depth, stencil};
    if (colorMask == 0) {
        std::fill_n(clear.m_attachments.m_pColors, 4, nullptr);
    }
    if (!clearsDepth && !clearsStencil) {
        clear.m_attachments.m_pDepthStencil = nullptr;
    }
    if (clear.m_attachments.m_pColors[0] != nullptr) {
        s_state.m_pLastColor = clear.m_attachments.m_pColors[0];
    }
    // The game clears each target after it has copied it and often again before the next use, and all tiles after the copy of
    // the first one, which here is the whole picture. So a clear waits until its targets are used.
    std::vector<Clear>& clears = s_state.m_clears;
    clears.erase(std::remove_if(clears.begin(), clears.end(), [&](const Clear& older) { return Replaces(clear, older); }),
                 clears.end());
    clears.push_back(clear);
    const bool isTile = s_state.m_tiledWidth != 0 &&
                        (rect.m_top > 0 || rect.m_bottom < static_cast<int32_t>(s_state.m_tiledHeight));
    if (!s_state.m_clearsFast && !isTile) {
        FinishClears(clear.m_attachments);
    }
}

void hostRenderer_Resolve(const hostDrawState& state, uint32_t source, const hostRect* pRect, D3DResource* pResource,
                          int32_t destinationX, int32_t destinationY, uint32_t level, uint32_t face) {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    const Stopwatch stopwatch;
    if (!UseContext()) {
        return;
    }
    FinishPendingDraw();
    const bool isDepth = source == 4;
    const Target* const pTarget = isDepth ? GetTarget(state.m_pDepthStencil, true)
                                          : source < 4 ? GetTarget(state.m_ppRenderTargets[source], false) : nullptr;
    const Texture* const pTexture = GetTargetTexture(pResource);
    if (pTarget == nullptr || pTexture == nullptr) {
        return;
    }
    // All tiles are drawn at once, so the first copy takes the whole picture and the others have nothing left to do.
    const bool isTile = s_state.m_tiledWidth != 0 && pRect != nullptr && pRect->m_left == destinationX &&
                        pRect->m_top == destinationY;
    if (isTile && pRect->m_top > 0) {
        return;
    }
    Attachments used{};
    (isDepth ? used.m_pDepthStencil : used.m_pColors[0]) = pTarget;
    FinishClears(used);
    const int32_t width = static_cast<int32_t>(std::max(pTexture->m_width >> level, 1u));
    const int32_t height = static_cast<int32_t>(std::max(pTexture->m_height >> level, 1u));
    hostRect rect = {0, 0, static_cast<int32_t>(pTarget->m_width), static_cast<int32_t>(pTarget->m_height)};
    if (pRect != nullptr && !isTile) {
        rect = {std::max(pRect->m_left, 0), std::max(pRect->m_top, 0), std::min(pRect->m_right, rect.m_right),
                std::min(pRect->m_bottom, rect.m_bottom)};
    }
    const hostRect area = {std::max(destinationX, 0), std::max(destinationY, 0),
                           std::min(destinationX + rect.m_right - rect.m_left, width),
                           std::min(destinationY + rect.m_bottom - rect.m_top, height)};
    if (area.m_right <= area.m_left || area.m_bottom <= area.m_top) {
        return;
    }
    if (pTexture->m_kind == SamplerKind::k2D) {
        glNamedFramebufferTexture(s_state.m_copyFramebuffer, GL_COLOR_ATTACHMENT0, pTexture->m_name, static_cast<GLint>(level));
    } else {
        glNamedFramebufferTextureLayer(s_state.m_copyFramebuffer, GL_COLOR_ATTACHMENT0, pTexture->m_name,
                                       static_cast<GLint>(level), static_cast<GLint>(face));
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_state.m_copyFramebuffer);
    glBindTextureUnit(0, pTarget->m_name);
    glBindSampler(0, 0);
    const GLuint program = isDepth ? s_state.m_copyDepth : s_state.m_copyColor;
    // Both can have more pixels than the game knows of.
    const float to = pTexture->m_scale;
    glProgramUniform3f(program, 0, static_cast<float>(rect.m_left - destinationX) * pTarget->m_scale,
                       static_cast<float>(rect.m_top - destinationY) * pTarget->m_scale, pTarget->m_scale / to);
    if (!isDepth) {
        glProgramUniform4iv(program, 1, 1, pTexture->m_targetChannels);
    }
    const GLint left = ToPixels(area.m_left, to);
    const GLint top = ToPixels(area.m_top, to);
    Cover(program, left, top, ToPixels(area.m_right, to) - left, ToPixels(area.m_bottom, to) - top);
}

void hostRenderer_SetTiledSize(uint32_t width, uint32_t height) {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    s_state.m_tiledWidth = width;
    s_state.m_tiledHeight = height;
}

/** After each picture. One line in the log where slow motion or a replay begins, and two where it ends. */
static void KeepTime(uint32_t number, uint32_t callCount) {
    static const auto s_firstTime = std::chrono::steady_clock::now();
    static const int64_t s_firstTicks = ReadTicks();
    static int64_t s_lastTicks = s_firstTicks;
    const int64_t ticks = ReadTicks();
    PictureTime& time = s_state.m_time;
    time.m_ticks = ticks - std::exchange(s_lastTicks, ticks);
    time.m_waits = TakeWaitTimes();
    s_state.m_times.Add(number, time, callCount);
    const char* const pSlowPart = hostFrameTime_GetSlowPart();
    if (pSlowPart != s_state.m_pSlowPart) {
        if (s_state.m_pSlowPart != nullptr) {
            const double time = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s_firstTime).count();
            std::fprintf(stderr, "[opengl] picture %u: %s ends\n", number, s_state.m_pSlowPart);
            s_state.m_slowTimes.Print("in it", time / static_cast<double>(ticks - s_firstTicks + 1));
        }
        if (pSlowPart != nullptr) {
            std::fprintf(stderr, "[opengl] picture %u: %s begins\n", number, pSlowPart);
        }
        s_state.m_pSlowPart = pSlowPart;
    }
    if (pSlowPart != nullptr) {
        s_state.m_slowTimes.Add(number, time, callCount);
    }
}

void hostRenderer_Present(D3DResource* pFrontBuffer) {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    const Stopwatch stopwatch;
    if (!UseContext()) {
        return;
    }
    FinishPendingDraw();
    GetMotionBlurOff() = IsMotionBlurOff();
    UpdateTextures();
    UpdateHdTextures();
    const uint32_t number = ++s_state.m_pictureCount;
    if (std::exchange(s_state.m_hasNewGamma, false)) {
        glTextureSubImage2D(s_state.m_gammaRamp, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_SHORT, s_state.m_gamma);
    }
    if (const Texture* const pTexture = pFrontBuffer != nullptr ? GetTargetTexture(pFrontBuffer) : nullptr) {
        int width, height;
        GetWindowSize(width, height);
        // As large as possible without a change of its shape
        const int pictureWidth = static_cast<int>(pTexture->m_width);
        const int pictureHeight = static_cast<int>(pTexture->m_height);
        const int shownWidth = std::min(width, height * pictureWidth / pictureHeight);
        const int shownHeight = std::min(height, width * pictureHeight / pictureWidth);
        const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        SetColorMask(0, 0xF);
        glScissor(0, 0, width, height);
        if (shownWidth != width || shownHeight != height) {
            glClearBufferfv(GL_COLOR, 0, black);
        }
        glBindTextureUnit(0, pTexture->m_name);
        glBindSampler(0, s_state.m_linearSampler);
        glBindTextureUnit(1, s_state.m_gammaRamp);
        glBindSampler(1, s_state.m_linearSampler);
        // The game moves everything by half a pixel of its own. With smaller ones the first row and column stay empty, so the
        // second ones are shown there too.
        const float first = pTexture->m_scale > 1.0f ? 1.5f / pTexture->m_scale : 0.0f;
        glProgramUniform2f(s_state.m_show, 0, first / static_cast<float>(pictureWidth), first / static_cast<float>(pictureHeight));
        const GLint left = (width - shownWidth) / 2;
        const GLint top = (height - shownHeight) / 2;
        if (s_state.m_isUpscaled) {
            DrawUpscaled(s_state.m_show, ToPixels(pictureWidth, pTexture->m_scale), ToPixels(pictureHeight, pTexture->m_scale),
                         {left, top, left + shownWidth, top + shownHeight}, hostSettings_Get(HOST_SETTING_SHARPENING));
        } else {
            ForgetUpscaled();
            glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);    // the first row of the window is the lower one
            Cover(s_state.m_show, left, top, shownWidth, shownHeight);
            glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
        }
        DrawOverlay(width, height, s_state.m_vertexArray);
        SavePicture(number, width, height);
    }
    if (number <= 3 || number % 600 == 0 || IsInList(std::getenv("TT_PICTURES"), number)) {
        static auto s_lastTime = std::chrono::steady_clock::now();
        static uint32_t s_lastNumber = 0;
        const auto time = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(time - std::exchange(s_lastTime, time)).count();
        const uint32_t pictures = number - std::exchange(s_lastNumber, number);
        static int64_t s_lastTicks = ReadTicks();
        const int64_t ticks = ReadTicks();
        const double length = seconds * 1000.0 / static_cast<double>(ticks - std::exchange(s_lastTicks, ticks) + 1) / pictures;
        std::fprintf(stderr, "[opengl] picture %u: %u drawing calls, %u of them left out, %u merged, %zu KB, "
                             "%.1f pictures a second\n",
                     number, s_state.m_drawCount, s_state.m_skippedCount, s_state.m_mergedCount, s_state.m_uploaded / 1024,
                     seconds > 0 ? pictures / seconds : 0);
        const double drawTime = static_cast<double>(std::exchange(s_state.m_drawTicks, 0)) * length;
        const double showTime = static_cast<double>(std::exchange(s_state.m_showTicks, 0)) * length;
        if (number > 1) {
            std::fprintf(stderr, "[opengl] of the %.1f ms for each picture %.1f are the game, %.1f its drawing calls, %.1f the "
                                 "wait for OpenGL and the screen\n",
                         seconds * 1000.0 / pictures, seconds * 1000.0 / pictures - drawTime - showTime, drawTime, showTime);
            s_state.m_times.Print("since the last line", length * pictures);
            PrintTextureTimes();
        }
    }
    const uint32_t callCount = s_state.m_drawCount - s_state.m_skippedCount - s_state.m_mergedCount;
    s_state.m_drawCount = 0;
    s_state.m_skippedCount = 0;
    s_state.m_mergedCount = 0;
    s_state.m_mergesDraws = MergesDraws();
    s_state.m_clearsFast = IsSwitchedOn(HOST_SETTING_FAST_CLEARS);
    s_state.m_hasFewConstants = IsSwitchedOn(HOST_SETTING_FEW_CONSTANTS);
    s_state.m_uploaded = 0;
    ShowPicture();
    KeepTime(number, callCount);
    CopyHdTextures();
    ChoosePictureSize();
}

void hostRenderer_SetGammaRamp(const uint16_t* pRed, const uint16_t* pGreen, const uint16_t* pBlue) {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    for (int i = 0; i < 256; ++i) {
        s_state.m_gamma[i][0] = pRed[i];
        s_state.m_gamma[i][1] = pGreen[i];
        s_state.m_gamma[i][2] = pBlue[i];
        s_state.m_gamma[i][3] = 0xFFFF;
    }
    s_state.m_hasNewGamma = true;
}

double hostRenderer_GetHighestFrameRate() {
    // The screen sets the pace. The clock is only there for a window that nobody sees, which does not wait for the screen,
    // and must not be slower than it.
    constexpr double kMargin = 1.1;
    return GetRefreshRate() * kMargin;
}

uint32_t hostRenderer_GetPictureNumber() {
    return s_state.m_pictureCount;
}

void hostRenderer_ReleaseThread() {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    if (s_state.m_owner == std::this_thread::get_id()) {
        FinishPendingDraw();
        ReleaseCurrent();
        s_state.m_owner = {};
    }
}

void hostRenderer_ForgetTexture(const D3DResource* pTexture) {
    ForgetTexture(pTexture);
}

void hostRenderer_PrepareTexture(D3DResource* pTexture) {
    PrepareTexture(*pTexture);
}

uint32_t hostRenderer_GetCurrentFence() {
    return 1;
}

void hostRenderer_ForgetVertices(uint32_t address) {
    std::lock_guard<std::recursive_mutex> lock(s_state.m_mutex);
    // A drawing call that waits keeps its copy.
    s_state.m_streams.erase(s_state.m_streams.lower_bound({address, 0}), s_state.m_streams.upper_bound({address, UINT32_MAX}));
    s_state.m_streamTextures.erase(s_state.m_streamTextures.lower_bound({address, 0}),
                                   s_state.m_streamTextures.upper_bound({address, UINT32_MAX}));
}

/** The game waits before it writes to a buffer again. */
void hostRenderer_WaitForFence(uint32_t /*fence*/) {
    s_state.m_hasNewStreams = true;
}

#endif  // TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5
