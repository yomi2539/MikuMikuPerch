// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <filesystem>
#include <string>
#include <string_view>
namespace mmp
{
inline std::filesystem::path PathFromUtf8(const std::string &value)
{
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t *>(value.data()), value.size()));
}
inline std::string PathUtf8(const std::filesystem::path &value)
{
    auto bytes = value.generic_u8string();
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}
} // namespace mmp
