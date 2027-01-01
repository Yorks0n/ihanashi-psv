#include "assets.hpp"
#include "common.hpp"
#include "pak.hpp"
#include <SDL_image.h>
#include <cstdio>
#include <vector>

namespace ihanashi {

AssetManager::~AssetManager() {
    shutdown();
}

bool AssetManager::init(SDL_Renderer* renderer) {
    renderer_ = renderer;
    minijson::Value meta;
    std::string meta_txt;
    if (read_asset_text("media_meta.json", meta_txt) && minijson::parse_string(std::move(meta_txt), meta)) {
        const auto& imgs = meta.get("images");
        if (imgs.is_object()) {
            for (const auto& kv : imgs.o) {
                const auto& orig = kv.second.get("orig");
                if (orig.is_array() && orig.a.size() >= 2) {
                    orig_dims_[kv.first] = {
                        static_cast<int>(orig.a[0].n),
                        static_cast<int>(orig.a[1].n)
                    };
                }
            }
        }
        const auto& fv = meta.get("filter_variants");
        if (fv.is_object()) {
            for (const auto& bg_kv : fv.o) {
                if (bg_kv.second.is_object()) {
                    for (const auto& fk_kv : bg_kv.second.o) {
                        if (fk_kv.second.is_string()) {
                            filter_map_[bg_kv.first][fk_kv.first] = fk_kv.second.s;
                        }
                    }
                }
            }
        }
    }
    return true;
}

void AssetManager::shutdown() {
    clear_textures();
    renderer_ = nullptr;
}

void AssetManager::clear_textures() {
    for (auto& node : lru_) {
        if (node.info.tex) {
            SDL_DestroyTexture(node.info.tex);
            node.info.tex = nullptr;
        }
    }
    lru_.clear();
    index_.clear();
}

std::string AssetManager::resolve_filtered_bg(const std::string& bg_rel, const std::string& filter_key) const {
    if (filter_key.empty() || bg_rel.empty()) return bg_rel;
    std::string sub = bg_rel;
    if (sub.rfind("bg/", 0) == 0) sub = sub.substr(3);
    auto it = filter_map_.find(sub);
    if (it != filter_map_.end()) {
        auto it2 = it->second.find(filter_key);
        if (it2 != it->second.end()) {
            return it2->second;
        }
    }
    return bg_rel;
}

TexInfo AssetManager::get_texture(const std::string& rel_path) {
    if (!renderer_ || rel_path.empty()) return {};

    auto it = index_.find(rel_path);
    if (it != index_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second);
        return it->second->info;
    }

    SDL_Surface* surf = nullptr;
    if (global_pak().is_open()) {
        std::vector<uint8_t> buf;
        if (global_pak().read_bytes(rel_path, buf) && !buf.empty()) {
            SDL_RWops* rw = SDL_RWFromConstMem(buf.data(), static_cast<int>(buf.size()));
            if (rw) surf = IMG_Load_RW(rw, 1);
        }
    }
    if (!surf) {
        std::string full = asset_path(rel_path);
        surf = IMG_Load(full.c_str());
    }
    if (!surf) {
        std::printf("[Asset] IMG_Load failed: %s (%s)\n", rel_path.c_str(), IMG_GetError());
        return {};
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer_, surf);
    TexInfo info;
    info.tex = tex;
    info.tex_w = surf->w;
    info.tex_h = surf->h;
    SDL_FreeSurface(surf);

    if (!tex) {
        std::printf("[Asset] CreateTexture failed: %s (%s)\n", rel_path.c_str(), SDL_GetError());
        return {};
    }

    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);

    auto dit = orig_dims_.find(rel_path);
    if (dit != orig_dims_.end()) {
        info.logical_w = dit->second.first;
        info.logical_h = dit->second.second;
    } else {
        info.logical_w = static_cast<int>(std::lround(info.tex_w / SCALE_X));
        info.logical_h = static_cast<int>(std::lround(info.tex_h / SCALE_Y));
    }

    // Evict oldest if over budget
    while (lru_.size() >= MAX_TEXTURES) {
        auto& back = lru_.back();
        if (back.info.tex) SDL_DestroyTexture(back.info.tex);
        index_.erase(back.key);
        lru_.pop_back();
    }

    lru_.push_front({rel_path, info});
    index_[rel_path] = lru_.begin();
    return info;
}

} // namespace ihanashi
