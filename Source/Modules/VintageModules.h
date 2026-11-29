#pragma once

#include "../MasteringModule.h"
#include <memory>

namespace oxygen
{
    enum class VintageKind { compressor, equalizer, limiter, tape };

    std::unique_ptr<MasteringModule> makeVintageModule(VintageKind kind);
}
