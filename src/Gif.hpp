#pragma once

#include <Geode/Result.hpp>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace animated_icons {

using Bytes = std::vector<std::uint8_t>;
inline constexpr int iconSize = 30;
inline constexpr int atlasPadding = 2;

struct Animation {
    int width;
    int height;
    Bytes pixels;
    std::vector<int> frameEnds;
    std::span<const std::uint8_t> frame(std::size_t index) const {
        auto size = static_cast<std::size_t>(width * height * 4);
        return std::span(pixels).subspan(index * size, size);
    }
};

geode::Result<Bytes> readAnimation(const std::filesystem::path& path);
geode::Result<Animation> decodeAnimation(std::span<const std::uint8_t> gif, int side, bool allowSingleFrame = false);
struct EmbeddedGif { Bytes bytes; bool atlas = false; };
EmbeddedGif readEmbeddedGif(const std::filesystem::path& png);
geode::Result<Bytes> makeIconPng(const Animation& source, int side, std::span<const std::uint8_t> gif, bool atlas = false);

}
