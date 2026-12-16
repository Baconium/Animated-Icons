#include "Gdi.hpp"
#include <matjson.hpp>
#include <fmt/format.h>
#include <miniz.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <unordered_map>

using namespace geode;
namespace animated_icons {
namespace {
constexpr std::size_t maxArchive = 16 * 1024 * 1024;
constexpr std::size_t maxImage = 8 * 1024 * 1024;
constexpr std::size_t maxPlist = 1024 * 1024;
constexpr std::size_t maxManifest = 64 * 1024;

bool safeName(std::string_view name) {
    if (name.empty() || name == "." || name == ".." || name.size() > 255) return false;
    return name.find_first_of("/\\:") == std::string_view::npos && name.find('\0') == std::string_view::npos;
}

struct Archive {
    mz_zip_archive zip{};
    bool open = false;
    ~Archive() { if (open) mz_zip_reader_end(&zip); }
};
}

Result<GdiContents> readGdi(const std::filesystem::path& path, std::string_view expectedGamemode) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return Err("The GDI file could not be opened.");
    auto size = input.tellg();
    if (size <= 0 || size > static_cast<std::streamoff>(maxArchive)) return Err("GDI file must not be more than 16mb");
    Bytes bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) return Err("GDI file couldn't be read");

    Archive archive;
    if (!mz_zip_reader_init_mem(&archive.zip, bytes.data(), bytes.size(), 0)) return Err("GDI file isn't a valid zip archive");
    archive.open = true;
    auto count = mz_zip_reader_get_num_files(&archive.zip);
    if (count == 0 || count > 64) return Err("GDI archive must contain at least 1 entry");
    std::unordered_map<std::string, mz_uint> entries;
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&archive.zip, i, &stat)) return Err("at least one GDI archive entry couldn't be read");
        auto length = mz_zip_reader_get_filename(&archive.zip, i, nullptr, 0);
        if (length == 0 || length > 256) return Err("at least one GDI archive entry has an invalid filename");
        std::string name(length, '\0');
        if (mz_zip_reader_get_filename(&archive.zip, i, name.data(), length) != length) return Err("at least one GDI archive entry has an invalid filename");
        name.pop_back();
        if (!safeName(name) || stat.m_is_directory || !stat.m_is_supported ||
            !entries.emplace(std::move(name), i).second) {
            return Err("at least one GDI archive entry is invalid");
        }
    }
    auto extract = [&](std::string_view name, std::size_t limit) -> Result<Bytes> {
        auto it = entries.find(std::string(name));
        if (it == entries.end()) return Err(fmt::format("{} is missing!", name));
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&archive.zip, it->second, &stat) || !stat.m_uncomp_size || stat.m_uncomp_size > limit)
            return Err(fmt::format("{} is too big, make smaller pls", name));
        Bytes output(static_cast<std::size_t>(stat.m_uncomp_size));
        if (!mz_zip_reader_extract_to_mem(&archive.zip, it->second, output.data(), output.size(), 0))
            return Err(fmt::format("{} couldn't be extracted", name));
        return Ok(std::move(output));
    };
    GEODE_UNWRAP_INTO(auto manifestBytes, extract("manifest.json", maxManifest));
    auto parsed = matjson::parse(std::string_view(reinterpret_cast<const char*>(manifestBytes.data()), manifestBytes.size()));
    if (parsed.isErr()) return Err("The GDI manifest is not valid JSON.");
    auto manifest = std::move(parsed).unwrap();
    if (!manifest.isObject()) return Err("The GDI manifest must be a JSON object.");
    auto version = manifest["gdi-version"].asInt();
    if ((!manifest["gdi-version"].isExactlyInt() && !manifest["gdi-version"].isExactlyUInt()) || version.isErr() || version.unwrap() != 1) return Err("The GDI format version must be 1.");
    auto field = [&](const char* key) -> Result<std::string> {
        auto text = manifest[key].asString();
        if (text.isErr() || text.unwrap().empty()) return Err(fmt::format("{} is either missing or invalid", key));
        return Ok(std::move(text).unwrap());
    };
    GEODE_UNWRAP_INTO(auto name, field("name"));
    GEODE_UNWRAP_INTO(auto gamemode, field("gamemode"));
    GEODE_UNWRAP_INTO(auto colors, field("colors"));
    GEODE_UNWRAP_INTO(auto imageName, field("image"));
    GEODE_UNWRAP_INTO(auto quality, field("quality"));
    if (name.size() > 128) return Err("icon name is too long");
    if (gamemode != "none" && gamemode != expectedGamemode) {
        return Err(fmt::format("this is a {}!", gamemode));
    }
    if (colors != "gd" && colors != "original") return Err("GDI colors field must be gd or original");
    if (quality != "uhd") return Err("Animated Icons requires the icon to be uhd at the moment, sorry");
    if (!safeName(imageName) || (!imageName.ends_with(".gif") && !imageName.ends_with(".webp") && !imageName.ends_with(".png")))
        return Err("the icon must be a png, gif, or webp");
    GEODE_UNWRAP_INTO(auto image, extract(imageName, maxImage));
    bool gif = image.size() >= 6 && (std::memcmp(image.data(), "GIF87a", 6) == 0 || std::memcmp(image.data(), "GIF89a", 6) == 0);
    bool webp = image.size() >= 12 && std::memcmp(image.data(), "RIFF", 4) == 0 && std::memcmp(image.data()+8, "WEBP", 4) == 0;
    constexpr std::array<unsigned char, 8> pngSignature{137, 80, 78, 71, 13, 10, 26, 10};
    bool png = image.size() >= pngSignature.size() && std::equal(pngSignature.begin(), pngSignature.end(), image.begin());
    if (!(gif && imageName.ends_with(".gif")) && !(webp && imageName.ends_with(".webp")) && !(png && imageName.ends_with(".png")))
        return Err("GDI image is invalid");
    std::optional<std::string> plist;
    if (colors == "gd" || manifest.contains("plist")) {
        GEODE_UNWRAP_INTO(auto plistName, field("plist"));
        if (!safeName(plistName) || !plistName.ends_with(".plist")) return Err("the plist must be a plist");
        GEODE_UNWRAP_INTO(auto plistBytes, extract(plistName, maxPlist));
        plist.emplace(reinterpret_cast<const char*>(plistBytes.data()), plistBytes.size());
    }
    return Ok(GdiContents{std::move(name),std::move(image),std::move(plist)});
}
}
