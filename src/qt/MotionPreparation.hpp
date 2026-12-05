// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <mmp/sdk/Motion.hpp>
#include <vector>
namespace mmp::qtapp {
struct MotionLoadRequest {std::shared_ptr<mmp::sdk::MotionPlayback> owner;QUrl body,lip;};
struct MotionLoadResult {mmp::sdk::MotionRef clip,lip;QString error;};
std::vector<MotionLoadResult> prepareMotionTargets(const std::vector<MotionLoadRequest>&);
}
