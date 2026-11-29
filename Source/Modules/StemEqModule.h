#pragma once

#include "StemMixModule.h"

namespace oxygen
{
    class StemEqModule final : public StemMixModule
    {
    public:
        StemEqModule();

    private:
        static Layout makeLayout();

        struct Settings
        {
            float gain, low, frequency, q, bell, high;
            bool solo;
            bool operator==(const Settings&) const = default;
        };

        struct Controls
        {
            std::atomic<float> *gain, *low, *frequency, *q, *bell, *high, *solo;
            Settings read() const noexcept;
        };

        bool updateStemGains(GainCurves&, const std::vector<float>&, double sampleRate, bool refreshAll) override;
        std::array<Controls, stemCount> controls {};
        std::array<Settings, stemCount> cachedSettings {};
        bool neutral = true;
    };
}
