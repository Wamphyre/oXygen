#pragma once

#include "StemMixModule.h"

namespace oxygen
{
    class MasterRebalanceModule final : public StemMixModule
    {
    public:
        MasterRebalanceModule();
        ~MasterRebalanceModule() override;
        juce::AudioProcessorEditor* createEditor() override;

    private:
        static Layout makeLayout();
        bool updateStemGains(GainCurves&, const std::vector<float>&, double, bool refreshAll) override;

        void prepareVocalAnalysis(double, size_t, const std::vector<float>&) override;
        const float* vocalWeightsForFrame(const std::vector<float>&, const std::vector<float>&,
                                           const std::vector<float>&, const std::vector<float>&,
                                           const std::vector<float>&) override;

        struct VocalAnalysis;
        std::unique_ptr<VocalAnalysis> vocals;
        const std::atomic<float>& source;
        const std::atomic<float>& gainDb;
        int previousSource = -1;
        float previousGainDb = 0.0f;
    };
}
