#pragma once

// sRGB <-> OKLab / OKLCH for the color picker (https://bottosson.github.io/posts/oklab/). L is 0..1, hue is in degrees.

#include <algorithm>
#include <cmath>

namespace mealkit::editor::oklab {

struct Lab {
    float L = 0.0f, a = 0.0f, b = 0.0f;
};
struct Lch {
    float L = 0.0f, C = 0.0f, h = 0.0f;
};

constexpr float kDegrees = 57.29577951f; // per radian
constexpr float kGray = 2e-4f;           // chroma below this has no meaningful hue

inline float toLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
inline float toSrgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; }

inline Lab fromSrgb(const float rgb[3]) {
    const float r = toLinear(rgb[0]), g = toLinear(rgb[1]), b = toLinear(rgb[2]);
    const float l = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    const float m = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    const float s = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    return {0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s, 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
            0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s};
}

inline void toLinearRgb(const Lab& c, float out[3]) {
    const float l = c.L + 0.3963377774f * c.a + 0.2158037573f * c.b;
    const float m = c.L - 0.1055613458f * c.a - 0.0638541728f * c.b;
    const float s = c.L - 0.0894841775f * c.a - 1.2914855480f * c.b;
    const float l3 = l * l * l, m3 = m * m * m, s3 = s * s * s;
    out[0] = 4.0767416621f * l3 - 3.3077115913f * m3 + 0.2309699292f * s3;
    out[1] = -1.2684380046f * l3 + 2.6097574011f * m3 - 0.3413193965f * s3;
    out[2] = -0.0041960863f * l3 - 0.7034186147f * m3 + 1.7076147010f * s3;
}

// Writes sRGB in 0..1. A color outside sRGB keeps its lightness and hue and loses chroma until it fits; returns true then.
inline bool toSrgbGamut(const Lab& c, float out[3]) {
    constexpr float kSlack = 5e-4f; // rounding of the matrices at the edges (white, pure primaries)
    const auto fits = [&](float scale) {
        toLinearRgb({c.L, c.a * scale, c.b * scale}, out);
        return std::min({out[0], out[1], out[2]}) >= -kSlack && std::max({out[0], out[1], out[2]}) <= 1.0f + kSlack;
    };
    const bool outside = !fits(1.0f);
    if (outside) {
        float low = 0.0f, high = 1.0f;
        for (int i = 0; i < 20; ++i) {
            const float middle = (low + high) * 0.5f;
            (fits(middle) ? low : high) = middle;
        }
        fits(low);
    }
    for (int i = 0; i < 3; ++i) out[i] = toSrgb(std::clamp(out[i], 0.0f, 1.0f));
    return outside;
}

// previousHue is kept for grays
inline Lch toLch(const Lab& c, float previousHue = 0.0f) {
    const float chroma = std::hypot(c.a, c.b);
    if (chroma < kGray) return {c.L, 0.0f, previousHue};
    const float hue = std::atan2(c.b, c.a) * kDegrees;
    return {c.L, chroma, hue < 0.0f ? hue + 360.0f : hue};
}

inline Lab toLab(const Lch& c) { return {c.L, c.C * std::cos(c.h / kDegrees), c.C * std::sin(c.h / kDegrees)}; }

} // namespace mealkit::editor::oklab
