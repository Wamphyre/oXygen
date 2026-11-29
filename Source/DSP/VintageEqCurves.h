#pragma once

#include <array>
#include <algorithm>

namespace oxygen::dsp
{
    struct VintageEqPoint { double frequencyRatio, q, gainDb; };
    using VintageEqCurve = std::array<VintageEqPoint, 5>;

    // Independent RBJ fits to low-level impulse responses at knob positions
    // 2, 4, 6, 8, 10. Frequency is relative to the front-panel setting.
    constexpr VintageEqCurve vintageLowBoost {{
        {16.39, .497, 3.231}, {7.599, .490, 6.830}, {4.788, .478, 10.475},
        {3.471, .463, 13.831}, {2.760, .448, 16.631}
    }};
    constexpr VintageEqCurve vintageLowCut {{
        {9.659, .485, -8.561}, {6.160, .468, -12.788}, {4.833, .453, -15.618},
        {4.098, .441, -17.750}, {3.617, .431, -19.460}
    }};
    constexpr VintageEqCurve vintageLowMidBoost {{
        {1.017, 1.945, 1.463}, {1.017, 1.076, 3.222}, {1.017, .814, 5.431},
        {1.017, .724, 8.400}, {1.017, .753, 12.948}
    }};
    constexpr VintageEqCurve vintageMidCut {{
        {1.046, .646, -2.052}, {1.046, .678, -3.996}, {1.045, .791, -6.267},
        {1.044, .988, -9.308}, {1.043, 1.389, -14.192}
    }};
    constexpr VintageEqCurve vintageHighMidBoost {{
        {1.230, 5.736, 1.166}, {1.231, 3.092, 2.511}, {1.232, 2.254, 4.102},
        {1.232, 1.887, 6.051}, {1.233, 1.743, 8.570}
    }};
    constexpr VintageEqCurve vintageHighBoost {{
        {.822, .531, .781}, {.854, .374, 2.299}, {.878, .310, 4.376},
        {.884, .293, 7.271}, {.865, .326, 11.824}
    }};
    constexpr VintageEqCurve vintageHighCut {{
        {.622, .494, -1.080}, {.433, .495, -2.980}, {.372, .491, -5.687},
        {.382, .478, -9.999}, {.540, .427, -19.149}
    }};

    inline VintageEqPoint vintageEqResponse(const VintageEqCurve& curve, double amount)
    {
        const double position = 0.5 * std::clamp(amount, 0.0, 10.0);
        if (position <= 1.0)
            return { curve[0].frequencyRatio, curve[0].q, curve[0].gainDb * position };

        const size_t index = std::min((size_t) position - 1, curve.size() - 2);
        const double mix = position - (double) (index + 1);
        const auto& a = curve[index];
        const auto& b = curve[index + 1];
        return { 1.0 / ((1.0 - mix) / a.frequencyRatio + mix / b.frequencyRatio),
                 a.q + (b.q - a.q) * mix, a.gainDb + (b.gainDb - a.gainDb) * mix };
    }
}
