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
    int side;
    Bytes pixels;
    std::vector<int> frameEnds;
    std::span<const std::uint8_t> frame(std::size_t index) const {
        auto size = static_cast<std::size_t>(side * side * 4);
        return std::span(pixels).subspan(index * size, size);
    }
};

geode::Result<Bytes> readGif(const std::filesystem::path& path);
geode::Result<Animation> decodeGif(std::span<const std::uint8_t> gif, int side);
Bytes readEmbeddedGif(const std::filesystem::path& png);
geode::Result<Bytes> makeIconPng(const Animation& source, int side, std::span<const std::uint8_t> gif);

}
