#include "Gif.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <gif_lib.h>
#include <memory>
#include <limits>
#include <webp/demux.h>

#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 1024
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#include <stb_image.h>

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
constexpr std::array<std::uint8_t, 4> atlasChunk{'a', 'i', 'G', 'A'};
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

std::uint32_t chunkCrc(std::span<const std::uint8_t> data, std::span<const std::uint8_t> type) {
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
    for (auto byte : type) {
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
Result<Bytes> readAnimation(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return Err("selected animation couldn't be opened");
    auto size = input.tellg();
    if (size < 6 || size > static_cast<std::streamoff>(maxFileSize)) {
        return Err("animation must be smaller than 8mb");
    }
    Bytes bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        return Err("animation is unreadable");
    }
    return Ok(std::move(bytes));
}

static Result<Animation> decodeGif(std::span<const std::uint8_t> gif, int side) {
    if (gif.size() < 6 || (std::memcmp(gif.data(), "GIF87a", 6) != 0 &&
                          std::memcmp(gif.data(), "GIF89a", 6) != 0)) {
        return Err("this file isnt a gif yo");
    }

    auto close = [](GifFileType* file) { DGifCloseFile(file, nullptr); };
    std::unique_ptr<GifFileType, decltype(close)> file(DGifOpen(&gif, readFromMemory, nullptr), close);
    if (!file) return Err("your gif is damaged, the header is screwed up");
    auto width = file->SWidth;
    auto height = file->SHeight;
    if (width <= 0 || height <= 0 || width > maxDimension || height > maxDimension) {
        return Err("your gif is too large, max size is 1024x1024");
    }

    Animation animation{side ? side : width, side ? side : height, {}, {}};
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
            return Err("your gif is damaged, the frames stopped coming and the frames stopped coming, fed to the rules and I hit the ground running");
        }
        if (record == TERMINATE_RECORD_TYPE) break;
        if (record == EXTENSION_RECORD_TYPE) {
            if (!readExtension(file.get(), control)) return Err("your gif is damaged, an extension is screwed up");
            continue;
        }
        if (record != IMAGE_DESC_RECORD_TYPE || DGifGetImageHeader(file.get()) == GIF_ERROR) {
            return Err("your gif is damaged, a frame header is screwed up");
        }

        auto frameCount = animation.frameEnds.size() + 1;
        if (frameCount > maxFrames || frameCount * canvas.size() > maxCanvasPixels ||
            frameCount * static_cast<std::size_t>(animation.width) * animation.height * 4 > 64 * 1024 * 1024) {
            return Err("your gif has too many frames for its size. either shorten it or lower the resolution");
        }
        auto& image = file->Image;
        if (image.Width <= 0 || image.Height <= 0 || image.Left + image.Width > width ||
            image.Top + image.Height > height) {
            return Err("your gif is damaged, one or more frames extend outside of the gif's canvas");
        }

        auto fill = control.TransparentColor == NO_TRANSPARENT_COLOR ? background : Pixel{};
        if (frameCount == 1) std::ranges::fill(canvas, fill);
        if (control.DisposalMode == DISPOSE_PREVIOUS) previous = canvas;
        if (!drawImage(file.get(), control, canvas)) return Err("your gif is damaged, one or more frames could not be decoded");

        auto frameStart = animation.pixels.size();
        animation.pixels.resize(frameStart + animation.width * animation.height * 4);
        if (side) fitFrame(canvas, width, height, side, animation.pixels.data() + frameStart);
        else std::memcpy(animation.pixels.data() + frameStart, canvas.data(), canvas.size() * sizeof(Pixel));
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

    if (animation.frameEnds.size() < 2) return Err("your gif must have at least two frames");
    return Ok(std::move(animation));
}

static Result<Animation> decodeWebP(std::span<const std::uint8_t> bytes, int side, bool allowSingleFrame) {
    WebPData data{bytes.data(), bytes.size()};
    std::unique_ptr<WebPDemuxer, decltype(&WebPDemuxDelete)> demux(WebPDemux(&data), WebPDemuxDelete);
    if (!demux) return Err("webp animation is damaged");
    auto width = WebPDemuxGetI(demux.get(), WEBP_FF_CANVAS_WIDTH);
    auto height = WebPDemuxGetI(demux.get(), WEBP_FF_CANVAS_HEIGHT);
    auto count = WebPDemuxGetI(demux.get(), WEBP_FF_FRAME_COUNT);
    if (!width || !height || width > maxDimension || height > maxDimension) {
        return Err("webp is too big");
    }
    if (count < (allowSingleFrame ? 1u : 2u) || count > maxFrames) return Err("webp is too long");
    auto outWidth = side ? side : static_cast<int>(width);
    auto outHeight = side ? side : static_cast<int>(height);
    if (std::size_t(count) * width * height > maxCanvasPixels ||
        std::size_t(count) * outWidth * outHeight * 4 > 64 * 1024 * 1024) {
        return Err("webp has too many frames");
    }
    WebPIterator iterator{};
    if (!WebPDemuxGetFrame(demux.get(), 1, &iterator)) return Err("webp is damaged");
    std::int64_t duration = 0;
    do {
        duration += iterator.duration > 0 ? iterator.duration : 100;
    } while (WebPDemuxNextFrame(&iterator));
    WebPDemuxReleaseIterator(&iterator);
    if (duration > std::numeric_limits<int>::max()) return Err("webp is too long");

    WebPAnimDecoderOptions options{};
    if (!WebPAnimDecoderOptionsInit(&options)) return Err("webp decoder couldn't start");
    options.color_mode = MODE_RGBA;
    std::unique_ptr<WebPAnimDecoder, decltype(&WebPAnimDecoderDelete)> decoder(
        WebPAnimDecoderNew(&data, &options), WebPAnimDecoderDelete);
    if (!decoder) return Err("webp animation could not be decoded");
    Animation animation{outWidth, outHeight, {}, {}};
    animation.pixels.reserve(std::size_t(count) * outWidth * outHeight * 4);
    int previousTimestamp = 0;
    int adjustedTimestamp = 0;
    while (WebPAnimDecoderHasMoreFrames(decoder.get())) {
        std::uint8_t* pixels = nullptr;
        int timestamp = 0;
        if (!WebPAnimDecoderGetNext(decoder.get(), &pixels, &timestamp) || timestamp < previousTimestamp) {
            return Err("A WebP frame could not be decoded.");
        }
        auto delay = timestamp - previousTimestamp;
        previousTimestamp = timestamp;
        adjustedTimestamp += delay > 0 ? delay : 100;
        auto start = animation.pixels.size();
        animation.pixels.resize(start + std::size_t(outWidth) * outHeight * 4);
        if (side) {
            std::vector<Pixel> canvas(std::size_t(width) * height);
            std::memcpy(canvas.data(), pixels, canvas.size() * sizeof(Pixel));
            fitFrame(canvas, width, height, side, animation.pixels.data() + start);
        } else {
            std::memcpy(animation.pixels.data() + start, pixels, std::size_t(width) * height * 4);
        }
        animation.frameEnds.push_back(adjustedTimestamp);
    }
    if (animation.frameEnds.size() != count) return Err("webp is missing frames");
    return Ok(std::move(animation));
}

static Result<Animation> decodePng(std::span<const std::uint8_t> bytes, int side) {
    int width = 0, height = 0, channels = 0;
    if (bytes.size() > maxFileSize || !stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels)) {
        return Err("png is damaged");
    }
    if (width <= 0 || height <= 0 || width > maxDimension || height > maxDimension) {
        return Err("png is too big");
    }
    std::unique_ptr<unsigned char, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 4), stbi_image_free);
    if (!pixels) return Err("png is damaged");
    auto outputWidth = side ? side : width;
    auto outputHeight = side ? side : height;
    Animation animation{outputWidth, outputHeight, Bytes(std::size_t(outputWidth) * outputHeight * 4), {100}};
    if (side) {
        std::vector<Pixel> canvas(std::size_t(width) * height);
        std::memcpy(canvas.data(), pixels.get(), canvas.size() * sizeof(Pixel));
        fitFrame(canvas, width, height, side, animation.pixels.data());
    } else {
        std::memcpy(animation.pixels.data(), pixels.get(), animation.pixels.size());
    }
    return Ok(std::move(animation));
}

Result<Animation> decodeAnimation(std::span<const std::uint8_t> bytes, int side, bool allowSingleFrame) {
    if (bytes.size() >= pngSignature.size() && std::ranges::equal(pngSignature, bytes.first(pngSignature.size()))) {
        if (!allowSingleFrame) return Err("png's are only allowed inside of GDI's");
        return decodePng(bytes, side);
    }
    if (bytes.size() >= 12 && std::memcmp(bytes.data(), "RIFF", 4) == 0 &&
        std::memcmp(bytes.data() + 8, "WEBP", 4) == 0) return decodeWebP(bytes, side, allowSingleFrame);
    return decodeGif(bytes, side);
}

EmbeddedGif readEmbeddedGif(const std::filesystem::path& png) {
    std::ifstream input(png, std::ios::binary);
    std::array<std::uint8_t, pngHeaderSize + 8> header{};
    if (!input.read(reinterpret_cast<char*>(header.data()), header.size()) ||
        !std::ranges::equal(pngSignature, std::span(header).first(pngSignature.size())) ||
        (!std::ranges::equal(gifChunk, std::span(header).last(gifChunk.size())) &&
         !std::ranges::equal(atlasChunk, std::span(header).last(atlasChunk.size())))) {
        return {};
    }

    auto size = readBigEndian(header.data() + pngHeaderSize);
    if (size < 6 || size > maxFileSize) return {};
    Bytes gif(size);
    std::array<std::uint8_t, 4> crc{};
    if (!input.read(reinterpret_cast<char*>(gif.data()), gif.size()) ||
        !input.read(reinterpret_cast<char*>(crc.data()), crc.size()) ||
        chunkCrc(gif, std::span(header).last(4)) != readBigEndian(crc.data())) {
        return {};
    }
    return {std::move(gif), std::ranges::equal(atlasChunk, std::span(header).last(4))};
}

Result<Bytes> makeIconPng(const Animation& source, int side, std::span<const std::uint8_t> gif, bool layered) {
    auto atlasWidth = layered ? source.width : side + atlasPadding;
    auto atlasHeight = layered ? source.height : side + atlasPadding;
    Bytes atlas(atlasWidth * atlasHeight * 4);
    auto first = source.frame(0);
    if (layered) std::ranges::copy(first, atlas.begin());
    else for (int y = 0; y < side; ++y) {
        auto sourceY = ((2 * y + 1) * source.height) / (2 * side);
        for (int x = 0; x < side; ++x) {
            auto sourceX = ((2 * x + 1) * source.width) / (2 * side);
            auto pixel = first.subspan((sourceY * source.width + sourceX) * 4, 4);
            std::ranges::copy(pixel, atlas.begin() + (y * atlasWidth + x) * 4);
        }
    }

    int pngSize = 0;
    std::unique_ptr<unsigned char, decltype(&std::free)> png(
        stbi_write_png_to_mem(atlas.data(), atlasWidth * 4, atlasWidth, atlasHeight, 4, &pngSize), std::free
    );
    if (!png || pngSize <= pngHeaderSize) return Err("icon png encoding failed");
    if (gif.empty()) return Ok(Bytes(png.get(), png.get() + pngSize));

    Bytes output;
    output.reserve(pngSize + gif.size() + 12);
    output.insert(output.end(), png.get(), png.get() + pngHeaderSize);
    writeBigEndian(output, static_cast<std::uint32_t>(gif.size()));
    auto& type = layered ? atlasChunk : gifChunk;
    output.insert(output.end(), type.begin(), type.end());
    output.insert(output.end(), gif.begin(), gif.end());
    writeBigEndian(output, chunkCrc(gif, type));
    output.insert(output.end(), png.get() + pngHeaderSize, png.get() + pngSize);
    return Ok(std::move(output));
}

}
