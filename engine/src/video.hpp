#pragma once

#include <SDL.h>
#include <string>
#include "assets.hpp"

namespace ihanashi {

class VideoPlayer {
public:
    VideoPlayer() = default;
    ~VideoPlayer();

    bool init(SDL_Renderer* renderer);
    void shutdown();

    // Fullscreen MP4 playback via PSV SceAvPlayer
    bool start_mp4(const std::string& rel_path, bool skippable);
    bool is_mp4_playing() const { return mp4_active_; }
    bool is_mp4_skippable() const { return mp4_skippable_; }
    void stop_mp4();
    // Returns true while still playing
    bool update_and_render_mp4(float dt, bool skip_requested);

    // Lightweight frame-sequence bgmovie overlay (e.g. VFXS12_LIGHT)
    void start_bgmovie(const std::string& rel_dir, bool loop, int fps = 15, int total_frames = 30);
    void stop_bgmovie();
    void update_bgmovie(float dt);
    void render_bgmovie(AssetManager& assets);

private:
    SDL_Renderer* renderer_ = nullptr;
    bool mp4_active_ = false;
    bool mp4_skippable_ = false;
    SDL_Texture* yuv_tex_ = nullptr;
    int vid_w_ = 0;
    int vid_h_ = 0;

#ifdef __vita__
    void* av_handle_ = nullptr;
    int audio_port_ = -1;
    bool av_module_loaded_ = false;
    uint32_t av_thread_uid_ = 0;
    volatile bool av_audio_run_ = false;
#endif

    // Sequence bgmovie
    bool bgm_active_ = false;
    bool bgm_loop_ = false;
    std::string bgm_dir_;
    int bgm_fps_ = 15;
    int bgm_total_ = 30;
    float bgm_elapsed_ = 0.0f;
};

} // namespace ihanashi
