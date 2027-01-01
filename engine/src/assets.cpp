#include "assets.hpp"
#include "common.hpp"
#include "pak.hpp"
#include <SDL_image.h>
#include <cmath>
#include <cstdio>
#include <vector>

namespace ihanashi {

namespace {

SDL_Surface* decode_surface_with_fp(std::FILE* pak_fp, const std::string& rel_path, std::vector<uint8_t>& scratch) {
    SDL_Surface* surf = nullptr;
    if (global_pak().is_open()) {
        bool ok = pak_fp ? global_pak().read_bytes_with_fp(pak_fp, rel_path, scratch)
                         : global_pak().read_bytes(rel_path, scratch);
        if (ok && !scratch.empty()) {
            SDL_RWops* rw = SDL_RWFromConstMem(scratch.data(), static_cast<int>(scratch.size()));
            if (rw) surf = IMG_Load_RW(rw, 1);
        }
    }
    if (!surf) {
        std::string full = asset_path(rel_path);
        surf = IMG_Load(full.c_str());
    }
    return surf;
}

} // namespace

AssetManager::~AssetManager() {
    shutdown();
}

int SDLCALL AssetManager::worker_entry(void* data) {
    static_cast<AssetManager*>(data)->worker_loop();
    return 0;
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

    mtx_ = SDL_CreateMutex();
    cv_ = SDL_CreateCond();
    stop_worker_ = false;
    if (mtx_ && cv_) {
        worker_ = SDL_CreateThreadWithStackSize(AssetManager::worker_entry, "AssetPrefetch", 256 * 1024, this);
    }
    return true;
}

void AssetManager::shutdown() {
    if (mtx_ && cv_ && worker_) {
        SDL_LockMutex(mtx_);
        stop_worker_ = true;
        SDL_CondBroadcast(cv_);
        SDL_UnlockMutex(mtx_);
        SDL_WaitThread(worker_, nullptr);
        worker_ = nullptr;
    }
    clear_textures();
    if (cv_) { SDL_DestroyCond(cv_); cv_ = nullptr; }
    if (mtx_) { SDL_DestroyMutex(mtx_); mtx_ = nullptr; }
    renderer_ = nullptr;
}

void AssetManager::clear_textures() {
    if (mtx_) SDL_LockMutex(mtx_);
    for (auto& rs : ready_surfaces_) {
        if (rs.surf) SDL_FreeSurface(rs.surf);
    }
    ready_surfaces_.clear();
    ready_idx_.clear();
    prefetch_queue_.clear();
    in_flight_.clear();
    if (mtx_) SDL_UnlockMutex(mtx_);

    for (auto& node : lru_) {
        if (node.info.tex) {
            SDL_DestroyTexture(node.info.tex);
            node.info.tex = nullptr;
        }
    }
    lru_.clear();
    index_.clear();
    for (auto& kv : mask_cache_) {
        if (kv.second.tex) {
            SDL_DestroyTexture(kv.second.tex);
            kv.second.tex = nullptr;
        }
    }
    mask_cache_.clear();
}

void AssetManager::worker_loop() {
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
    std::FILE* pak_fp = global_pak().open_raw_fp();
    std::vector<uint8_t> scratch;
    scratch.reserve(256 * 1024);

    while (true) {
        std::string path;
        SDL_LockMutex(mtx_);
        while (!stop_worker_ && prefetch_queue_.empty()) {
            SDL_CondWait(cv_, mtx_);
        }
        if (stop_worker_) {
            SDL_UnlockMutex(mtx_);
            break;
        }
        path = std::move(prefetch_queue_.front());
        prefetch_queue_.pop_front();
        SDL_UnlockMutex(mtx_);

        if (path.empty()) continue;

        SDL_Surface* surf = decode_surface_with_fp(pak_fp, path, scratch);

        SDL_LockMutex(mtx_);
        in_flight_.erase(path);
        if (surf) {
            if (ready_idx_.count(path)) {
                SDL_FreeSurface(surf);
            } else {
                while (ready_surfaces_.size() >= MAX_PREFETCH_SURFACES) {
                    auto& back = ready_surfaces_.back();
                    if (back.surf) SDL_FreeSurface(back.surf);
                    ready_idx_.erase(back.key);
                    ready_surfaces_.pop_back();
                }
                ready_surfaces_.push_front({std::move(path), surf});
                ready_idx_[ready_surfaces_.front().key] = ready_surfaces_.begin();
            }
        }
        SDL_UnlockMutex(mtx_);
    }

    if (pak_fp) {
        std::fclose(pak_fp);
    }
}

void AssetManager::prefetch_texture(const std::string& rel_path) {
    if (!worker_ || !mtx_ || !cv_ || rel_path.empty()) return;
    if (index_.count(rel_path)) return;
    SDL_LockMutex(mtx_);
    if (!ready_idx_.count(rel_path) && !in_flight_.count(rel_path) && prefetch_queue_.size() < MAX_PREFETCH_QUEUE) {
        in_flight_.insert(rel_path);
        prefetch_queue_.push_back(rel_path);
        SDL_CondSignal(cv_);
    }
    SDL_UnlockMutex(mtx_);
}

TexInfo AssetManager::upload_surface(const std::string& rel_path, SDL_Surface* surf) {
    if (!renderer_ || !surf) {
        if (surf) SDL_FreeSurface(surf);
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

void AssetManager::pump_uploads(int max_uploads) {
    if (!renderer_ || !mtx_ || max_uploads <= 0) return;
    for (int i = 0; i < max_uploads; ++i) {
        std::string key;
        SDL_Surface* surf = nullptr;
        SDL_LockMutex(mtx_);
        if (!ready_surfaces_.empty()) {
            auto it = std::prev(ready_surfaces_.end());
            key = std::move(it->key);
            surf = it->surf;
            ready_idx_.erase(key);
            ready_surfaces_.erase(it);
        }
        SDL_UnlockMutex(mtx_);
        if (!surf) break;
        if (index_.count(key)) {
            SDL_FreeSurface(surf);
            continue;
        }
        upload_surface(key, surf);
    }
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

    // 1. Hot path: already in VRAM cache
    auto it = index_.find(rel_path);
    if (it != index_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second);
        return it->second->info;
    }

    // 2. Warm path: already decoded in RAM by background worker -> skip SD I/O & PNG/JPG decode!
    SDL_Surface* surf = nullptr;
    if (mtx_) {
        SDL_LockMutex(mtx_);
        auto rit = ready_idx_.find(rel_path);
        if (rit != ready_idx_.end()) {
            surf = rit->second->surf;
            ready_surfaces_.erase(rit->second);
            ready_idx_.erase(rit);
        }
        SDL_UnlockMutex(mtx_);
    }
    if (surf) {
        return upload_surface(rel_path, surf);
    }

    // 3. Cold fallback: synchronous decode
    std::vector<uint8_t> scratch;
    surf = decode_surface_with_fp(nullptr, rel_path, scratch);
    if (!surf) {
        std::printf("[Asset] IMG_Load failed: %s (%s)\n", rel_path.c_str(), IMG_GetError());
        return {};
    }
    return upload_surface(rel_path, surf);
}

TexInfo AssetManager::get_mask_texture(const std::string& rel_path, bool is_multiply) {
    if (!renderer_ || rel_path.empty()) return {};

    std::string key = (is_multiply ? "mul:" : "scr:") + rel_path;
    auto it = mask_cache_.find(key);
    if (it != mask_cache_.end()) return it->second;

    SDL_Surface* src = nullptr;
    if (mtx_) {
        SDL_LockMutex(mtx_);
        auto rit = ready_idx_.find(rel_path);
        if (rit != ready_idx_.end()) {
            src = rit->second->surf;
            ready_surfaces_.erase(rit->second);
            ready_idx_.erase(rit);
        }
        SDL_UnlockMutex(mtx_);
    }
    if (!src) {
        std::vector<uint8_t> scratch;
        src = decode_surface_with_fp(nullptr, rel_path, scratch);
    }
    if (!src) return {};

    SDL_Surface* rgba = SDL_ConvertSurfaceFormat(src, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(src);
    if (!rgba) return {};

    if (SDL_LockSurface(rgba) == 0) {
        for (int y = 0; y < rgba->h; ++y) {
            uint8_t* row = static_cast<uint8_t*>(rgba->pixels) + y * rgba->pitch;
            for (int x = 0; x < rgba->w; ++x) {
                uint8_t* p = row + x * 4;
                uint8_t luma = static_cast<uint8_t>((77 * p[0] + 150 * p[1] + 29 * p[2]) >> 8);
                if (is_multiply) {
                    p[0] = 0;
                    p[1] = 0;
                    p[2] = 0;
                    p[3] = static_cast<uint8_t>(255 - luma);
                } else {
                    p[0] = 255;
                    p[1] = 255;
                    p[2] = 255;
                    p[3] = luma;
                }
            }
        }
        SDL_UnlockSurface(rgba);
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer_, rgba);
    TexInfo info;
    info.tex = tex;
    info.tex_w = rgba->w;
    info.tex_h = rgba->h;
    info.logical_w = LOGICAL_W;
    info.logical_h = LOGICAL_H;
    SDL_FreeSurface(rgba);

    if (!tex) return {};
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    mask_cache_[key] = info;
    return info;
}

} // namespace ihanashi
