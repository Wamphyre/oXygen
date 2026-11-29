#pragma once

#include "../MasteringModule.h"
#include <memory>

namespace oxygen
{
    enum class SpectralKind { bassControl, clarity, impact, lowEndFocus, spectralShaper, stabilizer };

    std::unique_ptr<MasteringModule> makeSpectralModule(SpectralKind kind);
}
