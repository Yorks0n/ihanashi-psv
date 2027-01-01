#pragma once

#include <SDL_mixer.h>
#include <list>
#include <string>
#include <unordered_map>
#include "common.hpp"

namespace ihanashi {

class AudioManager {
public:
    AudioManager() = default;
    ~AudioManager();

    bool init(const SystemSettings& settings);
    void shutdown();
    void apply_settings(const SystemSettings& settings);

    void play_bgm(const std::string& rel_path, bool loop = true, int fade_ms = 0, int vol_override = -1);
    void fade_out_bgm(int fade_ms);
    void stop_bgm();
    void set_bgm_volume_override(int vol_percent);

    void play_se(const std::string& rel_path, int buf = 0, bool loop = false, int fade_ms = 0, int vol_override = -1);
    void preload_pinned_se(const std::string& rel_path);
    void play_voice(const std::string& rel_path, int buf = 7);
    void stop_se(int buf = -1);
    void fade_out_se(int buf, int fade_ms);
    void set_se_buf_volume(int buf, int vol_percent);
    void stop_all();

    bool is_voice_playing() const;
    const std::string& current_bgm() const { return current_bgm_; }

private:
    static constexpr int NUM_CHANNELS = 16;
    static constexpr size_t MAX_CHUNKS = 24;

    Mix_Chunk* get_chunk(const std::string& rel_path);
    int to_sdl_vol(int percent) const;

    bool initialized_ = false;
    SystemSettings settings_;
    Mix_Music* bgm_ = nullptr;
    std::string current_bgm_;
    int bgm_vol_override_ = -1;

    // Dedicated voice chunk (not cached forever to keep RAM tight)
    Mix_Chunk* active_voice_ = nullptr;

    struct ChunkNode {
        std::string key;
        Mix_Chunk* chunk = nullptr;
    };
    std::list<ChunkNode> chunk_lru_;
    std::unordered_map<std::string, std::list<ChunkNode>::iterator> chunk_idx_;
    std::unordered_map<std::string, Mix_Chunk*> pinned_chunks_;
};

} // namespace ihanashi
