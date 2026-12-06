#include "Gif.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <gif_lib.h>
#include <memory>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include <stb_image_write.h>

using namespace geode;

namespace animated_icons {
namespace {

constexpr std::size_t maxFileSize = 8 * 1024 * 1024;
constexpr int maxDimension = 1024;
constexpr int maxFrames = 240;
constexpr int maxCanvasPixels = 64 * 1024 * 1024;
constexpr std::array<std::uint8_t, 8> pngSignature{137, 80, 78, 71, 13, 10, 26, 10};
constexpr std::array<std::uint8_t, 4> gifChunk{'a', 'i', 'G', 'F'};
constexpr std::size_t pngHeaderSize = 33;
using Pixel = std::array<std::uint8_t, 4>;

std::uint32_t readBigEndian(const std::uint8_t* data) {
    return (std::uint32_t(data[0]) << 24) | (std::uint32_t(data[1]) << 16) |
           (std::uint32_t(data[2]) << 8) | data[3];
}

void writeBigEndian(Bytes& data, std::uint32_t value) {
    for (int shift : {24, 16, 8, 0}) {
        data.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

std::uint32_t chunkCrc(std::span<const std::uint8_t> data) {
    constexpr auto table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t i = 0; i < values.size(); ++i) {
            auto crc = i;
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
            }
            values[i] = crc;
        }
        return values;
    }();
    std::uint32_t crc = 0xffffffffu;
    for (auto byte : gifChunk) {
        crc = table[(crc ^ byte) & 255] ^ (crc >> 8);
    }
    for (auto byte : data) {
        crc = table[(crc ^ byte) & 255] ^ (crc >> 8);
    }
    return crc ^ 0xffffffffu;
}

int readFromMemory(GifFileType* file, GifByteType* output, int requested) {
    auto& remaining = *static_cast<std::span<const std::uint8_t>*>(file->UserData);
    auto size = std::min(remaining.size(), static_cast<std::size_t>(requested));
    if (size != 0) std::memcpy(output, remaining.data(), size);
    remaining = remaining.subspan(size);
    return static_cast<int>(size);
}

Pixel paletteColor(const GifColorType& color) {
    return {color.Red, color.Green, color.Blue, 255};
}

void fitFrame(std::span<const Pixel> canvas, int width, int height, int side, std::uint8_t* output) {
    auto longest = std::max(width, height);
    auto scaledWidth = std::max(1, (width * side + longest / 2) / longest);
    auto scaledHeight = std::max(1, (height * side + longest / 2) / longest);
    auto left = (side - scaledWidth) / 2;
    auto top = (side - scaledHeight) / 2;
    for (int y = 0; y < scaledHeight; ++y) {
        auto sourceY = ((2 * y + 1) * height) / (2 * scaledHeight);
        for (int x = 0; x < scaledWidth; ++x) {
            auto sourceX = ((2 * x + 1) * width) / (2 * scaledWidth);
            auto& pixel = canvas[sourceY * width + sourceX];
            auto destination = ((y + top) * side + x + left) * 4;
            std::copy(pixel.begin(), pixel.end(), output + destination);
        }
    }
}

bool readExtension(GifFileType* file, GraphicsControlBlock& control) {
    int type;
    GifByteType* block;
    if (DGifGetExtension(file, &type, &block) == GIF_ERROR) return false;
    if (type == GRAPHICS_EXT_FUNC_CODE &&
        (!block || DGifExtensionToGCB(block[0], block + 1, &control) == GIF_ERROR)) {
        return false;
    }
    if (type == PLAINTEXT_EXT_FUNC_CODE) control = {0, false, 0, NO_TRANSPARENT_COLOR};
    while (block) {
        if (DGifGetExtensionNext(file, &block) == GIF_ERROR) return false;
    }
    return true;
}

bool drawImage(GifFileType* file, const GraphicsControlBlock& control, std::span<Pixel> canvas) {
    auto& image = file->Image;
    auto palette = image.ColorMap ? image.ColorMap : file->SColorMap;
    if (!palette) return false;

    std::vector<GifPixelType> line(image.Width);
    auto drawLine = [&](int y) {
        if (DGifGetLine(file, line.data(), image.Width) == GIF_ERROR) return false;
        auto destination = canvas.subspan((image.Top + y) * file->SWidth + image.Left, image.Width);
        for (int x = 0; x < image.Width; ++x) {
            auto index = line[x];
            if (index == control.TransparentColor) continue;
            if (index >= palette->ColorCount) return false;
            destination[x] = paletteColor(palette->Colors[index]);
        }
        return true;
    };

    if (image.Interlace) {
        constexpr std::array starts{0, 4, 2, 1};
        constexpr std::array steps{8, 8, 4, 2};
        for (std::size_t pass = 0; pass < starts.size(); ++pass) {
            for (int y = starts[pass]; y < image.Height; y += steps[pass]) {
                if (!drawLine(y)) return false;
            }
        }
    } else {
        for (int y = 0; y < image.Height; ++y) {
            if (!drawLine(y)) return false;
        }
    }
    return true;
}
}
Result<Bytes> readGif(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return Err("The selected GIF could not be opened.");
    auto size = input.tellg();
    if (size < 6 || size > static_cast<std::streamoff>(maxFileSize)) {
        return Err("Choose a GIF no larger than 8 MiB.");
    }
    Bytes bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        return Err("The selected GIF could not be read.");
    }
    return Ok(std::move(bytes));
}

Result<Animation> decodeGif(std::span<const std::uint8_t> gif, int side) {
    if (gif.size() < 6 || (std::memcmp(gif.data(), "GIF87a", 6) != 0 &&
                          std::memcmp(gif.data(), "GIF89a", 6) != 0)) {
        return Err("this file isnt a GIF yo");
    }

    auto close = [](GifFileType* file) { DGifCloseFile(file, nullptr); };
    std::unique_ptr<GifFileType, decltype(close)> file(DGifOpen(&gif, readFromMemory, nullptr), close);
    if (!file) return Err("your GIF is damaged, the header is screwed up");
    auto width = file->SWidth;
    auto height = file->SHeight;
    if (width <= 0 || height <= 0 || width > maxDimension || height > maxDimension) {
        return Err("your GIF is too large, max size is 1024x1024");
    }

    Animation animation{side, {}, {}};
    std::vector<Pixel> canvas(width * height);
    std::vector<Pixel> previous;
    Pixel background{};
    if (file->SColorMap && file->SBackGroundColor < file->SColorMap->ColorCount) {
        background = paletteColor(file->SColorMap->Colors[file->SBackGroundColor]);
    }
    GraphicsControlBlock control{0, false, 0, NO_TRANSPARENT_COLOR};
    int duration = 0;

    for (;;) {
        GifRecordType record;
        if (DGifGetRecordType(file.get(), &record) == GIF_ERROR) {
            return Err("your GIF is damaged, the frames stopped coming and the frames stopped coming, fed to the rules and I hit the ground running");
        }
        if (record == TERMINATE_RECORD_TYPE) break;
        if (record == EXTENSION_RECORD_TYPE) {
            if (!readExtension(file.get(), control)) return Err("your GIF is damaged, an extension is screwed up");
            continue;
        }
        if (record != IMAGE_DESC_RECORD_TYPE || DGifGetImageHeader(file.get()) == GIF_ERROR) {
            return Err("your GIF is damaged, a frame header is screwed up");
        }

        auto frameCount = animation.frameEnds.size() + 1;
        if (frameCount > maxFrames || frameCount * canvas.size() > maxCanvasPixels) {
            return Err("your GIF has too many frames for its size. either shorten it or lower the resolution");
        }
        auto& image = file->Image;
        if (image.Width <= 0 || image.Height <= 0 || image.Left + image.Width > width ||
            image.Top + image.Height > height) {
            return Err("your GIF is damaged, one or more frames extend outsie of the GIF's canvas");
        }

        auto fill = control.TransparentColor == NO_TRANSPARENT_COLOR ? background : Pixel{};
        if (frameCount == 1) std::ranges::fill(canvas, fill);
        if (control.DisposalMode == DISPOSE_PREVIOUS) previous = canvas;
        if (!drawImage(file.get(), control, canvas)) return Err("your GIF is damaged, one or more frames could not be decoded");

        auto frameStart = animation.pixels.size();
        animation.pixels.resize(frameStart + side * side * 4);
        fitFrame(canvas, width, height, side, animation.pixels.data() + frameStart);
        duration += control.DelayTime > 0 ? control.DelayTime * 10 : 100;
        animation.frameEnds.push_back(duration);

        if (control.DisposalMode == DISPOSE_PREVIOUS) {
            canvas.swap(previous);
        } else if (control.DisposalMode == DISPOSE_BACKGROUND) {
            for (int y = image.Top; y < image.Top + image.Height; ++y) {
                std::fill_n(canvas.begin() + y * width + image.Left, image.Width, fill);
            }
        }
        control = {0, false, 0, NO_TRANSPARENT_COLOR};
    }

    if (animation.frameEnds.size() < 2) return Err("your GIF must have at least two frames");
    return Ok(std::move(animation));
}

Bytes readEmbeddedGif(const std::filesystem::path& png) {
    std::ifstream input(png, std::ios::binary);
    std::array<std::uint8_t, pngHeaderSize + 8> header{};
    if (!input.read(reinterpret_cast<char*>(header.data()), header.size()) ||
        !std::ranges::equal(pngSignature, std::span(header).first(pngSignature.size())) ||
        !std::ranges::equal(gifChunk, std::span(header).last(gifChunk.size()))) {
        return {};
    }

    auto size = readBigEndian(header.data() + pngHeaderSize);
    if (size < 6 || size > maxFileSize) return {};
    Bytes gif(size);
    std::array<std::uint8_t, 4> crc{};
    if (!input.read(reinterpret_cast<char*>(gif.data()), gif.size()) ||
        !input.read(reinterpret_cast<char*>(crc.data()), crc.size()) ||
        chunkCrc(gif) != readBigEndian(crc.data())) {
        return {};
    }
    return gif;
}

Result<Bytes> makeIconPng(const Animation& source, int side, std::span<const std::uint8_t> gif) {
    auto atlasSize = side + atlasPadding;
    Bytes atlas(atlasSize * atlasSize * 4);
    auto first = source.frame(0);
    for (int y = 0; y < side; ++y) {
        auto sourceY = ((2 * y + 1) * source.side) / (2 * side);
        for (int x = 0; x < side; ++x) {
            auto sourceX = ((2 * x + 1) * source.side) / (2 * side);
            auto pixel = first.subspan((sourceY * source.side + sourceX) * 4, 4);
            std::ranges::copy(pixel, atlas.begin() + (y * atlasSize + x) * 4);
        }
    }

    int pngSize = 0;
    std::unique_ptr<unsigned char, decltype(&std::free)> png(
        stbi_write_png_to_mem(atlas.data(), atlasSize * 4, atlasSize, atlasSize, 4, &pngSize), std::free
    );
    if (!png || pngSize <= pngHeaderSize) return Err("the icon PNG encoding failed");

    Bytes output;
    output.reserve(pngSize + gif.size() + 12);
    output.insert(output.end(), png.get(), png.get() + pngHeaderSize);
    writeBigEndian(output, static_cast<std::uint32_t>(gif.size()));
    output.insert(output.end(), gifChunk.begin(), gifChunk.end());
    output.insert(output.end(), gif.begin(), gif.end());
    writeBigEndian(output, chunkCrc(gif));
    output.insert(output.end(), png.get() + pngHeaderSize, png.get() + pngSize);
    return Ok(std::move(output));
}

}