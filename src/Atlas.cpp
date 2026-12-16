#include "Atlas.hpp"
#include <pugixml.hpp>
#include <webp/encode.h>
#include <webp/mux.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sstream>

using namespace geode;
namespace animated_icons {
namespace {
pugi::xml_node value(pugi::xml_node dict, const char* key) {
    for (auto n = dict.first_child(); n; n = n.next_sibling())
        if (std::strcmp(n.name(), "key") == 0 && std::strcmp(n.child_value(), key) == 0)
            return n.next_sibling();
    return {};
}
void set(pugi::xml_node dict, const char* key, const char* type, const std::string& text) {
    auto node = value(dict, key);
    if (!node) { dict.append_child("key").text().set(key); node = dict.append_child(type); }
    node.set_name(type); node.text().set(text.c_str());
}
struct Part {
    pugi::xml_node node;
    int x, y, width, height, destX, destY, destW, destH;
    double offsetX, offsetY, sourceW, sourceH;
    bool rotated;
};
bool pair(const char* str, double& a, double& b) {
    return std::sscanf(str, " { %lf , %lf }", &a, &b) == 2 && std::isfinite(a) && std::isfinite(b);
}
bool rect(const char* str, double& x, double& y, double& w, double& h) {
    return std::sscanf(str, " { { %lf , %lf } , { %lf , %lf } }", &x, &y, &w, &h) == 4 &&
        std::isfinite(x) && std::isfinite(y) && std::isfinite(w) && std::isfinite(h);
}
std::string pairText(double a, double b) {
    char text[96]; std::snprintf(text, sizeof(text), "{%.6g,%.6g}", a, b); return text;
}
}

Result<ScaledAtlas> scaleAtlas(const Animation& source, std::string_view input, int divisor) {
    if (divisor != 1 && divisor != 2 && divisor != 4) return Err("invalid atlas scale");
    pugi::xml_document doc;
    if (!doc.load_buffer(input.data(), input.size())) return Err("plist must be valid XML");
    auto root = doc.child("plist").child("dict");
    auto frames = value(root, "frames");
    auto metadata = value(root, "metadata");
    auto formatNode = value(metadata, "format");
    if (!root || std::strcmp(frames.name(), "dict") || !formatNode) return Err("plist is invalid");
    int format = formatNode.text().as_int(-1);
    if (format < 0 || format > 3) return Err("unsupported plist format");
    std::vector<Part> parts;
    int maxPartWidth = 0;
    for (auto key = frames.first_child(); key; key = key.next_sibling()) {
        if (std::strcmp(key.name(), "key")) return Err("invalid plist frame entry");
        auto d = key.next_sibling();
        if (!d || std::strcmp(d.name(), "dict")) return Err("invalid plist frame entry");
        double x=0, y=0, w=0, h=0, ox=0, oy=0, sw=0, sh=0;
        bool rotated = false;
        if (format == 0) {
            auto number = [&](const char* field) { return value(d,field).text().as_double(); };
            if (!value(d,"x") || !value(d,"y") || !value(d,"width") || !value(d,"height") ||
                !value(d,"originalWidth") || !value(d,"originalHeight")) return Err("plist contains incomplete frame(s)");
            x=number("x"); y=number("y"); w=number("width"); h=number("height");
            ox=number("offsetX"); oy=number("offsetY"); sw=number("originalWidth"); sh=number("originalHeight");
        } else {
            if (!rect(value(d,format == 3 ? "textureRect" : "frame").child_value(),x,y,w,h) ||
                !pair(value(d,format == 3 ? "spriteSourceSize" : "sourceSize").child_value(),sw,sh) ||
                !pair(value(d,format == 3 ? "spriteOffset" : "offset").child_value(),ox,oy))
                return Err("plist contains invalid coordinates");
            if (format == 3 && !pair(value(d,"spriteSize").child_value(),w,h)) return Err("plist contains invalid sprite size");
            auto rotation = value(d,format == 3 ? "textureRotated" : "rotated");
            rotated = format >= 2 && std::strcmp(rotation.name(), "true") == 0;
        }
        auto integer = [](double n) { return std::isfinite(n) && n >= 0 && n <= 1024 && std::floor(n) == n; };
        if (!integer(x) || !integer(y) || !integer(w) || !integer(h) || w < 1 || h < 1 ||
            !std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(sw) || !std::isfinite(sh) || sw <= 0 || sh <= 0 ||
            x + (rotated ? h : w) > source.width || y + (rotated ? w : h) > source.height)
            return Err("A plist sprite rectangle is invalid or outside the animation canvas.");
        Part p{d, int(x), int(y), int(w), int(h), 0, 0,
            std::max(1,int(std::round(w/divisor))), std::max(1,int(std::round(h/divisor))), ox,oy,sw,sh,rotated};
        maxPartWidth = std::max(maxPartWidth, (rotated ? p.destH : p.destW));
        parts.push_back(p); key = d;
        if (parts.size() > 256) return Err("plist contains too many sprites");
    }
    if (parts.empty()) return Err("plist contains no sprites");
    int width = std::max({int((source.width + divisor - 1) / divisor), maxPartWidth + 4, 16});
    int height = 0;
    for (;;) {
        int x = 2, y = 2, row = 0;
        for (auto& p : parts) {
            int w = p.rotated ? p.destH : p.destW, h = p.rotated ? p.destW : p.destH;
            if (x + w + 2 > width) { x = 2; y += row + 2; row = 0; }
            p.destX=x; p.destY=y; x+=w+2; row=std::max(row,h);
        }
        height = y + row + 2;
        if (height <= 1024 || width >= 1024) break;
        width = std::min(1024, width * 2);
    }
    if (width > 1024 || height > 1024 || std::size_t(width)*height*4*source.frameEnds.size() > 64*1024*1024)
        return Err("resized atlas exceeds animation size limit");
    Animation output{width,height,Bytes(std::size_t(width)*height*4*source.frameEnds.size()),source.frameEnds};
    auto dstFrameSize=std::size_t(width)*height*4;
    for (auto& p : parts) {
        int srcW = p.rotated ? p.height : p.width, srcH = p.rotated ? p.width : p.height;
        int dstW = p.rotated ? p.destH : p.destW, dstH = p.rotated ? p.destW : p.destH;
        for (std::size_t frame = 0; frame < source.frameEnds.size(); ++frame) {
            auto pixels = source.frame(frame);
            auto dst = output.pixels.data()+frame*dstFrameSize;
            for (int y=0; y<dstH; ++y) for (int x=0; x<dstW; ++x) {
                int sx=p.x + (2*x+1)*srcW/(2*dstW), sy=p.y + (2*y+1)*srcH/(2*dstH);
                std::memcpy(dst+((p.destY+y)*width+p.destX+x)*4, pixels.data()+(sy*source.width+sx)*4, 4);
            }
        }
        set(p.node,"textureRect","string","{"+pairText(p.destX,p.destY)+","+pairText(p.destW,p.destH)+"}");
        set(p.node,"spriteSize","string",pairText(p.destW,p.destH));
        set(p.node,"spriteSourceSize","string",pairText(p.sourceW/divisor,p.sourceH/divisor));
        set(p.node,"spriteOffset","string",pairText(p.offsetX/divisor,p.offsetY/divisor));
        auto rotation=value(p.node,"textureRotated");
        if (!rotation) { p.node.append_child("key").text().set("textureRotated"); rotation=p.node.append_child(p.rotated?"true":"false"); }
        else rotation.set_name(p.rotated?"true":"false");
    }
    set(metadata,"format","integer","3");
    set(metadata,"size","string",pairText(width,height));
    std::ostringstream stream; doc.save(stream, "\t", pugi::format_default, pugi::encoding_utf8);
    return Ok(ScaledAtlas{std::move(output),stream.str()});
}

Result<Bytes> encodeAnimation(const Animation& animation) {
    WebPAnimEncoderOptions options;
    if (!WebPAnimEncoderOptionsInit(&options)) return Err("webp encoder failed to start");
    auto encoder=std::unique_ptr<WebPAnimEncoder,decltype(&WebPAnimEncoderDelete)>(
        WebPAnimEncoderNew(animation.width,animation.height,&options),WebPAnimEncoderDelete);
    if (!encoder) return Err("webp encoder failed to start");
    WebPConfig config;
    if (!WebPConfigInit(&config)) return Err("webp encoder failed to start");
    config.lossless=1; config.quality=100; config.method=4;
    int start=0;
    for (std::size_t i=0; i<animation.frameEnds.size(); ++i) {
        WebPPicture picture;
        if (!WebPPictureInit(&picture)) return Err("webp encoder failed to start");
        picture.use_argb=1; picture.width=animation.width; picture.height=animation.height;
        bool ok=WebPPictureImportRGBA(&picture,animation.frame(i).data(),animation.width*4) &&
            WebPAnimEncoderAdd(encoder.get(),&picture,start,&config);
        WebPPictureFree(&picture);
        if (!ok) return Err("resized animation could not be encoded");
        start=animation.frameEnds[i];
    }
    if (!WebPAnimEncoderAdd(encoder.get(),nullptr,start,nullptr)) return Err("resized animation could not be encoded");
    WebPData data; WebPDataInit(&data);
    if (!WebPAnimEncoderAssemble(encoder.get(),&data)) return Err("resized animation could not be encoded");
    Bytes bytes(data.bytes,data.bytes+data.size); WebPDataClear(&data);
    if (bytes.size()>8*1024*1024) return Err("resized animation is too large");
    return Ok(std::move(bytes));
}
}
