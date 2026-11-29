#pragma once

#include "DynamicEqModule.h"
#include "EqualizerModule.h"
#include "ExciterModule.h"
#include "GainModule.h"
#include "MasterRebalanceModule.h"
#include "MaximizerModule.h"
#include "MultibandCompressorModule.h"
#include "SpectralModules.h"
#include "StemEqModule.h"
#include "StereoImagerModule.h"
#include "UnlimiterModule.h"
#include "VintageModules.h"
#include <array>

namespace oxygen
{
    struct ModuleDefinition
    {
        const char* automationID;
        std::unique_ptr<MasteringModule> (*create)();
    };

    template <class Module>
    std::unique_ptr<MasteringModule> createModule() { return std::make_unique<Module>(); }

    // Stable registration order. The first six processors form a fresh rack.
    inline constexpr size_t coreModuleCount = 6;
    inline constexpr auto moduleCatalogue = std::to_array<ModuleDefinition>({
        { "eq", createModule<EqualizerModule> },
        { "dynamicEq", createModule<DynamicEqModule> },
        { "dynamics", createModule<MultibandCompressorModule> },
        { "imager", createModule<StereoImagerModule> },
        { "gain", createModule<GainModule> },
        { "maximizer", createModule<MaximizerModule> },
        { "stemEq", createModule<StemEqModule> },
        { "unlimiter", createModule<UnlimiterModule> },
        { "bassControl", [] { return makeSpectralModule(SpectralKind::bassControl); } },
        { "clarity", [] { return makeSpectralModule(SpectralKind::clarity); } },
        { "impact", [] { return makeSpectralModule(SpectralKind::impact); } },
        { "lowEndFocus", [] { return makeSpectralModule(SpectralKind::lowEndFocus); } },
        { "spectralShaper", [] { return makeSpectralModule(SpectralKind::spectralShaper); } },
        { "stabilizer", [] { return makeSpectralModule(SpectralKind::stabilizer); } },
        { "vintageComp", [] { return makeVintageModule(VintageKind::compressor); } },
        { "vintageEq", [] { return makeVintageModule(VintageKind::equalizer); } },
        { "vintageLimiter", [] { return makeVintageModule(VintageKind::limiter); } },
        { "vintageTape", [] { return makeVintageModule(VintageKind::tape); } },
        { "exciter", createModule<ExciterModule> },
        { "masterRebalance", createModule<MasterRebalanceModule> }
    });
}
