#include "EditorAtlas.hpp"
#include "Atlas.hpp"

#include <fmt/format.h>
#include <algorithm>
#include <cmath>

using namespace geode;

namespace animated_icons {
namespace {

constexpr int maxSize = 1024;
constexpr std::size_t maxDecodedBytes = 64 * 1024 * 1024;

struct PlacedPiece {
    const EditorPiece& piece;
    int width;
    int height;
    int x;
    int y;
};

bool placePieces(std::vector<PlacedPiece>& pieces, int width, int& height) {
    int x = 1;
    int y = 1;
    int rowHeight = 0;
    for (auto& piece : pieces) {
        if (x + piece.width + 1 > width) {
            x = 1;
            y += rowHeight + 2;
            rowHeight = 0;
        }
        piece.x = x;
        piece.y = y;
        x += piece.width + 2;
        rowHeight = std::max(rowHeight, piece.height);
    }
    height = y + rowHeight + 1;
    return height <= maxSize;
}

void drawPiece(Animation& atlas, const PlacedPiece& placed) {
    auto& piece = placed.piece;
    auto [bottomLeft, bottomRight, topLeft] = piece.position;
    EditorPoint right{bottomRight.x - bottomLeft.x, bottomRight.y - bottomLeft.y};
    EditorPoint up{topLeft.x - bottomLeft.x, topLeft.y - bottomLeft.y};
    float det = right.x * up.y - right.y * up.x;
    if (std::abs(det) < 0.00001f) return;

    auto& image = *piece.image;
    auto [uvLeft, uvRight, uvTop] = piece.uv;
    std::vector<int> samples(placed.width * placed.height, -1);
    for (int y = 0; y < placed.height; ++y) {
        for (int x = 0; x < placed.width; ++x) {
            auto dx = x + 0.5f - placed.width / 2.f - bottomLeft.x;
            auto dy = placed.height / 2.f - y - 0.5f - bottomLeft.y;
            auto u = (dx * up.y - dy * up.x) / det;
            auto v = (right.x * dy - right.y * dx) / det;
            if (u < 0 || u >= 1 || v < 0 || v >= 1) continue;
            auto texX = uvLeft.x + u * (uvRight.x - uvLeft.x) + v * (uvTop.x - uvLeft.x);
            auto texY = uvLeft.y + u * (uvRight.y - uvLeft.y) + v * (uvTop.y - uvLeft.y);
            auto ix = std::clamp(static_cast<int>(texX * image.width), 0, image.width - 1);
            auto iy = std::clamp(static_cast<int>(texY * image.height), 0, image.height - 1);
            samples[y * placed.width + x] = (iy * image.width + ix) * 4;
        }
    }
    auto frameSize = std::size_t(atlas.width) * atlas.height * 4;
    for (std::size_t frame = 0; frame < atlas.frameEnds.size(); ++frame) {
        auto source = image.frame(image.frameEnds.size() == 1 ? 0 : frame);
        auto* dest = atlas.pixels.data() + frame * frameSize;
        for (int y = 0; y < placed.height; ++y) {
            for (int x = 0; x < placed.width; ++x) {
                auto sample = samples[y * placed.width + x];
                if (sample < 0) continue;
                auto offset = ((placed.y + y) * atlas.width + placed.x + x) * 4;
                std::copy_n(source.data() + sample, 4, dest + offset);
            }
        }
    }
}

}

Result<std::array<EditorIconFiles, 3>> renderEditedIcon(
    const Animation& source, const std::vector<EditorPiece>& pieces
) {
    std::vector<PlacedPiece> placed;
    int width = 16;
    for (auto& piece : pieces) {
        auto [a, b, c] = piece.position;
        EditorPoint d{b.x + c.x - a.x, b.y + c.y - a.y};
        auto w = 2 * std::max({std::abs(a.x), std::abs(b.x), std::abs(c.x), std::abs(d.x)});
        auto h = 2 * std::max({std::abs(a.y), std::abs(b.y), std::abs(c.y), std::abs(d.y)});
        if (!std::isfinite(w) || !std::isfinite(h) || w > maxSize - 2 || h > maxSize - 2) {
            return Err("edited icon is too large");
        }
        auto pieceWidth = std::max(1, static_cast<int>(std::ceil(w)));
        auto pieceHeight = std::max(1, static_cast<int>(std::ceil(h)));
        placed.push_back({piece, pieceWidth, pieceHeight, 0, 0});
        width = std::max(width, pieceWidth + 2);
    }
    int height = 0;
    while (!placePieces(placed, width, height)) {
        if (width == maxSize) return Err("edited icon does not fit in size limit");
        width = std::min(maxSize, width * 2);
    }
    auto bytes = std::size_t(width) * height * 4 * source.frameEnds.size();
    if (bytes > maxDecodedBytes) return Err("edited icon exceeds memory limit");

    Animation atlas{width, height, Bytes(bytes), source.frameEnds};
    std::string plist = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<plist version=\"1.0\"><dict><key>frames</key><dict>\n";
    for (auto& part : placed) {
        drawPiece(atlas, part);
        plist += fmt::format(
            "<key>icon{}.png</key><dict>"
            "<key>x</key><integer>{}</integer><key>y</key><integer>{}</integer>"
            "<key>width</key><integer>{}</integer><key>height</key><integer>{}</integer>"
            "<key>originalWidth</key><integer>{}</integer><key>originalHeight</key><integer>{}</integer>"
            "</dict>\n",
            part.piece.suffix, part.x, part.y, part.width, part.height, part.width, part.height
        );
    }
    plist += "</dict><key>metadata</key><dict><key>format</key><integer>0</integer></dict></dict></plist>\n";

    std::array<EditorIconFiles, 3> files;
    GEODE_UNWRAP_INTO(auto animation, encodeAnimation(atlas));
    GEODE_UNWRAP_INTO(files[0].png, makeIconPng(atlas, 0, animation, true));
    files[0].plist = std::move(plist);
    for (int index = 1; index < 3; ++index) {
        GEODE_UNWRAP_INTO(auto scaled, scaleAtlas(atlas, files[0].plist, 1 << index));
        GEODE_UNWRAP_INTO(auto encoded, encodeAnimation(scaled.animation));
        GEODE_UNWRAP_INTO(files[index].png, makeIconPng(scaled.animation, 0, encoded, true));
        files[index].plist = std::move(scaled.plist);
    }
    return Ok(std::move(files));
}

}
