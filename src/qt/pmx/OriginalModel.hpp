// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Character.hpp"
namespace mmp::qtapp {
std::unique_ptr<Character> openOriginalModel(const std::filesystem::path &file);
}
