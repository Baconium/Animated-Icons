#pragma once

#include "Gif.hpp"
#include <array>
#include <memory>
#include <string>

namespace animated_icons {

struct EditorPoint {
    float x;
    float y;
};

struct EditorPiece {
    std::string suffix;
    std::shared_ptr<const Animation> image;
    std::array<EditorPoint, 3> position;
    std::array<EditorPoint, 3> uv;
};

struct EditorIconFiles {
    Bytes png;
    std::string plist;
};

geode::Result<std::array<EditorIconFiles, 3>> renderEditedIcon(
    const Animation& source, const std::vector<EditorPiece>& pieces
);

}
