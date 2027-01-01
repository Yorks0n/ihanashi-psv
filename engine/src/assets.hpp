#pragma once

#include <SDL.h>
#include <list>
#include <string>
#include <unordered_map>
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

    // Resolve pre-baked filter variant if available (returns original rel_path if none)
    std::string resolve_filtered_bg(const std::string& bg_rel, const std::string& filter_key) const;

    void clear_textures();

private:
    SDL_Renderer* renderer_ = nullptr;
    static constexpr size_t MAX_TEXTURES = 40;

    struct CacheNode {
        std::string key;
        TexInfo info;
    };
    std::list<CacheNode> lru_;
    std::unordered_map<std::string, std::list<CacheNode>::iterator> index_;

    // Logical dimensions from media_meta.json
    std::unordered_map<std::string, std::pair<int, int>> orig_dims_;
    // bg_subpath (without "bg/") -> { filter_key -> "bg_fx/..." }
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> filter_map_;
};

} // namespace ihanashi
