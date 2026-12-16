#include "Gif.hpp"
#include "EditorImport.hpp"

#include <Geode/Geode.hpp>
#include <Geode/cocos/platform/CCGL.h>
#include <Geode/modify/CCScheduler.hpp>
#include <Geode/modify/FLAlertLayer.hpp>
#include <Geode/utils/async.hpp>
#include <hiimjustin000.more_icons/MoreIcons.hpp>
#include <asp/fs/std.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

using namespace geode::prelude;

namespace animated_icons {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t playbackBudget = 64 * 1024 * 1024;

struct Playback {
    Ref<CCTexture2D> texture;
    GLuint glName = 0;
    std::size_t seen = 0;
    std::optional<Animation> animation;
    std::size_t requiredBytes = 0;
    bool checked = false;
    std::optional<std::size_t> shownFrame;
};

struct PlaybackCache {
    std::unordered_map<std::string, Playback> entries;
    std::unordered_map<std::string, double> animationStarts;
    double clock = 0;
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
                auto key = info.getTexture().string();
                auto texture = cache->textureForKey(key.c_str());
                if (!texture) continue;
                auto& entry = entries[key];
                if (entry.texture.data() != texture || entry.glName != texture->getName()) {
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

        auto key = next->getTexture().string();
        auto& entry = entries.at(key);
        auto glName = entry.glName;
        auto side = static_cast<int>(entry.texture->getPixelsWide()) - atlasPadding;
        decoding = true;
        async::runtime().spawnBlocking<void>([this, key = std::move(key), path = next->getTexture(), glName, side] mutable {
            auto stdPath = path.toStdPath();
            auto gif = stdPath.isOk() ? readEmbeddedGif(stdPath.unwrap()) : EmbeddedGif{};
            auto legacySize = side == iconSize || side == iconSize * 2 || side == iconSize * 4;
            auto animation = gif.bytes.empty() || (!gif.atlas && !legacySize) ? std::optional<Animation>() :
                std::move(decodeAnimation(gif.bytes, gif.atlas ? 0 : side, true)).ok();
            queueInMainThread([this, key = std::move(key), glName, animation = std::move(animation)] mutable {
                decoding = false;
                untilScan = 0;
                auto it = entries.find(key);
                if (it == entries.end() || it->second.glName != glName) return;
                auto& entry = it->second;
                if (animation && (animation->width > entry.texture->getPixelsWide() ||
                    animation->height > entry.texture->getPixelsHigh())) animation.reset();
                if (animation) {
                    entry.requiredBytes = animation->pixels.capacity();
                    if (entry.requiredBytes > playbackBudget - residentBytes) return;
                    residentBytes += entry.requiredBytes;
                    animationStarts.try_emplace(key, clock);
                    entry.animation = std::move(animation);
                }
                entry.checked = true;
            });
        });
    }

    void update(float dt) {
        auto cache = CCTextureCache::sharedTextureCache();
        clock += std::max(0.f, dt) * 1000.0;
        untilScan -= dt;
        if (untilScan <= 0.f) {
            untilScan = 0.25f;
            refresh(cache);
        }

        GLint previousBinding = 0;
        GLint previousAlignment = 0;
        bool bound = false;
        Bytes premultiplied;
        for (auto& [key, entry] : entries) {
            if (!entry.animation) continue;
            auto texture = cache->textureForKey(key.c_str());
            if (texture != entry.texture.data() || texture->getName() != entry.glName) continue;

            auto& animation = *entry.animation;
            auto elapsed = std::fmod(clock - animationStarts.at(key), animation.frameEnds.back());
            auto next = static_cast<std::size_t>(std::ranges::upper_bound(animation.frameEnds, elapsed) -
                animation.frameEnds.begin());
            if (next == entry.shownFrame) continue;

            if (!bound) {
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousBinding);
                glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousAlignment);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                bound = true;
            }
            auto pixels = animation.frame(next);
            if (texture->hasPremultipliedAlpha()) {
                premultiplied.assign(pixels.begin(), pixels.end());
                for (std::size_t i = 0; i < premultiplied.size(); i += 4) {
                    auto alpha = premultiplied[i + 3];
                    for (int channel = 0; channel < 3; ++channel) {
                        premultiplied[i + channel] = (premultiplied[i + channel] * alpha + 127) / 255;
                    }
                }
                pixels = premultiplied;
            }
            glBindTexture(GL_TEXTURE_2D, entry.glName);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, animation.width, animation.height,
                GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            entry.shownFrame = next;
        }
        if (bound) {
            glPixelStorei(GL_UNPACK_ALIGNMENT, previousAlignment);
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousBinding));
        }
    }
};

}
}

class $modify(AnimatedIconPopup, FLAlertLayer) {
    void onEnter() {
        FLAlertLayer::onEnter();
        animated_icons::onEditorPopup(this);
    }
};

class $modify(AnimatedIconScheduler, CCScheduler) {
    void update(float dt) {
        CCScheduler::update(dt);
        static animated_icons::PlaybackCache playback;
        playback.update(dt);
        animated_icons::updateEditorAnimation(dt);
    }
};
