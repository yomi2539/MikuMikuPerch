#pragma once
#include <filesystem>

#include <cstdint>
#include <string>
#include <vector>

namespace MotionTraceEditor::PreviewTextureFileLoader
{
    // Uncompressed / RLE 24/32-bit TGA to straight RGBA8, top-left origin.
    bool LoadTgaPixels(
        const std::filesystem::path& path,
        std::vector<std::uint8_t>& rgba,
        unsigned& width,unsigned& height);
}
