#include "Gif.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/GJGarageLayer.hpp>
#include <Geode/cocos/platform/CCGL.h>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/FLAlertLayer.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>
#include <hiimjustin000.more_icons/include/MoreIcons.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <unordered_map>

using namespace geode::prelude;

namespace animated_icons {
namespace {

namespace fs = std::filesystem;

constexpr std::array modes{
    IconType::Cube, IconType::Ship, IconType::Ball, IconType::Ufo,
    IconType::Wave, IconType::Swing, IconType::Jetpack
};

struct Quality {
    const char* suffix;
    int scale;
    TextureQuality value;
};

constexpr std::array qualities{
    Quality{"", 1, kTextureQualityLow},
    Quality{"-hd", 2, kTextureQualityMedium},
    Quality{"-uhd", 4, kTextureQualityHigh}
};

struct ImportedIcon {
    std::string name;
    fs::path directory;
};

std::string filenameFor(const fs::path& source) {
    auto name = string::pathToString(source.stem());
    std::string result;
    for (auto ch : name) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == ' ') {
            result += ch;
        } else if (!result.empty() && result.back() != ' ') {
            result += ' ';
        }
        if (result.size() == 48) break;
    }
    auto first = result.find_first_not_of(' ');
    if (first == std::string::npos) return "Animated GIF";
    result = result.substr(first, result.find_last_not_of(' ') - first + 1);
    if (result.ends_with("-hd") || result.ends_with("-uhd")) result += " GIF";
    return result;
}

std::string makePlist(IconType mode, int side) {
    auto frames = std::string();
    auto addFrame = [&](std::string_view suffix, int x, int y, int size) {
        frames += fmt::format(
            "<key>gif{}_001.png</key><dict>"
            "<key>x</key><integer>{}</integer><key>y</key><integer>{}</integer>"
            "<key>width</key><integer>{}</integer><key>height</key><integer>{}</integer>"
            "<key>originalWidth</key><integer>{}</integer><key>originalHeight</key><integer>{}</integer>"
            "</dict>\n",
            suffix, x, y, size, size, side, side
        );
    };
    addFrame("_extra", 0, 0, side);
    for (auto suffix : {"", "_2", "_glow"}) addFrame(suffix, side + 1, side + 1, 1);
    if (mode == IconType::Ufo) addFrame("_3", side + 1, side + 1, 1);
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<plist version=\"1.0\"><dict><key>frames</key><dict>\n" + frames +
           "</dict><key>metadata</key><dict><key>format</key><integer>0</integer></dict>"
           "</dict></plist>\n";
}

struct ImportFiles {
    std::vector<fs::path> temporary;
    std::vector<fs::path> installed;
    bool committed = false;

    ~ImportFiles() {
        std::error_code error;
        for (auto& path : temporary) fs::remove(path, error);
        if (!committed) {
            for (auto& path : installed) fs::remove(path, error);
        }
    }

    bool write(const fs::path& destination, std::span<const char> bytes) {
        auto temp = destination;
        temp += ".animated-icons-pending";
        temporary.push_back(temp);
        std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
        stream.write(bytes.data(), bytes.size());
        stream.close();
        return static_cast<bool>(stream);
    }

    bool commit() {
        std::error_code error;
        for (auto& temp : temporary) {
            auto destination = temp;
            destination.replace_extension();
            if (fs::exists(destination, error) || error) return false;
            fs::rename(temp, destination, error);
            if (error) return false;
            installed.push_back(std::move(destination));
        }
        committed = true;
        return true;
    }
};

Result<ImportedIcon> importGif(const fs::path& source, fs::path directory, IconType mode) {
    GEODE_UNWRAP_INTO(auto gif, readGif(source));
    GEODE_UNWRAP_INTO(auto animation, decodeGif(gif, iconSize * qualities.back().scale));

    std::error_code error;
    fs::create_directories(directory, error);
    if (error) return Err("The More Icons folder could not be created.");

    auto base = filenameFor(source);
    auto name = base;
    for (int number = 2;; ++number) {
        bool taken = false;
        for (auto& quality : qualities) {
            for (auto extension : {".png", ".plist"}) {
                if (fs::exists(directory / (name + quality.suffix + extension), error)) taken = true;
                if (error) return Err("The More Icons folder could not be read.");
            }
        }
        if (!taken) break;
        name = fmt::format("{} ({})", base, number);
    }

    ImportFiles files;
    for (auto& quality : qualities) {
        GEODE_UNWRAP_INTO(auto png, makeIconPng(animation, iconSize * quality.scale, gif));
        if (!files.write(directory / (name + quality.suffix + ".png"), {
            reinterpret_cast<const char*>(png.data()), png.size()
        })) return Err("The icon texture could not be saved.");
    }
    for (auto& quality : qualities) {
        auto plist = makePlist(mode, iconSize * quality.scale);
        if (!files.write(directory / (name + quality.suffix + ".plist"), plist)) {
            return Err("The icon spritesheet could not be saved.");
        }
    }
    if (!files.commit()) return Err("The icon could not be installed into More Icons.");
    return Ok(ImportedIcon{std::move(name), std::move(directory)});
}

bool importing = false;

void notifyError(const std::string& message) {
    FLAlertLayer::create("GIF Import", message, "OK")->show();
}

void finishImport(const ImportedIcon& icon, IconType mode, CCNode* tile) {
    auto scale = CCDirector::sharedDirector()->getContentScaleFactor();
    auto& quality = qualities[scale >= 4.f ? 2 : scale >= 2.f ? 1 : 0];
    auto stem = icon.directory / (icon.name + quality.suffix);
    auto texture = stem;
    texture += ".png";
    auto sheet = stem;
    sheet += ".plist";
    auto info = more_icons::addIcon(icon.name, icon.name, mode, std::move(texture), std::move(sheet), quality.value);
    if (!info) {
        notifyError("the GIF was saved, but the game must be relaunched in order to recognize it (sorry)");
        return;
    }

    if (tile) {
        if (auto custom = typeinfo_cast<CCMenuItemSpriteExtra*>(tile->getChildByID("custom-button"))) {
            auto label = CCLabelBMFont::create(fmt::format("Custom: {}", more_icons::getIconCount(mode)).c_str(), "goldFont.fnt");
            label->limitLabelWidth(65.f, 0.4f, 0.f);
            custom->setNormalImage(label);
            custom->updateSprite();
        }
    }

    if (auto scene = CCDirector::sharedDirector()->getRunningScene()) {
        if (auto garage = scene->getChildByType<GJGarageLayer>(0); garage && garage->m_iconType == mode) {
            auto icons = more_icons::getIcons(mode);
            auto vanillaPages = (GameManager::sharedState()->countForType(mode) + 35) / 36;
            auto page = vanillaPages + static_cast<int>((info - icons->data()) / 36);
            garage->setupPage(page, mode);
        }
    }

    Notification::create("GIF imported", NotificationIcon::Success)->show();
}

void pickGif(IconType mode, CCNode* tile) {
    if (importing) return;
    importing = true;
    file::FilePickOptions options;
    options.filters.push_back({"GIF images", {"*.gif"}});
    async::spawn(file::pick(file::PickMode::OpenFile, std::move(options)),
        [mode, tile = WeakRef(tile)](file::PickResult picked) mutable {
            if (picked.isErr()) {
                importing = false;
                notifyError(picked.unwrapErr());
                return;
            }
            auto path = std::move(picked).unwrap();
            if (!path) {
                importing = false;
                return;
            }
            auto mod = Loader::get()->getLoadedMod("hiimjustin000.more_icons");
            auto directory = mod->getConfigDir() / more_icons::saveKey(mode);
            async::runtime().spawnBlocking<void>([
                source = std::move(*path), directory = std::move(directory), mode,
                tile = std::move(tile)
            ] mutable {
                auto imported = importGif(source, std::move(directory), mode);
                queueInMainThread([mode, result = std::move(imported), tile = std::move(tile)] {
                    importing = false;
                    if (result.isErr()) notifyError(result.unwrapErr());
                    else finishImport(result.unwrap(), mode, tile.lock());
                });
            });
        }
    );
}

void addImportButtons(CCNode* popup) {
    auto grid = popup->getChildByIDRecursive("gamemodes-node");
    if (!grid || !grid->getChildren()) return;
    for (auto tile : CCArrayExt<CCNode*>(grid->getChildren())) {
        auto add = typeinfo_cast<CCMenuItemSpriteExtra*>(tile->getChildByID("add-button"));
        auto folder = typeinfo_cast<CCMenuItemSpriteExtra*>(tile->getChildByID("folder-button"));
        if (!add || !folder || tile->getChildByID("import-gif"_spr)) continue;
        auto mode = static_cast<IconType>(add->getTag());
        if (std::ranges::find(modes, mode) == modes.end()) continue;

        auto sprite = ButtonSprite::create("GIF", "goldFont.fnt", "GJ_button_05.png", 0.8f);
        sprite->setScale(0.46f);
        auto button = CCMenuItemExt::createSpriteExtra(sprite, [mode, tile](auto*) {
            pickGif(mode, tile);
        });
        button->setID("import-gif"_spr);
        button->setPosition({38.f, 15.f});
        tile->addChild(button);

        add->m_baseScale = 0.46f;
        add->getNormalImage()->setScale(0.46f);
        add->updateSprite();
        add->setPositionX(14.f);
        folder->m_baseScale = 0.36f;
        folder->getNormalImage()->setScale(0.36f);
        folder->updateSprite();
        folder->setPositionX(59.f);
    }
}

constexpr std::size_t playbackBudget = 64 * 1024 * 1024;

struct Playback {
    CCTexture2D* texture = nullptr;
    GLuint glName = 0;
    std::size_t seen = 0;
    std::optional<Animation> animation;
    std::size_t requiredBytes = 0;
    bool checked = false;
    double elapsed = 0;
    std::optional<std::size_t> shownFrame;
};

struct PlaybackCache {
    std::unordered_map<std::string, Playback> entries;
    std::size_t generation = 0;
    std::size_t residentBytes = 0;
    bool decoding = false;
    float untilScan = 0;

    void refresh(CCTextureCache* cache) {
        ++generation;
        const IconInfo* next = nullptr;
        for (auto mode : modes) {
            auto icons = more_icons::getIcons(mode);
            if (!icons) continue;
            for (auto& info : *icons) {
                if (info.isVanilla() || info.isZipped()) continue;
                auto side = iconSize * qualities[info.getQuality() == kTextureQualityHigh ? 2 :
                    info.getQuality() == kTextureQualityMedium ? 1 : 0].scale;
                auto key = info.getTextureString();
                auto texture = cache->textureForKey(key.c_str());
                if (!texture || texture->getPixelsWide() != side + atlasPadding ||
                    texture->getPixelsHigh() != side + atlasPadding) continue;
                auto& entry = entries[key];
                if (entry.texture != texture || entry.glName != texture->getName()) {
                    if (entry.animation) residentBytes -= entry.requiredBytes;
                    entry = Playback{.texture = texture, .glName = texture->getName()};
                }
                entry.seen = generation;
                if (!next && !entry.checked && entry.requiredBytes <= playbackBudget - residentBytes) next = &info;
            }
        }

        std::erase_if(entries, [&](const auto& item) {
            if (item.second.seen == generation) return false;
            if (item.second.animation) residentBytes -= item.second.requiredBytes;
            return true;
        });
        if (!next || decoding) return;

        auto key = next->getTextureString();
        auto& entry = entries.at(key);
        auto glName = entry.glName;
        auto side = static_cast<int>(entry.texture->getPixelsWide()) - atlasPadding;
        decoding = true;
        async::runtime().spawnBlocking<void>([this, key = std::move(key), path = next->getTexture(), glName, side] mutable {
            auto gif = readEmbeddedGif(path);
            auto animation = gif.empty() ? std::optional<Animation>() : std::move(decodeGif(gif, side)).ok();
            queueInMainThread([this, key = std::move(key), glName, animation = std::move(animation)] mutable {
                decoding = false;
                untilScan = 0;
                auto it = entries.find(key);
                if (it == entries.end() || it->second.glName != glName) return;
                auto& entry = it->second;
                if (animation) {
                    entry.requiredBytes = animation->pixels.capacity();
                    if (entry.requiredBytes > playbackBudget - residentBytes) return;
                    residentBytes += entry.requiredBytes;
                    entry.animation = std::move(animation);
                }
                entry.checked = true;
            });
        });
    }

    void update(float dt) {
        auto cache = CCTextureCache::sharedTextureCache();
        untilScan -= dt;
        if (untilScan <= 0.f) {
            untilScan = 0.25f;
            refresh(cache);
        }

        GLint previousBinding = 0;
        bool bound = false;
        for (auto& [key, entry] : entries) {
            if (!entry.animation) continue;
            auto texture = cache->textureForKey(key.c_str());
            if (texture != entry.texture || texture->getName() != entry.glName) continue;

            auto& animation = *entry.animation;
            entry.elapsed = std::fmod(entry.elapsed + 1000.0 * dt, animation.frameEnds.back());
            auto next = static_cast<std::size_t>(std::ranges::upper_bound(animation.frameEnds, entry.elapsed) -
                animation.frameEnds.begin());
            if (next == entry.shownFrame) continue;

            if (!bound) {
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousBinding);
                bound = true;
            }
            glBindTexture(GL_TEXTURE_2D, entry.glName);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, animation.side, animation.side,
                GL_RGBA, GL_UNSIGNED_BYTE, animation.frame(next).data());
            entry.shownFrame = next;
        }
        if (bound) glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousBinding));
    }
};

}
}

class $modify(AnimatedIconPopup, FLAlertLayer) {
    void onEnter() {
        if (getID() == "MoreIconsPopup") animated_icons::addImportButtons(this);
        FLAlertLayer::onEnter();
    }
};

class $modify(AnimatedIconScheduler, CCScheduler) {
    void update(float dt) {
        CCScheduler::update(dt);
        static animated_icons::PlaybackCache playback;
        playback.update(dt);
    }
};
