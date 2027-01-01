#pragma once

#include <SDL.h>
#include <deque>
#include <list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include "json.hpp"

namespace ihanashi {

struct TexInfo {
    SDL_Texture* tex = nullptr;
    int tex_w = 0;
    int tex_h = 0;
    int logical_w = 0;
    int logical_h = 0;
};

class AssetManager {
public:
    AssetManager() = default;
    ~AssetManager();

    bool init(SDL_Renderer* renderer);
    void shutdown();

    // Load or fetch cached texture (LRU, capped to avoid PSV OOM)
    TexInfo get_texture(const std::string& rel_path);

    // Load or fetch a hardware alpha-blend mask texture derived from a grayscale mask image.
    // is_multiply=true  -> black RGB + alpha=(255-luma)  => exact fadeable CSS multiply
    // is_multiply=false -> white RGB + alpha=(luma)      => exact fadeable CSS screen
    TexInfo get_mask_texture(const std::string& rel_path, bool is_multiply);

    // Queue an image to be read & decoded off the main thread on the background worker.
    void prefetch_texture(const std::string& rel_path);

    // Upload up to `max_uploads` already-decoded surfaces into VRAM during idle frames.
    void pump_uploads(int max_uploads = 1);

    // Resolve pre-baked filter variant if available (returns original rel_path if none)
    std::string resolve_filtered_bg(const std::string& bg_rel, const std::string& filter_key) const;

    void clear_textures();

private:
    TexInfo upload_surface(const std::string& rel_path, SDL_Surface* surf);
    static int SDLCALL worker_entry(void* data);
    void worker_loop();

    SDL_Renderer* renderer_ = nullptr;
    static constexpr size_t MAX_TEXTURES = 40;
    static constexpr size_t MAX_PREFETCH_SURFACES = 8;
    static constexpr size_t MAX_PREFETCH_QUEUE = 12;

    struct CacheNode {
        std::string key;
        TexInfo info;
    };
    std::list<CacheNode> lru_;
    std::unordered_map<std::string, std::list<CacheNode>::iterator> index_;
    std::unordered_map<std::string, TexInfo> mask_cache_;

    // Logical dimensions from media_meta.json
    std::unordered_map<std::string, std::pair<int, int>> orig_dims_;
    // bg_subpath (without "bg/") -> { filter_key -> "bg_fx/..." }
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> filter_map_;

    // Background image decode worker (uses native SDL2 threads for PSV compatibility)
    struct ReadySurface {
        std::string key;
        SDL_Surface* surf = nullptr;
    };
    SDL_Thread* worker_ = nullptr;
    SDL_mutex* mtx_ = nullptr;
    SDL_cond* cv_ = nullptr;
    bool stop_worker_ = false;

    std::deque<std::string> prefetch_queue_;
    std::unordered_set<std::string> in_flight_;
    std::list<ReadySurface> ready_surfaces_;
    std::unordered_map<std::string, std::list<ReadySurface>::iterator> ready_idx_;
};

} // namespace ihanashi
