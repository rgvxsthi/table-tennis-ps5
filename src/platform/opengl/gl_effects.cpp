/**
 * gl_effects.cpp — smooth edges, a sharper picture and a larger one for the OpenGL renderer
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. The game says when the court and its effects are finished and the texts and menus are still
 * missing (hostScene_KeepPicture). The picture then goes to a second texture and back: the way there smooths the edges, the
 * way back sharpens. The colours are those that the screen shows, so nothing is brighter than white.
 *
 * Fxaa is written for this program after the description of the method: Timothy Lottes, "FXAA", NVIDIA 2009. The three
 * shaders of SMAA are those of src/platform/apple/smaa_shaders.metal, without the parts for the depth and for light above
 * white. The sharpening and the larger picture are RCAS and EASU of FSR 1 (ffx_fsr1.h), written again with vectors and
 * without divisions by zero. Below are the terms of SMAA.hlsl and then those of FSR 1.
 *
 * Copyright (C) 2013 Jorge Jimenez (jorge@iryoku.com)
 * Copyright (C) 2013 Jose I. Echevarria (joseignacioechevarria@gmail.com)
 * Copyright (C) 2013 Belen Masia (bmasia@unizar.es)
 * Copyright (C) 2013 Fernando Navarro (fernandn@microsoft.com)
 * Copyright (C) 2013 Diego Gutierrez (diegog@unizar.es)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 * of the Software, and to permit persons to whom the Software is furnished to
 * do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software. As clarification, there
 * is no requirement that the copyright notice and permission be included in
 * binary distributions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#include "platform/platform.h"

#if TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5

#include "platform/opengl/gl_objects.hpp"

#include <string>

#include "platform/apple/smaa_tables.hpp"
#include "platform/host_settings.h"

namespace opengl {

namespace {

/**
 * The game leaves the first row and column of a large picture empty, see hostRenderer_Present. u_First is the first pixel that
 * is not; what lies before it is read from there.
 */
const char kHeadText[] = R"(#version 450 core
layout(binding = 0) uniform sampler2D s_Color;
layout(location = 0) uniform int u_First;
vec4 pixelAt(ivec2 place) { return texelFetch(s_Color, clamp(place, ivec2(u_First), textureSize(s_Color, 0) - 1), 0); }
)";

const char kCopyText[] = R"(layout(location = 0) out vec4 o_Color;
void main() { o_Color = pixelAt(ivec2(gl_FragCoord.xy)); }
)";

const char kFxaaText[] = R"(layout(location = 0) out vec4 o_Color;
float brightnessOf(vec3 color) { return dot(color, vec3(0.299, 0.587, 0.114)); }
float brightnessAt(ivec2 place) { return brightnessOf(pixelAt(place).rgb); }
vec4 between(vec2 place) {
    vec2 size = vec2(textureSize(s_Color, 0));
    return textureLod(s_Color, max(place, vec2(u_First) + 0.5) / size, 0.0);
}
void main() {
    const float kLeast = 0.03, kLeastPart = 0.125;      // of a difference; the second one of the brightest pixel
    const float kSoftness = 0.6;                        // for single pixels
    const int kSteps = 10;
    const float kLengths[kSteps] = float[](1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 4.0, 4.0, 8.0);
    ivec2 id = ivec2(gl_FragCoord.xy);
    vec4 middleColor = pixelAt(id);
    o_Color = middleColor;
    float middle = brightnessOf(middleColor.rgb);
    float above = brightnessAt(id + ivec2(0, -1)), below = brightnessAt(id + ivec2(0, 1));
    float left = brightnessAt(id + ivec2(-1, 0)), right = brightnessAt(id + ivec2(1, 0));
    float most = max(middle, max(max(above, below), max(left, right)));
    float range = most - min(middle, min(min(above, below), min(left, right)));
    if (range < max(kLeast, most * kLeastPart))
        return;
    float aboveLeft = brightnessAt(id + ivec2(-1, -1)), aboveRight = brightnessAt(id + ivec2(1, -1));
    float belowLeft = brightnessAt(id + ivec2(-1, 1)), belowRight = brightnessAt(id + ivec2(1, 1));

    // The edge runs along the direction in which the brightness bends less.
    float bendDown = 2.0 * abs(above + below - 2.0 * middle) + abs(aboveLeft + belowLeft - 2.0 * left) +
                     abs(aboveRight + belowRight - 2.0 * right);
    float bendAcross = 2.0 * abs(left + right - 2.0 * middle) + abs(aboveLeft + aboveRight - 2.0 * above) +
                       abs(belowLeft + belowRight - 2.0 * below);
    bool isLevel = bendDown >= bendAcross;
    float first = isLevel ? above : left, second = isLevel ? below : right;
    bool isFirst = abs(first - middle) >= abs(second - middle);
    vec2 across = (isLevel ? vec2(0.0, 1.0) : vec2(1.0, 0.0)) * (isFirst ? -1.0 : 1.0);
    vec2 along = isLevel ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
    float other = isFirst ? first : second;
    float edge = 0.5 * (middle + other);
    float limit = 0.25 * abs(other - middle);

    // Both ways between the two rows, until the brightness there is no longer that of the edge.
    vec2 start = gl_FragCoord.xy + 0.5 * across;
    vec2 lengths = vec2(0.0), ends = vec2(0.0);
    bvec2 isAtEnd = bvec2(false);
    for (int i = 0; i < kSteps && !all(isAtEnd); ++i) {
        for (int way = 0; way < 2; ++way) {
            if (!isAtEnd[way]) {
                lengths[way] += kLengths[i];
                ends[way] = brightnessOf(between(start + along * (way == 0 ? -lengths[way] : lengths[way])).rgb) - edge;
                isAtEnd[way] = abs(ends[way]) >= limit;
            }
        }
    }
    int nearer = lengths.x < lengths.y ? 0 : 1;
    // Only on the side of the end where the edge comes towards this pixel
    bool isCovered = isAtEnd[nearer] && (ends[nearer] < 0.0) != (middle < edge);
    float shift = isCovered ? 0.5 - lengths[nearer] / (lengths.x + lengths.y) : 0.0;

    float mean = (2.0 * (above + below + left + right) + aboveLeft + aboveRight + belowLeft + belowRight) / 12.0;
    float single = smoothstep(0.0, 1.0, min(abs(mean - middle) / range, 1.0));
    shift = max(shift, single * single * kSoftness);
    o_Color = vec4(between(gl_FragCoord.xy + shift * across).rgb, middleColor.a);
}
)";

/** Red: there is an edge to the pixel on the left; green: to the one above. */
const char kSmaaEdgesText[] = R"(layout(location = 0) out vec2 o_Edges;
float difference(vec3 a, vec3 b) {
    vec3 parts = abs(a - b);
    return max(parts.r, max(parts.g, parts.b));
}
void main() {
    const float kLeast = 0.1;
    o_Edges = vec2(0.0);
    ivec2 id = ivec2(gl_FragCoord.xy);
    vec3 middle = pixelAt(id).rgb;
    vec3 left = pixelAt(id - ivec2(1, 0)).rgb, above = pixelAt(id - ivec2(0, 1)).rgb;
    vec2 differences = vec2(difference(middle, left), difference(middle, above));
    bvec2 isEdge = greaterThanEqual(differences, vec2(kLeast));
    if (!any(isEdge))
        return;
    // A much stronger edge beside it hides this one.
    float strongest = max(max(differences.x, differences.y),
                          max(max(difference(middle, pixelAt(id + ivec2(1, 0)).rgb), difference(middle, pixelAt(id + ivec2(0, 1)).rgb)),
                              max(difference(left, pixelAt(id - ivec2(2, 0)).rgb), difference(above, pixelAt(id - ivec2(0, 2)).rgb))));
    o_Edges = vec2(isEdge) * vec2(greaterThanEqual(2.0 * differences, vec2(strongest)));
}
)";

/** How much of the neighbours each pixel gets: red and green across the edge above, blue and alpha across that on the left. */
const char kSmaaWeightsText[] = R"(#version 450 core
layout(binding = 0) uniform sampler2D s_Edges;
layout(binding = 1) uniform sampler2D s_Areas;
layout(binding = 2) uniform sampler2D s_Lengths;
layout(location = 0) out vec4 o_Weights;
const int kSearchSteps = 16;            // of 2 pixels
const int kDiagonalSteps = 8;
const vec2 kAreaSize = vec2(160.0, 80.0);
const vec2 kSearchSize = vec2(66.0, 33.0);
const vec2 kPackedSearchSize = vec2(64.0, 16.0);
const float kCornerRounding = 0.25;
#define EDGES(PLACE) textureLod(s_Edges, PLACE, 0.0).rg
#define EDGES_BESIDE(PLACE, X, Y) textureLodOffset(s_Edges, PLACE, 0.0, ivec2(X, Y)).rg

vec2 decodePair(vec2 edges) {
    edges.r *= abs(5.0 * edges.r - 5.0 * 0.75);
    return round(edges);
}
vec4 decodePair(vec4 edges) {
    edges.rb *= abs(5.0 * edges.rb - 5.0 * 0.75);
    return round(edges);
}
vec2 searchDiagonal(bool isPair, vec2 place, vec2 pixel, vec2 way, out vec2 end) {
    float taken = -1.0;
    float isEdge = 1.0;
    end = vec2(0.0);
    place.x += isPair ? 0.25 * pixel.x : 0.0;
    while (taken < float(kDiagonalSteps - 1) && isEdge > 0.9) {
        place += pixel * way;
        taken += 1.0;
        end = EDGES(place);
        if (isPair)
            end = decodePair(end);
        isEdge = dot(end, vec2(0.5));
    }
    return vec2(taken, isEdge);
}
vec2 diagonalArea(vec2 distances, vec2 crossing) {
    vec2 place = (20.0 * crossing + distances + 0.5) / kAreaSize;
    place.x += 0.5;
    return textureLod(s_Areas, place, 0.0).rg;
}
vec2 diagonalWeights(vec2 place, vec2 pixel, vec2 edge) {
    vec2 weights = vec2(0.0);
    vec4 d = vec4(0.0);
    vec2 end = vec2(0.0);
    if (edge.r > 0.0) {
        d.xz = searchDiagonal(false, place, pixel, vec2(-1.0, 1.0), end);
        d.x += float(end.y > 0.9);
    }
    d.yw = searchDiagonal(false, place, pixel, vec2(1.0, -1.0), end);
    if (d.x + d.y > 2.0) {
        vec4 places = vec4(-d.x + 0.25, d.x, d.y, -d.y - 0.25) * pixel.xyxy + place.xyxy;
        vec4 c = vec4(EDGES_BESIDE(places.xy, -1, 0), EDGES_BESIDE(places.zw, 1, 0));
        c.yxwz = decodePair(c.xyzw);
        vec2 crossing = mix(2.0 * c.xz + c.yw, vec2(0.0), greaterThanEqual(d.zw, vec2(0.9)));
        weights += diagonalArea(d.xy, crossing);
    }
    d.xz = searchDiagonal(true, place, pixel, vec2(-1.0, -1.0), end);
    d.yw = vec2(0.0);
    if (EDGES_BESIDE(place, 1, 0).r > 0.0) {
        d.yw = searchDiagonal(true, place, pixel, vec2(1.0, 1.0), end);
        d.y += float(end.y > 0.9);
    }
    if (d.x + d.y > 2.0) {
        vec4 places = vec4(-d.x, -d.x, d.y, d.y) * pixel.xyxy + place.xyxy;
        vec4 c = vec4(EDGES_BESIDE(places.xy, -1, 0).g, EDGES_BESIDE(places.xy, 0, -1).r, EDGES_BESIDE(places.zw, 1, 0).gr);
        vec2 crossing = mix(2.0 * c.xz + c.yw, vec2(0.0), greaterThanEqual(d.zw, vec2(0.9)));
        weights += diagonalArea(d.xy, crossing).gr;
    }
    return weights;
}
/** How far the end of the line is from the last pair of pixels. */
float searchLength(vec2 edge, float side) {
    vec2 scale = (kSearchSize * vec2(0.5, -1.0) + vec2(-1.0, 1.0)) / kPackedSearchSize;
    vec2 bias = (kSearchSize * vec2(side, 1.0) + vec2(0.5, -0.5)) / kPackedSearchSize;
    return 3.25 - (255.0 / 127.0) * textureLod(s_Lengths, scale * edge + bias, 0.0).r;
}
/** Along a row (axis 0) or a column (1). The place lies between four edges, so that one tap sees all of them. */
float searchEnd(int axis, vec2 place, float pixel, float way) {
    vec2 edge = vec2(0.0, 1.0);    // across, along
    float end = place[axis] + way * 2.0 * float(kSearchSteps) * pixel;
    while ((end - place[axis]) * way > 0.0 && edge.y > 0.8281 && edge.x == 0.0) {
        vec2 found = EDGES(place);
        edge = axis == 0 ? found : found.gr;
        place[axis] += way * 2.0 * pixel;
    }
    return place[axis] - way * searchLength(edge, way < 0.0 ? 0.0 : 0.5) * pixel;
}
vec2 areaOf(vec2 distances, float first, float second) {
    return textureLod(s_Areas, (16.0 * round(4.0 * vec2(first, second)) + sqrt(distances) + 0.5) / kAreaSize, 0.0).rg;
}
vec2 roundingOf(vec2 d) {
    vec2 nearer = step(d.xy, d.yx);
    return (1.0 - kCornerRounding) * nearer / (nearer.x + nearer.y);
}
void main() {
    vec2 middle = gl_FragCoord.xy;
    vec2 edge = texelFetch(s_Edges, ivec2(middle), 0).rg;
    vec4 weights = vec4(0.0);
    vec2 size = vec2(textureSize(s_Edges, 0));
    vec2 pixel = 1.0 / size;
    vec2 place = middle * pixel;
    if (edge.g > 0.0) {
        weights.rg = diagonalWeights(place, pixel, edge);
        if (weights.r == -weights.g) {
            float left = searchEnd(0, place + vec2(-0.25, -0.125) * pixel, pixel.x, -1.0);
            float right = searchEnd(0, place + vec2(1.25, -0.125) * pixel, pixel.x, 1.0);
            float above = place.y - 0.25 * pixel.y;
            vec2 d = abs(round(vec2(left, right) * size.x - middle.x));
            weights.rg = areaOf(d, EDGES(vec2(left, above)).r, EDGES_BESIDE(vec2(right, above), 1, 0).r);
            vec2 rounding = roundingOf(d);
            vec2 a = vec2(left, place.y), b = vec2(right, place.y);
            weights.rg *= clamp(vec2(1.0 - rounding.x * EDGES_BESIDE(a, 0, 1).r - rounding.y * EDGES_BESIDE(b, 1, 1).r,
                                     1.0 - rounding.x * EDGES_BESIDE(a, 0, -2).r - rounding.y * EDGES_BESIDE(b, 1, -2).r), 0.0, 1.0);
        } else {
            edge.r = 0.0;    // the diagonal is enough
        }
    }
    if (edge.r > 0.0) {
        float top = searchEnd(1, place + vec2(-0.125, -0.25) * pixel, pixel.y, -1.0);
        float bottom = searchEnd(1, place + vec2(-0.125, 1.25) * pixel, pixel.y, 1.0);
        float beside = place.x - 0.25 * pixel.x;
        vec2 d = abs(round(vec2(top, bottom) * size.y - middle.y));
        weights.ba = areaOf(d, EDGES(vec2(beside, top)).g, EDGES_BESIDE(vec2(beside, bottom), 0, 1).g);
        vec2 rounding = roundingOf(d);
        vec2 a = vec2(place.x, top), b = vec2(place.x, bottom);
        weights.ba *= clamp(vec2(1.0 - rounding.x * EDGES_BESIDE(a, 1, 0).g - rounding.y * EDGES_BESIDE(b, 1, 1).g,
                                 1.0 - rounding.x * EDGES_BESIDE(a, -2, 0).g - rounding.y * EDGES_BESIDE(b, -2, 1).g), 0.0, 1.0);
    }
    o_Weights = weights;
}
)";

const char kSmaaBlendText[] = R"(layout(binding = 1) uniform sampler2D s_Weights;
layout(location = 0) out vec4 o_Color;
void main() {
    ivec2 id = ivec2(gl_FragCoord.xy);
    ivec2 last = textureSize(s_Color, 0) - 1;
    vec4 own = texelFetch(s_Weights, id, 0);
    float right = id.x < last.x ? texelFetch(s_Weights, id + ivec2(1, 0), 0).a : 0.0;
    float below = id.y < last.y ? texelFetch(s_Weights, id + ivec2(0, 1), 0).g : 0.0;
    vec4 middle = pixelAt(id);
    o_Color = middle;
    if (right + below + own.r + own.b < 1.0e-5)
        return;
    bool isAcross = max(right, own.b) > max(below, own.r);
    vec2 parts = isAcross ? vec2(right, own.b) : vec2(below, own.r);
    ivec2 way = isAcross ? ivec2(1, 0) : ivec2(0, 1);
    vec3 after = pixelAt(id + way).rgb, before = pixelAt(id - way).rgb;
    parts = parts * parts / (parts.x + parts.y);
    // Nearly the light of a colour, and much cheaper.
    vec3 light = middle.rgb * middle.rgb * (1.0 - parts.x - parts.y) + after * after * parts.x + before * before * parts.y;
    o_Color.rgb = sqrt(light);
}
)";

/** RCAS: takes as much of the four pixels around away as the colours allow, and less for a single pixel that sticks out. */
const char kSharpenText[] = R"(layout(location = 1) uniform float u_Strength;
layout(location = 0) in vec2 v_Place;
layout(location = 0) out vec4 o_Color;
float most(vec3 color) { return max(color.r, max(color.g, color.b)); }
void main() {
    const float kLimit = 0.25 - 1.0 / 16.0, kNearZero = 1.0e-5;
    ivec2 id = ivec2(v_Place * vec2(textureSize(s_Color, 0)));    // the rows of the window count from below
    vec4 e = pixelAt(id);
    vec3 b = pixelAt(id - ivec2(0, 1)).rgb, h = pixelAt(id + ivec2(0, 1)).rgb;
    vec3 d = pixelAt(id - ivec2(1, 0)).rgb, f = pixelAt(id + ivec2(1, 0)).rgb;
    const vec3 kLuma = vec3(0.5, 1.0, 0.5);
    vec4 ring = vec4(dot(b, kLuma), dot(d, kLuma), dot(f, kLuma), dot(h, kLuma));
    float middle = dot(e.rgb, kLuma);
    float highest = max(middle, max(max(ring.x, ring.y), max(ring.z, ring.w)));
    float lowest = min(middle, min(min(ring.x, ring.y), min(ring.z, ring.w)));
    float noise = 1.0 - 0.5 * clamp(abs(dot(ring, vec4(0.25)) - middle) / max(highest - lowest, kNearZero), 0.0, 1.0);
    vec3 least = min(min(b, d), min(f, h)), largest = max(max(b, d), max(f, h));
    vec3 hitMin = min(least, e.rgb) / max(4.0 * largest, kNearZero);
    vec3 hitMax = (1.0 - max(largest, e.rgb)) / min(4.0 * least - 4.0, -kNearZero);
    float lobe = max(-kLimit, min(most(max(-hitMin, hitMax)), 0.0)) * u_Strength * noise;
    o_Color = vec4((lobe * (b + d + f + h) + e.rgb) / (4.0 * lobe + 1.0), e.a);
}
)";

/** EASU: 12 pixels around a place, with a filter that is stretched along the edge there. */
const char kUpscaleText[] = R"(layout(location = 0) in vec2 v_Place;
layout(location = 0) out vec4 o_Color;
float roughInverse(float a) { return uintBitsToFloat(0x7EF07EBBu - floatBitsToUint(a)); }    // of 0 a large number
void addTap(inout vec3 color, inout float weight, vec2 offset, vec2 dir, vec2 len, float lobe, float clip, vec3 tap) {
    vec2 v = vec2(dot(offset, dir), dot(offset, vec2(-dir.y, dir.x))) * len;
    float d2 = min(dot(v, v), clip);
    // An approximation of lanczos2 without a sine
    float base = 2.0 / 5.0 * d2 - 1.0;
    float window = lobe * d2 - 1.0;
    float w = (25.0 / 16.0 * base * base - (25.0 / 16.0 - 1.0)) * window * window;
    color += tap * w;
    weight += w;
}
/** The direction and the strength of the edge at c, from the cross  a / b c d / e. */
void addEdge(inout vec2 dir, inout float len, float w, float a, float b, float c, float d, float e) {
    vec2 whole = vec2(d - b, e - a);
    vec2 larger = max(abs(vec2(d - c, e - c)), abs(vec2(c - b, c - a)));
    vec2 part = clamp(abs(whole) * vec2(roughInverse(larger.x), roughInverse(larger.y)), 0.0, 1.0);
    dir += whole * w;
    len += dot(part * part, vec2(w));
}
vec3 tap(ivec2 id) { return pixelAt(id).rgb; }
float luma(vec3 color) { return dot(color, vec3(0.5, 1.0, 0.5)); }
void main() {
    vec2 pp = v_Place * vec2(textureSize(s_Color, 0)) - 0.5;
    ivec2 id = ivec2(floor(pp));
    pp = fract(pp);
    //    b c
    //  e f g h
    //  i j k l
    //    n o
    vec3 b = tap(id + ivec2(0, -1)), c = tap(id + ivec2(1, -1));
    vec3 e = tap(id + ivec2(-1, 0)), f = tap(id), g = tap(id + ivec2(1, 0)), h = tap(id + ivec2(2, 0));
    vec3 i = tap(id + ivec2(-1, 1)), j = tap(id + ivec2(0, 1)), k = tap(id + ivec2(1, 1)), l = tap(id + ivec2(2, 1));
    vec3 n = tap(id + ivec2(0, 2)), o = tap(id + ivec2(1, 2));
    float fL = luma(f), gL = luma(g), jL = luma(j), kL = luma(k);
    vec2 dir = vec2(0.0);
    float len = 0.0;
    addEdge(dir, len, (1.0 - pp.x) * (1.0 - pp.y), luma(b), luma(e), fL, gL, jL);
    addEdge(dir, len, pp.x * (1.0 - pp.y), luma(c), fL, gL, luma(h), kL);
    addEdge(dir, len, (1.0 - pp.x) * pp.y, fL, luma(i), jL, kL, luma(n));
    addEdge(dir, len, pp.x * pp.y, gL, jL, kL, luma(l), luma(o));
    float square = dot(dir, dir);
    dir = square < 1.0 / 32768.0 ? vec2(1.0, 0.0) : dir * inversesqrt(square);
    len = 0.25 * len * len;
    float stretch = 1.0 / max(abs(dir.x), abs(dir.y));
    vec2 lengths = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lobe = 0.5 + (1.0 / 4.0 - 0.04 - 0.5) * len;
    float clip = 1.0 / lobe;
    vec3 color = vec3(0.0);
    float weight = 0.0;
#define TAP(X, Y, COLOR) addTap(color, weight, vec2(X, Y) - pp, dir, lengths, lobe, clip, COLOR)
    TAP(0.0, -1.0, b); TAP(1.0, -1.0, c);
    TAP(-1.0, 0.0, e); TAP(0.0, 0.0, f); TAP(1.0, 0.0, g); TAP(2.0, 0.0, h);
    TAP(-1.0, 1.0, i); TAP(0.0, 1.0, j); TAP(1.0, 1.0, k); TAP(2.0, 1.0, l);
    TAP(0.0, 2.0, n); TAP(1.0, 2.0, o);
    // Not beyond the four pixels nearest to it
    o_Color = vec4(clamp(color / weight, min(min(f, g), min(j, k)), max(max(f, g), max(j, k))), 1.0);
}
)";

enum { kOff, kFxaa, kSmaa };    // of HOST_SETTING_ANTI_ALIASING
constexpr float kStrengths[] = {0.0f, 0.5f, 1.0f};    // by HOST_SETTING_SHARPENING

struct State {
    GLuint  m_copy, m_fxaa, m_edgesOf, m_weightsOf, m_blend, m_sharpen, m_upscale;    // programs
    GLuint  m_areas, m_lengths, m_linear, m_nearest;
    GLuint  m_framebuffer;
    GLsizei m_width, m_height;                                             // of the next three
    GLuint  m_second, m_edges, m_weights;
    GLuint  m_shown, m_larger;                                             // for DrawUpscaled
    GLsizei m_shownWidth, m_largerWidth;
};
State s_state{};

GLuint MakeProgram(const char* pText, const char* pName) {
    return MakeCoverProgram((std::string(kHeadText) + pText).c_str(), pName);
}

GLuint MakeSampler(GLint filter) {
    GLuint sampler;
    glCreateSamplers(1, &sampler);
    glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, filter);
    glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, filter);
    glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return sampler;
}

GLuint MakeTexture(GLenum format, GLsizei width, GLsizei height) {
    GLuint texture;
    glCreateTextures(GL_TEXTURE_2D, 1, &texture);
    CreateStorage(texture, 1, format, width, height);
    return texture;
}

void Prepare() {
    s_state.m_copy = MakeProgram(kCopyText, "copy of the picture");
    s_state.m_fxaa = MakeProgram(kFxaaText, "FXAA");
    s_state.m_sharpen = MakeProgram(kSharpenText, "sharpening");
    s_state.m_upscale = MakeProgram(kUpscaleText, "a larger picture");
    s_state.m_linear = MakeSampler(GL_LINEAR);
    glCreateFramebuffers(1, &s_state.m_framebuffer);
}

void PrepareSmaa() {
    using namespace metal::effects;
    s_state.m_edgesOf = MakeProgram(kSmaaEdgesText, "SMAA, edges");
    s_state.m_weightsOf = MakeCoverProgram(kSmaaWeightsText, "SMAA, weights");
    s_state.m_blend = MakeProgram(kSmaaBlendText, "SMAA, blending");
    s_state.m_nearest = MakeSampler(GL_NEAREST);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    s_state.m_areas = MakeTexture(GL_RG8, kSmaaAreaWidth, kSmaaAreaHeight);
    glTextureSubImage2D(s_state.m_areas, 0, 0, 0, kSmaaAreaWidth, kSmaaAreaHeight, GL_RG, GL_UNSIGNED_BYTE, kSmaaAreas);
    s_state.m_lengths = MakeTexture(GL_R8, kSmaaLengthWidth, kSmaaLengthHeight);
    glTextureSubImage2D(s_state.m_lengths, 0, 0, 0, kSmaaLengthWidth, kSmaaLengthHeight, GL_RED, GL_UNSIGNED_BYTE, kSmaaLengths);
}

void DeleteTexture(GLuint& texture) {
    glDeleteTextures(1, &texture);
    texture = 0;
}

void Draw(GLuint program, GLuint target, GLsizei width, GLsizei height) {
    glNamedFramebufferTexture(s_state.m_framebuffer, GL_COLOR_ATTACHMENT0, target, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s_state.m_framebuffer);
    Cover(program, 0, 0, width, height);
}

void Bind(GLuint unit, GLuint texture, GLuint sampler) {
    glBindTextureUnit(unit, texture);
    glBindSampler(unit, sampler);
}

}  // namespace

void DrawEffects(GLuint picture, GLenum format, GLsizei width, GLsizei height, bool hasEmptyEdge, int sharpening) {
    const int antiAliasing = hostSettings_Get(HOST_SETTING_ANTI_ALIASING);
    const bool isOff = antiAliasing == kOff && sharpening == 0;
    if (isOff || width != s_state.m_width || height != s_state.m_height) {
        DeleteTexture(s_state.m_second);
        DeleteTexture(s_state.m_edges);
        DeleteTexture(s_state.m_weights);
        s_state.m_width = width;
        s_state.m_height = height;
    }
    if (isOff) {
        return;
    }
    if (s_state.m_framebuffer == 0) {
        Prepare();
    }
    if (s_state.m_second == 0) {
        s_state.m_second = MakeTexture(format, width, height);
    }
    GLuint first = antiAliasing == kFxaa ? s_state.m_fxaa : s_state.m_copy;
    if (antiAliasing == kSmaa) {
        if (s_state.m_areas == 0) {
            PrepareSmaa();
        }
        if (s_state.m_edges == 0) {
            s_state.m_edges = MakeTexture(GL_RG8, width, height);
            s_state.m_weights = MakeTexture(GL_RGBA8, width, height);
        }
        first = s_state.m_blend;
        Bind(0, picture, s_state.m_linear);
        glProgramUniform1i(s_state.m_edgesOf, 0, hasEmptyEdge);
        Draw(s_state.m_edgesOf, s_state.m_edges, width, height);
        Bind(0, s_state.m_edges, s_state.m_linear);
        Bind(1, s_state.m_areas, s_state.m_linear);
        Bind(2, s_state.m_lengths, s_state.m_nearest);
        Draw(s_state.m_weightsOf, s_state.m_weights, width, height);
        Bind(1, s_state.m_weights, s_state.m_linear);
    }
    Bind(0, picture, s_state.m_linear);
    glProgramUniform1i(first, 0, hasEmptyEdge);
    Draw(first, s_state.m_second, width, height);

    Bind(0, s_state.m_second, s_state.m_linear);
    if (sharpening != 0) {
        glProgramUniform1f(s_state.m_sharpen, 1, kStrengths[sharpening]);
    }
    const GLuint second = sharpening != 0 ? s_state.m_sharpen : s_state.m_copy;
    glProgramUniform1i(second, 0, 0);
    Draw(second, picture, width, height);
}

void ForgetUpscaled() {
    DeleteTexture(s_state.m_shown);
    DeleteTexture(s_state.m_larger);
}

void DrawUpscaled(GLuint show, GLsizei width, GLsizei height, const hostRect& area, int sharpening) {
    const GLsizei areaWidth = area.m_right - area.m_left;
    const GLsizei areaHeight = area.m_bottom - area.m_top;
    if (s_state.m_framebuffer == 0) {
        Prepare();
    }
    if (s_state.m_shown == 0 || s_state.m_shownWidth != width) {
        DeleteTexture(s_state.m_shown);
        s_state.m_shown = MakeTexture(GL_RGBA8, width, height);
        s_state.m_shownWidth = width;
    }
    if (s_state.m_larger != 0 && (sharpening == 0 || s_state.m_largerWidth != areaWidth)) {
        DeleteTexture(s_state.m_larger);
    }
    if (s_state.m_larger == 0 && sharpening != 0) {
        s_state.m_larger = MakeTexture(GL_RGBA8, areaWidth, areaHeight);
        s_state.m_largerWidth = areaWidth;
    }
    Draw(show, s_state.m_shown, width, height);    // with the brightness of the screen, which the filter counts on
    Bind(0, s_state.m_shown, s_state.m_linear);
    GLuint last = s_state.m_upscale;
    if (sharpening != 0) {
        Draw(s_state.m_upscale, s_state.m_larger, areaWidth, areaHeight);
        Bind(0, s_state.m_larger, s_state.m_linear);
        last = s_state.m_sharpen;
        glProgramUniform1f(last, 1, kStrengths[sharpening]);
        glProgramUniform1i(last, 0, 0);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);    // the first row of the window is the lower one
    Cover(last, area.m_left, area.m_top, areaWidth, areaHeight);
    glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
}

}  // namespace opengl

#endif  // TT_PLATFORM_DESKTOP || TT_PLATFORM_PS5
