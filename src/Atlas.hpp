#pragma once
#include "Gif.hpp"
#include <string>
#include <string_view>

namespace animated_icons {
struct ScaledAtlas { Animation animation; std::string plist; };
geode::Result<ScaledAtlas> scaleAtlas(const Animation& source, std::string_view plist, int divisor);
geode::Result<Bytes> encodeAnimation(const Animation& animation);
}
