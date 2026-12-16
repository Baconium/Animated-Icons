#include "EditorImport.hpp"
#include "EditorAtlas.hpp"
#include "Atlas.hpp"
#include "Gdi.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/cocos/platform/CCGL.h>
#include <Geode/loader/Priority.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>
#include <hiimjustin000.more_icons/MoreIcons.hpp>
#include <asp/fs/std.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_map>
#include <utility>

using namespace geode::prelude;

namespace animated_icons {
namespace {

namespace fs = std::filesystem;
using IconFiles = std::array<EditorIconFiles, 3>;
constexpr std::array<std::string_view, 3> qualitySuffixes{"-uhd", "-hd", ""};

void reportError(std::string message) {
    log::error("Animation import: {}", message);
    FLAlertLayer::create("Animated Icons", message, "OK")->show();
}

struct TemporaryFiles {
    asp::fs::Path directory;

    explicit TemporaryFiles(asp::fs::Path path) : directory(std::move(path)) {}
    ~TemporaryFiles() {
        auto path = directory.toStdPath();
        if (path.isOk()) {
            std::error_code error;
            fs::remove(path.unwrap() / "icon.png", error);
            fs::remove(path.unwrap() / "icon.plist", error);
            fs::remove(path.unwrap(), error);
        }
    }
};

struct EditorSelection {
    asp::fs::Path png;
    asp::fs::Path plist;
    std::shared_ptr<const Animation> animation;
    std::shared_ptr<TemporaryFiles> temporary;
    bool waitingForPlist = false;
};

struct NativeButton {
    CCObject* target;
    SEL_MenuHandler callback;

    explicit NativeButton(CCMenuItemSpriteExtra* item) : target(item->m_pListener), callback(item->m_pfnSelector) {}

    void invoke(CCObject* sender) const {
        (target->*callback)(sender);
    }
};

struct EditorDraft {
    WeakRef<FLAlertLayer> popup;
    IconType mode;
    NativeButton originalPng;
    NativeButton originalPlist;
    asp::fs::Path image;
    asp::fs::Path plist;
    std::shared_ptr<const Animation> animation;
    Ref<CCTexture2D> texture;
    bool canReplacePlist = false;
    bool busy = false;
    float timeMs = 0;
    std::size_t frame = 0;
};

struct SaveSession {
    WeakRef<FLAlertLayer> popup;
    asp::fs::Path directory;
    std::shared_ptr<const IconFiles> files;
};

std::weak_ptr<EditorDraft> activeDraft;
thread_local std::optional<SaveSession> activeSave;
thread_local SaveSession* openingSave = nullptr;
bool interopReady = false;

CCMenuItemSpriteExtra* editorButton(CCNode* popup, std::string_view id) {
    auto menu = popup->getChildByIDRecursive("icon-button-menu");
    return menu ? typeinfo_cast<CCMenuItemSpriteExtra*>(menu->getChildByID(id)) : nullptr;
}

CCMenuItemSpriteExtra* confirmSaveButton(CCNode* popup) {
    auto menu = popup->getChildByIDRecursive("button-menu");
    return menu ? typeinfo_cast<CCMenuItemSpriteExtra*>(menu->getChildByID("save-button")) : nullptr;
}

IconType editorMode(CCNode* popup) {
    constexpr std::array<std::string_view, modes.size()> titles{
        "Icon Editor", "Ship Editor", "Ball Editor", "UFO Editor", "Wave Editor",
        "Robot Editor", "Spider Editor", "Swing Editor", "Jetpack Editor"
    };
    auto title = typeinfo_cast<Label*>(popup->getChildByIDRecursive("edit-icon-title"));
    if (!title) return static_cast<IconType>(-1);
    auto it = std::ranges::find(titles, title->getText().view());
    return it == titles.end() ? static_cast<IconType>(-1) : modes[it - titles.begin()];
}

using PieceList = std::vector<std::pair<std::string, CCSprite*>>;

PieceList editorPieces(CCNode* popup) {
    PieceList pieces;
    auto menu = popup->getChildByIDRecursive("piece-menu");
    if (!menu || !menu->getChildren()) return pieces;
    auto missing = CCSpriteFrameCache::sharedSpriteFrameCache()->spriteFrameByName("GJ_deleteIcon_001.png");
    for (auto node : CCArrayExt<CCNode*>(menu->getChildren())) {
        auto button = typeinfo_cast<CCMenuItemSpriteExtra*>(node);
        if (!button || !button->getID().view().starts_with("piece_")) continue;
        auto sprite = typeinfo_cast<CCSprite*>(button->getNormalImage());
        if (!sprite || !sprite->getTexture() ||
            (missing && sprite->isFrameDisplayed(missing))) continue;
        pieces.emplace_back(button->getID().view().substr(5), sprite);
    }
    return pieces;
}

std::string lowerExtension(asp::fs::PathView path) {
    auto ext = path.extension().value_or(std::string_view{});
    std::string result(ext);
    std::ranges::transform(result, result.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

bool needsPreparation(asp::fs::PathView path) {
    auto ext = lowerExtension(path);
    return ext == "gif" || ext == "webp" || ext == "gdi";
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
    if (mode == IconType::Robot || mode == IconType::Spider) {
        addFrame("_01_extra", 0, 0, side);
        for (int part = 1; part <= 4; ++part) {
            for (auto layer : {"", "_2", "_glow"}) {
                addFrame(fmt::format("_{:02}{}", part, layer), side + 1, side + 1, 1);
            }
        }
    } else {
        addFrame("_extra", 0, 0, side);
        for (auto suffix : {"", "_2", "_glow"}) addFrame(suffix, side + 1, side + 1, 1);
        if (mode == IconType::Ufo) addFrame("_3", side + 1, side + 1, 1);
    }
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<plist version=\"1.0\"><dict><key>frames</key><dict>\n" + frames +
           "</dict><key>metadata</key><dict><key>format</key><integer>0</integer></dict>"
           "</dict></plist>\n";
}

std::string_view gamemodeName(IconType mode) {
    switch (mode) {
        case IconType::Cube: return "cube";
        case IconType::Ship: return "ship";
        case IconType::Ball: return "ball";
        case IconType::Ufo: return "ufo";
        case IconType::Wave: return "wave";
        case IconType::Robot: return "robot";
        case IconType::Spider: return "spider";
        case IconType::Swing: return "swing";
        case IconType::Jetpack: return "jetpack";
        default: return {};
    }
}


Result<EditorSelection> prepareSelection(const asp::fs::Path& selected, const asp::fs::Path& plistPath,
    IconType mode, int divisor, asp::fs::Path directory) {
    GEODE_UNWRAP_INTO(auto path, selected.toStdPath().mapErr([](auto error) { return error.toString(); }));
    Bytes image;
    std::optional<std::string> plist;
    bool archive = lowerExtension(selected) == "gdi";
    if (archive) {
        GEODE_UNWRAP_INTO(auto package, readGdi(path, gamemodeName(mode)));
        image = std::move(package.image);
        plist = std::move(package.plist);
    }
    else {
        GEODE_UNWRAP_INTO(image, readAnimation(path));
        if (!plistPath.empty()) {
            GEODE_UNWRAP_INTO(auto selectedPlist, plistPath.toStdPath().mapErr([](auto error) {
                return error.toString();
            }));
            std::error_code error;
            auto size = fs::file_size(selectedPlist, error);
            if (error || size == 0 || size > 1024 * 1024) {
                return Err("The selected plist could not be read or exceeds 1 MiB.");
            }
            GEODE_UNWRAP_INTO(plist, file::readString(plistPath).mapErr([](auto error) {
                return fmt::format("The selected plist could not be read. {}", error);
            }));
        }
    }

    Animation animation;
    if (plist) {
        GEODE_UNWRAP_INTO(auto source, decodeAnimation(image, 0, archive));
        GEODE_UNWRAP_INTO(auto atlas, scaleAtlas(source, *plist, divisor));
        animation = std::move(atlas.animation);
        plist = std::move(atlas.plist);
    }
    else {
        auto side = iconSize * 4 / divisor;
        GEODE_UNWRAP_INTO(auto source, decodeAnimation(image, side, archive));
        auto size = side + atlasPadding;
        animation = Animation{size, size, Bytes(std::size_t(size) * size * 4 * source.frameEnds.size()),
            std::move(source.frameEnds)};
        for (std::size_t i = 0; i < animation.frameEnds.size(); ++i) {
            auto* from = source.pixels.data() + i * std::size_t(side) * side * 4;
            auto* to = animation.pixels.data() + i * std::size_t(size) * size * 4;
            for (int y = 0; y < side; ++y) std::copy_n(from + y * side * 4, side * 4, to + y * size * 4);
        }
        plist = makePlist(mode, side);
    }

    GEODE_UNWRAP_INTO(auto png, makeIconPng(animation, 0, {}, true));
    auto temporary = std::make_shared<TemporaryFiles>(std::move(directory));
    GEODE_UNWRAP(file::createDirectoryAll(temporary->directory));
    auto pngPath = temporary->directory / "icon.png";
    auto outputPlist = temporary->directory / "icon.plist";
    GEODE_UNWRAP(file::writeBinary(pngPath, png).mapErr([](auto error) { return error.toString(); }));
    GEODE_UNWRAP(file::writeString(outputPlist, *plist).mapErr([](auto error) { return error.toString(); }));
    // Still images use More Icons' regular save path, even when packaged as GDI.
    std::shared_ptr<const Animation> playback;
    if (animation.frameEnds.size() > 1) playback = std::make_shared<Animation>(std::move(animation));
    return Ok(EditorSelection{std::move(pngPath), std::move(outputPlist),
        std::move(playback), std::move(temporary), !archive && plistPath.empty()});
}

struct PickHandoff {
    using Callback = geode::Function<void(file::PickResult)>;
    Callback after;
    file::PickResult result = Ok(std::nullopt);

    explicit PickHandoff(Callback callback) : after(std::move(callback)) {}
    PickHandoff(PickHandoff&& other)
        : after(std::exchange(other.after, nullptr)), result(std::move(other.result)) {}

    ~PickHandoff() {
        if (after) {
            queueInMainThread([callback = std::move(after), result = std::move(result)] mutable {
                callback(std::move(result));
            });
        }
    }
};

arc::Future<file::PickResult> resolvedPick(asp::fs::Path path, PickHandoff handoff) {
    co_return Ok(std::move(path));
}

arc::Future<file::PickResult> capturePick(arc::Future<file::PickResult> picker, PickHandoff handoff) {
    handoff.result = co_await picker;
    co_return Ok(std::nullopt);
}

struct EditorPick {
    std::optional<asp::fs::Path> stagedPath;
    bool imagePicker;
    PickHandoff::Callback after;
};

thread_local EditorPick* editorPick = nullptr;

arc::Future<file::PickResult> pickForEditor(file::PickMode mode, file::FilePickOptions options) {
    if (mode != file::PickMode::OpenFile || !editorPick) {
        return file::pick(mode, std::move(options));
    }

    auto request = std::exchange(editorPick, nullptr);
    if (request->stagedPath) {
        return resolvedPick(std::move(*request->stagedPath), PickHandoff(std::move(request->after)));
    }
    for (auto& filter : options.filters) {
        if (request->imagePicker && filter.files.contains("*.png")) {
            filter.description = "Icon images";
            filter.files.insert({"*.gif", "*.webp", "*.gdi"});
        }
        else if (!request->imagePicker && filter.files.contains("*.plist")) {
            filter.description = "Plist and GDI files";
            filter.files.insert("*.gdi");
        }
    }
    auto picker = file::pick(mode, std::move(options));
    return capturePick(std::move(picker), PickHandoff(std::move(request->after)));
}

bool invokePicker(const NativeButton& original, CCMenuItemSpriteExtra* button, EditorPick request) {
    auto previous = std::exchange(editorPick, &request);
    original.invoke(button);
    if (std::exchange(editorPick, previous)) {
        reportError("unable to connect to the More Icons file importer (I'm not sure how this error is even remotely possible to occur, congratulations on breaking shit ig)");
        return false;
    }
    return true;
}

bool replay(const NativeButton& original, CCMenuItemSpriteExtra* button, asp::fs::Path path,
    geode::Function<void()> after) {
    return invokePicker(original, button, {std::move(path), false,
        [after = std::move(after)](file::PickResult) mutable { after(); }});
}

void resetImportButtons(CCNode* popup) {
    for (auto id : {"png-button", "plist-button"}) {
        if (auto button = editorButton(popup, id)) {
            if (auto sprite = typeinfo_cast<ButtonSprite*>(button->getNormalImage())) {
                sprite->updateBGImage("GJ_button_05.png");
            }
        }
    }
}

void applySelection(const std::shared_ptr<EditorDraft>& draft, EditorSelection selection) {
    auto popup = draft->popup.lock();
    if (!popup || !popup->isRunning()) return;
    auto pngButton = editorButton(popup, "png-button");
    auto plistButton = editorButton(popup, "plist-button");
    if (!pngButton || !plistButton) {
        draft->busy = false;
        return;
    }

    auto pngPath = selection.png;
    std::vector<Ref<CCTexture2D>> prior;
    for (auto& [suffix, sprite] : editorPieces(popup)) prior.emplace_back(sprite->getTexture());
    bool started = replay(draft->originalPng, pngButton, std::move(pngPath),
        [draft, selection = std::move(selection), prior = std::move(prior)] mutable {
            auto popup = draft->popup.lock();
            if (!popup || !popup->isRunning()) return;
            auto button = editorButton(popup, "plist-button");
            if (!button) {
                draft->busy = false;
                return;
            }

            auto plistPath = selection.plist;
            bool started = replay(draft->originalPlist, button, std::move(plistPath),
                [draft, selection = std::move(selection), prior = std::move(prior)] {
                    auto popup = draft->popup.lock();
                    if (!popup || !popup->isRunning()) return;
                    draft->busy = false;
                    draft->canReplacePlist = false;
                    auto selectedImage = std::exchange(draft->image, {});
                    draft->plist.clear();
                    resetImportButtons(popup);

                    auto pieces = editorPieces(popup);
                    for (auto& [suffix, sprite] : pieces) {
                        auto texture = sprite->getTexture();
                        if (std::ranges::any_of(prior, [texture](auto& old) { return old.data() == texture; })) continue;
                        if (selection.animation &&
                            (texture->getPixelsWide() != selection.animation->width ||
                             texture->getPixelsHigh() != selection.animation->height)) continue;
                        draft->texture = selection.animation ? texture : nullptr;
                        draft->animation = selection.animation;
                        draft->timeMs = 0;
                        draft->frame = 0;
                        if (selection.waitingForPlist) {
                            draft->image = std::move(selectedImage);
                            draft->canReplacePlist = true;
                        }
                        break;
                    }
                });
            if (!started) draft->busy = false;
        });
    if (!started) draft->busy = false;
}

void stageSelection(const std::shared_ptr<EditorDraft>& draft, bool png, asp::fs::Path choice) {
    auto popup = draft->popup.lock();
    if (!popup || !popup->isRunning()) return;
    bool archive = lowerExtension(choice) == "gdi";
    if (!archive) {
        if (draft->canReplacePlist) {
            auto pieces = editorPieces(popup);
            if (std::ranges::none_of(pieces, [&](auto& piece) { return piece.second->getTexture() == draft->texture.data(); })) {
                draft->image.clear();
            }
            draft->canReplacePlist = false;
        }
        if (png) draft->image = std::move(choice);
        else draft->plist = std::move(choice);
    }
    const auto& image = archive ? choice : draft->image;
    bool needsStaging = needsPreparation(image);
    if (image.empty() || (!needsStaging && draft->plist.empty())) {
        auto button = editorButton(popup, png ? "png-button" : "plist-button");
        if (button) {
            if (auto sprite = typeinfo_cast<ButtonSprite*>(button->getNormalImage())) {
                sprite->updateBGImage("GJ_button_03.png");
            }
        }
        return;
    }

    draft->busy = true;
    if (!needsStaging) {
        applySelection(draft, EditorSelection{draft->image, draft->plist});
        return;
    }

    static unsigned nextImport = 0;
    auto directory = Mod::get()->getTempDir() / fmt::format("editor-import-{}", ++nextImport);
    auto scale = CCDirector::sharedDirector()->getContentScaleFactor();
    auto divisor = scale >= 4.f ? 1 : scale >= 2.f ? 2 : 4;
    auto plist = archive ? asp::fs::Path{} : draft->plist;
    async::runtime().spawnBlocking<void>([draft, image, plist = std::move(plist), directory, divisor, mode = draft->mode] {
        auto result = prepareSelection(image, plist, mode, divisor, directory);
        queueInMainThread([draft, result = std::move(result)] mutable {
            auto popup = draft->popup.lock();
            if (!popup || !popup->isRunning()) return;
            if (result.isErr()) {
                draft->busy = false;
                return reportError(result.unwrapErr());
            }
            applySelection(draft, std::move(result).unwrap());
        });
    });
}

void selectFile(const std::shared_ptr<EditorDraft>& draft, bool png, CCMenuItemSpriteExtra* button) {
    if (draft->busy) return;
    draft->busy = true;
    auto& original = png ? draft->originalPng : draft->originalPlist;
    bool started = invokePicker(original, button, {std::nullopt, png,
        [draft, png](file::PickResult result) {
            auto popup = draft->popup.lock();
            if (!popup || !popup->isRunning()) return;
            draft->busy = false;
            if (result.isErr()) return reportError(result.unwrapErr());
            if (auto chosen = std::move(result).unwrap()) stageSelection(draft, png, std::move(*chosen));
        }});
    if (!started) draft->busy = false;
}

CCSprite* previewPiece(CCNode* preview, IconType mode, const std::string& suffix) {
    if (mode != IconType::Robot && mode != IconType::Spider) {
        return typeinfo_cast<CCSprite*>(preview->getChildByIDRecursive("sprite" + suffix));
    }
    for (int i = 1; i <= 4; ++i) {
        auto sprite = typeinfo_cast<CCSprite*>(preview->getChildByIDRecursive(fmt::format("sprite_{}{}", i, suffix)));
        if (sprite) return sprite;
    }
    return nullptr;
}

Result<std::shared_ptr<const Animation>> snapshotTexture(CCTexture2D* texture, std::size_t& remaining) {
    auto width = static_cast<int>(texture->getPixelsWide());
    auto height = static_cast<int>(texture->getPixelsHigh());
    auto bytes = std::size_t(width) * height * 4;
    if (width <= 0 || height <= 0 || bytes > remaining) {
        return Err("The editor's static textures exceed the animation memory limit.");
    }

    auto image = std::make_shared<Animation>(Animation{width, height, Bytes(bytes), {100}});
    GLint previousFramebuffer = 0;
    GLint previousAlignment = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFramebuffer);
    glGetIntegerv(GL_PACK_ALIGNMENT, &previousAlignment);
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture->getName(), 0);
    bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (complete) {
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, image->pixels.data());
        glPixelStorei(GL_PACK_ALIGNMENT, previousAlignment);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, previousFramebuffer);
    glDeleteFramebuffers(1, &framebuffer);
    if (!complete) return Err("An editor texture could not be read.");

    if (texture->hasPremultipliedAlpha()) {
        for (std::size_t i = 0; i < bytes; i += 4) {
            auto alpha = image->pixels[i + 3];
            if (alpha == 0) continue;
            for (int channel = 0; channel < 3; ++channel) {
                auto value = (image->pixels[i + channel] * 255 + alpha / 2) / alpha;
                image->pixels[i + channel] = std::min(255, value);
            }
        }
    }
    remaining -= bytes;
    return Ok(std::shared_ptr<const Animation>(std::move(image)));
}

Result<std::vector<EditorPiece>> snapshotPieces(
    CCNode* popup, const EditorDraft& draft, const PieceList& sprites
) {
    auto preview = popup->getChildByIDRecursive("icon-preview");
    if (!preview) return Err("More Icons editor preview is missing");

    std::vector<EditorPiece> pieces;
    std::unordered_map<CCTexture2D*, std::shared_ptr<const Animation>> stillImages;
    std::size_t remaining = 64 * 1024 * 1024;
    for (auto& [suffix, sprite] : sprites) {
        auto texture = sprite->getTexture();
        auto target = previewPiece(preview, draft.mode, suffix);
        if (!target) return Err("editor preview is missing {}", suffix);
        auto image = draft.animation;
        if (texture != draft.texture.data()) {
            auto& cached = stillImages[texture];
            if (!cached) {
                GEODE_UNWRAP_INTO(cached, snapshotTexture(texture, remaining));
            }
            image = cached;
        }
        auto quad = sprite->getQuad();
        auto transform = CCNode::create();
        transform->setContentSize(sprite->getContentSize());
        transform->setAnchorPoint({0.5f, 0.5f});
        transform->ignoreAnchorPointForPosition(false);
        transform->setPosition(target->getPosition());
        transform->setRotationX(target->getRotationX());
        transform->setRotationY(target->getRotationY());
        transform->setScaleX(target->getScaleX());
        transform->setScaleY(target->getScaleY());
        auto matrix = transform->nodeToParentTransform();
        EditorPiece piece{suffix, std::move(image)};
        std::array corners{quad.bl, quad.br, quad.tl};
        for (int i = 0; i < 3; ++i) {
            auto& corner = corners[i];
            auto point = CCPointApplyAffineTransform({corner.vertices.x, corner.vertices.y}, matrix);
            piece.position[i] = {point.x * 4, point.y * 4};
            piece.uv[i] = {corner.texCoords.u, corner.texCoords.v};
        }
        pieces.push_back(std::move(piece));
    }
    if (pieces.empty()) return Err("editor has no iconto save");
    return Ok(std::move(pieces));
}

const EditorIconFiles* saveReplacement(asp::fs::PathView path, std::string_view extension) {
    if (!activeSave || !activeSave->files) return nullptr;
    auto popup = activeSave->popup.lock();
    if (!popup || !popup->isRunning()) {
        activeSave.reset();
        return nullptr;
    }
    auto name = typeinfo_cast<TextInput*>(popup->getChildByIDRecursive("name-input"));
    if (!name) return nullptr;
    for (std::size_t i = 0; i < qualitySuffixes.size(); ++i) {
        auto filename = fmt::format("{}{}{}", name->getString(), qualitySuffixes[i], extension);
        if (path == activeSave->directory / filename) return &(*activeSave->files)[i];
    }
    return nullptr;
}

Result<void, file::FileError> writeEditorPng(asp::fs::PathView path, ByteSpan bytes) {
    auto replacement = saveReplacement(path, ".png");
    return file::writeBinary(path, replacement ? ByteSpan(replacement->png) : bytes);
}

Result<void, file::FileError> writeEditorPlist(asp::fs::PathView path, std::string_view data) {
    auto replacement = saveReplacement(path, ".plist");
    return file::writeString(path, replacement ? std::string_view(replacement->plist) : data);
}

void saveFromEditor(const std::shared_ptr<EditorDraft>& draft, NativeButton native, CCMenuItemSpriteExtra* button) {
    if (draft->busy) return;
    auto popup = draft->popup.lock();
    if (!popup) return;
    auto sprites = editorPieces(popup);
    bool hasAnimation = draft->animation && std::ranges::any_of(sprites, [&](auto& piece) {
        return piece.second->getTexture() == draft->texture.data();
    });
    if (!hasAnimation) return native.invoke(button);

    auto snapshot = snapshotPieces(popup, *draft, sprites);
    if (snapshot.isErr()) return reportError(snapshot.unwrapErr());
    auto mod = Loader::get()->getLoadedMod(more_icons::ID);
    if (!mod) return;
    SaveSession session{nullptr, mod->getConfigDir() / more_icons::saveKey(draft->mode), nullptr};
    openingSave = &session;
    native.invoke(button);
    openingSave = nullptr;
    auto savePopup = activeSave ? activeSave->popup.lock() : Ref<FLAlertLayer>();
    if (!savePopup) return;

    Notification::create("Preparing animated icon…")->show();
    async::runtime().spawnBlocking<void>([savePopup = WeakRef(savePopup.data()),
        pieces = std::move(snapshot).unwrap(), source = draft->animation] mutable {
        auto output = renderEditedIcon(*source, pieces);
        queueInMainThread([savePopup = std::move(savePopup), output = std::move(output)] mutable {
            auto popup = savePopup.lock();
            if (!popup || !popup->isRunning() || !activeSave || activeSave->popup.lock().data() != popup.data()) return;
            if (output.isErr()) {
                if (auto editorSave = typeinfo_cast<Popup*>(popup.data())) editorSave->Popup::onClose(nullptr);
                return reportError(output.unwrapErr());
            }
            activeSave->files = std::make_shared<IconFiles>(std::move(output).unwrap());
            if (auto button = confirmSaveButton(popup)) button->setEnabled(true);
        });
    });
}

}

void onEditorPopup(FLAlertLayer* popup) {
    if (!interopReady) return;
    if (openingSave && popup->getID() == "SaveIconPopup") {
        if (auto button = confirmSaveButton(popup)) button->setEnabled(false);
        openingSave->popup = popup;
        activeSave = std::move(*openingSave);
        openingSave = nullptr;
        return;
    }
    if (popup->getID() != "EditIconPopup" || popup->getUserObject("editor-import"_spr)) return;
    auto png = editorButton(popup, "png-button");
    auto plist = editorButton(popup, "plist-button");
    auto save = editorButton(popup, "save-button");
    auto mode = editorMode(popup);
    if (!png || !plist || !save || std::ranges::find(modes, mode) == modes.end()) return;
    if (!png->m_pfnSelector || !plist->m_pfnSelector || !save->m_pfnSelector ||
        png->m_pListener != popup || plist->m_pListener != popup || save->m_pListener != popup) return;

    if (auto sprite = typeinfo_cast<ButtonSprite*>(png->getNormalImage())) {
        sprite->setString("Image");
        png->updateSprite();
        png->getParent()->updateLayout();
    }

    popup->setUserObject("editor-import"_spr, CCBool::create(true));
    auto draft = std::make_shared<EditorDraft>(EditorDraft{
        WeakRef(popup), mode, NativeButton(png), NativeButton(plist)
    });
    activeDraft = draft;
    CCMenuItemExt::assignCallback<CCMenuItemSpriteExtra>(png, [draft](auto* button) { selectFile(draft, true, button); });
    CCMenuItemExt::assignCallback<CCMenuItemSpriteExtra>(plist, [draft](auto* button) { selectFile(draft, false, button); });
    CCMenuItemExt::assignCallback<CCMenuItemSpriteExtra>(save, [draft, native = NativeButton(save)](auto* button) {
        saveFromEditor(draft, native, button);
    });
}

void updateEditorAnimation(float dt) {
    if (activeSave) {
        auto popup = activeSave->popup.lock();
        if (!popup || !popup->isRunning()) activeSave.reset();
    }
    auto draft = activeDraft.lock();
    if (!draft || !draft->animation || !draft->texture) return;
    auto popup = draft->popup.lock();
    if (!popup || !popup->isRunning()) return;

    auto& animation = *draft->animation;
    draft->timeMs = std::fmod(draft->timeMs + std::max(dt, 0.f) * 1000.f, animation.frameEnds.back());
    auto frame = std::ranges::upper_bound(animation.frameEnds, draft->timeMs) - animation.frameEnds.begin();
    if (frame == draft->frame) return;
    draft->frame = frame;

    auto pixels = animation.frame(frame);
    Bytes premultiplied;
    if (draft->texture->hasPremultipliedAlpha()) {
        premultiplied.assign(pixels.begin(), pixels.end());
        for (std::size_t i = 0; i < premultiplied.size(); i += 4) {
            for (int channel = 0; channel < 3; ++channel) {
                premultiplied[i + channel] = (premultiplied[i + channel] * premultiplied[i + 3] + 127) / 255;
            }
        }
        pixels = premultiplied;
    }
    GLint binding = 0;
    GLint alignment = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &binding);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, draft->texture->getName());
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, animation.width, animation.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    glBindTexture(GL_TEXTURE_2D, binding);
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
}

$execute {
    auto addHook = [](auto original, auto detour, const char* name, int priority = Priority::Normal) {
        auto result = Mod::get()->hook(reinterpret_cast<void*>(original), detour, name,
            tulip::hook::TulipConvention::Default, {priority});
        if (result.isErr()) log::error("Could not extend More Icons through {}: {}", name, result.unwrapErr());
        return result.isOk();
    };
    interopReady = addHook(&file::pick, &pickForEditor, "file::pick", Priority::VeryEarly) &&
        addHook(&file::writeBinary, &writeEditorPng, "file::writeBinary") &&
        addHook(&file::writeString, &writeEditorPlist, "file::writeString");
}

}
