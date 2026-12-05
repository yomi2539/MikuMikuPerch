// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "VmdMotion.hpp"
#include <mmp/sdk/Motion.hpp>
namespace mmp::qtapp {
struct VmdPreparedMotion final : mmp::sdk::PreparedMotion {
 std::shared_ptr<const VmdMotion> clip;
 explicit VmdPreparedMotion(std::shared_ptr<const VmdMotion>value):clip(std::move(value)){format="vmd";durationSeconds=clip->lastFrame()/30.;}
};
}
