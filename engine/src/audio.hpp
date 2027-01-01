#pragma once

#include <SDL.h>
#include <SDL_mixer.h>
#include <deque>
#include <list>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "common.hpp"

namespace ihanashi {

class AudioManager {
public:
    AudioManager() = default;
    ~AudioManager();

    bool init(const SystemSettings& settings);
    void shutdown();
    void apply_settings(const SystemSettings& settings);

    // Must be called once per frame on the main thread to drain async-decoded audio
    // and trigger instant playback of newly-ready voices.
    void update();

    void play_bgm(const std::string& rel_path, bool loop = true, int fade_ms = 0, int vol_override = -1);
    void fade_out_bgm(int fade_ms);
    void stop_bgm();
    void set_bgm_volume_override(int vol_percent);

    void play_se(const std::string& rel_path, int buf = 0, bool loop = false, int fade_ms = 0, int vol_override = -1);
    void preload_pinned_se(const std::string& rel_path);
    void prefetch_se(const std::string& rel_path);

    void play_voice(const std::string& rel_path, int buf = 7);
    void prefetch_voice(const std::string& rel_path);

    void stop_se(int buf = -1);
    void fade_out_se(int buf, int fade_ms);
    void set_se_buf_volume(int buf, int vol_percent);
    void stop_all();

    bool is_voice_playing() const;
    const std::string& current_bgm() const { return current_bgm_; }

private:
    static constexpr int NUM_CHANNELS = 16;
    static constexpr size_t MAX_CHUNKS = 32;
    static constexpr size_t MAX_VOICE_CACHE = 10;
    static constexpr size_t MAX_PREFETCH_QUEUE = 12;

    Mix_Chunk* get_chunk(const std::string& rel_path);
    Mix_Chunk* find_voice_cached(const std::string& rel_path);
    void cache_voice_chunk(const std::string& rel_path, Mix_Chunk* chunk);
    void cache_se_chunk(const std::string& rel_path, Mix_Chunk* chunk);
    void play_voice_chunk_now(Mix_Chunk* chunk, int buf);
    void drain_deferred_frees(bool force = false);
    int to_sdl_vol(int percent) const;

    static int SDLCALL worker_entry(void* data);
    void worker_loop();

    bool initialized_ = false;
    SystemSettings settings_;
    Mix_Music* bgm_ = nullptr;
    std::string current_bgm_;
    int bgm_vol_override_ = -1;

    struct ChunkNode {
        std::string key;
        Mix_Chunk* chunk = nullptr;
    };
    std::list<ChunkNode> chunk_lru_;
    std::unordered_map<std::string, std::list<ChunkNode>::iterator> chunk_idx_;
    std::unordered_map<std::string, Mix_Chunk*> pinned_chunks_;

    std::list<ChunkNode> voice_lru_;
    std::unordered_map<std::string, std::list<ChunkNode>::iterator> voice_idx_;
    std::vector<Mix_Chunk*> deferred_free_;

    // Async decode / prefetch worker state (uses native SDL2 threads for PSV compatibility)
    struct Job {
        std::string path;
        bool is_voice = false;
        bool play_now = false;
        int buf = 7;
        uint64_t gen = 0;
    };
    struct CompletedJob {
        std::string path;
        Mix_Chunk* chunk = nullptr;
        bool is_voice = false;
        bool play_now = false;
        int buf = 7;
        uint64_t gen = 0;
    };

    SDL_Thread* worker_ = nullptr;
    SDL_mutex* mtx_ = nullptr;
    SDL_cond* cv_ = nullptr;
    bool stop_worker_ = false;

    bool has_pending_play_ = false;
    Job pending_play_job_;
    std::deque<Job> prefetch_queue_;
    std::unordered_set<std::string> in_flight_;
    std::vector<CompletedJob> completed_;

    uint64_t voice_gen_ = 0;
    uint64_t active_voice_pending_gen_ = 0;
};

} // namespace ihanashi
