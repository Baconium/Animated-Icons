#pragma once
#include "Gif.hpp"
#include <optional>
#include <string>
#include <string_view>

namespace animated_icons {
struct GdiContents {
    std::string name;
    Bytes image;
    std::optional<std::string> plist;
};
geode::Result<GdiContents> readGdi(const std::filesystem::path& path, std::string_view expectedGamemode);
}
