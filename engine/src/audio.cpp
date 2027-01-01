#include "audio.hpp"
#include "pak.hpp"
#include <algorithm>
#include <cstdio>
#include <vector>

namespace ihanashi {

AudioManager::~AudioManager() {
    shutdown();
}

int AudioManager::to_sdl_vol(int percent) const {
    percent = std::clamp(percent, 0, 100);
    return (percent * MIX_MAX_VOLUME) / 100;
}

bool AudioManager::init(const SystemSettings& settings) {
    settings_ = settings;
    int flags = MIX_INIT_OGG;
    if ((Mix_Init(flags) & flags) != flags) {
        std::printf("[Audio] Mix_Init warning: %s\n", Mix_GetError());
    }
    if (Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 1024) < 0) {
        std::printf("[Audio] Mix_OpenAudio failed: %s\n", Mix_GetError());
        return false;
    }
    Mix_AllocateChannels(NUM_CHANNELS);
    initialized_ = true;
    apply_settings(settings_);
    return true;
}

void AudioManager::shutdown() {
    if (!initialized_) return;
    stop_all();
    if (active_voice_) {
        Mix_FreeChunk(active_voice_);
        active_voice_ = nullptr;
    }
    for (auto& n : chunk_lru_) {
        if (n.chunk) Mix_FreeChunk(n.chunk);
    }
    chunk_lru_.clear();
    chunk_idx_.clear();
    for (auto& kv : pinned_chunks_) {
        if (kv.second) Mix_FreeChunk(kv.second);
    }
    pinned_chunks_.clear();
    if (bgm_) {
        Mix_FreeMusic(bgm_);
        bgm_ = nullptr;
    }
    Mix_CloseAudio();
    Mix_Quit();
    initialized_ = false;
}

void AudioManager::apply_settings(const SystemSettings& settings) {
    settings_ = settings;
    if (!initialized_) return;
    int bvol = (bgm_vol_override_ >= 0) ? (bgm_vol_override_ * settings_.bgm_vol / 100) : settings_.bgm_vol;
    Mix_VolumeMusic(to_sdl_vol(bvol));
    for (int ch = 0; ch < NUM_CHANNELS; ++ch) {
        if (ch >= 7 && ch <= 12) {
            Mix_Volume(ch, to_sdl_vol(settings_.voice_vol));
        } else {
            Mix_Volume(ch, to_sdl_vol(settings_.se_vol));
        }
    }
}

void AudioManager::play_bgm(const std::string& rel_path, bool loop, int fade_ms, int vol_override) {
    if (!initialized_ || rel_path.empty()) return;
    if (rel_path == current_bgm_ && Mix_PlayingMusic()) {
        if (vol_override >= 0) set_bgm_volume_override(vol_override);
        return;
    }
    stop_bgm();
    SDL_RWops* rw = global_pak().open_rw(rel_path);
    if (rw) {
        bgm_ = Mix_LoadMUS_RW(rw, 1);
    }
    if (!bgm_) {
        std::string full = asset_path(rel_path);
        bgm_ = Mix_LoadMUS(full.c_str());
    }
    if (!bgm_) {
        std::printf("[Audio] Mix_LoadMUS failed: %s (%s)\n", rel_path.c_str(), Mix_GetError());
        return;
    }
    current_bgm_ = rel_path;
    bgm_vol_override_ = vol_override;
    int bvol = (vol_override >= 0) ? (vol_override * settings_.bgm_vol / 100) : settings_.bgm_vol;
    Mix_VolumeMusic(to_sdl_vol(bvol));
    int loops = loop ? -1 : 1;
    if (fade_ms > 0) Mix_FadeInMusic(bgm_, loops, fade_ms);
    else Mix_PlayMusic(bgm_, loops);
}

void AudioManager::fade_out_bgm(int fade_ms) {
    if (!initialized_) return;
    if (Mix_PlayingMusic()) {
        Mix_FadeOutMusic(std::max(10, fade_ms));
    }
    current_bgm_.clear();
}

void AudioManager::stop_bgm() {
    if (!initialized_) return;
    Mix_HaltMusic();
    if (bgm_) {
        Mix_FreeMusic(bgm_);
        bgm_ = nullptr;
    }
    current_bgm_.clear();
    bgm_vol_override_ = -1;
}

void AudioManager::set_bgm_volume_override(int vol_percent) {
    bgm_vol_override_ = vol_percent;
    if (initialized_) {
        int bvol = (vol_percent * settings_.bgm_vol) / 100;
        Mix_VolumeMusic(to_sdl_vol(bvol));
    }
}

void AudioManager::preload_pinned_se(const std::string& rel_path) {
    if (!initialized_ || rel_path.empty() || pinned_chunks_.count(rel_path)) return;
    Mix_Chunk* chunk = nullptr;
    if (global_pak().is_open()) {
        std::vector<uint8_t> buf;
        if (global_pak().read_bytes(rel_path, buf) && !buf.empty()) {
            SDL_RWops* rw = SDL_RWFromConstMem(buf.data(), static_cast<int>(buf.size()));
            if (rw) chunk = Mix_LoadWAV_RW(rw, 1);
        }
    }
    if (!chunk) {
        chunk = Mix_LoadWAV(asset_path(rel_path).c_str());
    }
    if (chunk) {
        pinned_chunks_[rel_path] = chunk;
    }
}

Mix_Chunk* AudioManager::get_chunk(const std::string& rel_path) {
    auto pit = pinned_chunks_.find(rel_path);
    if (pit != pinned_chunks_.end()) {
        return pit->second;
    }
    auto it = chunk_idx_.find(rel_path);
    if (it != chunk_idx_.end()) {
        chunk_lru_.splice(chunk_lru_.begin(), chunk_lru_, it->second);
        return it->second->chunk;
    }
    Mix_Chunk* chunk = nullptr;
    if (global_pak().is_open()) {
        std::vector<uint8_t> buf;
        if (global_pak().read_bytes(rel_path, buf) && !buf.empty()) {
            SDL_RWops* rw = SDL_RWFromConstMem(buf.data(), static_cast<int>(buf.size()));
            if (rw) chunk = Mix_LoadWAV_RW(rw, 1);
        }
    }
    if (!chunk) {
        std::string full = asset_path(rel_path);
        chunk = Mix_LoadWAV(full.c_str());
    }
    if (!chunk) {
        std::printf("[Audio] Mix_LoadWAV failed: %s (%s)\n", rel_path.c_str(), Mix_GetError());
        return nullptr;
    }
    while (chunk_lru_.size() >= MAX_CHUNKS) {
        auto& back = chunk_lru_.back();
        // Ensure no channel is playing this chunk before freeing
        for (int ch = 0; ch < NUM_CHANNELS; ++ch) {
            if (Mix_GetChunk(ch) == back.chunk) {
                Mix_HaltChannel(ch);
            }
        }
        if (back.chunk) Mix_FreeChunk(back.chunk);
        chunk_idx_.erase(back.key);
        chunk_lru_.pop_back();
    }
    chunk_lru_.push_front({rel_path, chunk});
    chunk_idx_[rel_path] = chunk_lru_.begin();
    return chunk;
}

void AudioManager::play_se(const std::string& rel_path, int buf, bool loop, int fade_ms, int vol_override) {
    if (!initialized_ || rel_path.empty()) return;
    if (rel_path.rfind("voice/", 0) == 0 && buf == 7) {
        play_voice(rel_path, buf);
        return;
    }
    int ch = std::clamp(buf, 0, NUM_CHANNELS - 1);
    Mix_Chunk* chunk = get_chunk(rel_path);
    if (!chunk) return;
    Mix_HaltChannel(ch);
    int base_v = (ch >= 7 && ch <= 12) ? settings_.voice_vol : settings_.se_vol;
    int v = (vol_override >= 0) ? (vol_override * base_v / 100) : base_v;
    Mix_Volume(ch, to_sdl_vol(v));
    int loops = loop ? -1 : 0;
    if (fade_ms > 0) Mix_FadeInChannel(ch, chunk, loops, fade_ms);
    else Mix_PlayChannel(ch, chunk, loops);
}

void AudioManager::play_voice(const std::string& rel_path, int buf) {
    if (!initialized_ || rel_path.empty()) return;
    int ch = std::clamp(buf, 0, NUM_CHANNELS - 1);
    Mix_HaltChannel(ch);
    if (active_voice_) {
        Mix_FreeChunk(active_voice_);
        active_voice_ = nullptr;
    }
    if (global_pak().is_open()) {
        std::vector<uint8_t> buf;
        if (global_pak().read_bytes(rel_path, buf) && !buf.empty()) {
            SDL_RWops* rw = SDL_RWFromConstMem(buf.data(), static_cast<int>(buf.size()));
            if (rw) active_voice_ = Mix_LoadWAV_RW(rw, 1);
        }
    }
    if (!active_voice_) {
        std::string full = asset_path(rel_path);
        active_voice_ = Mix_LoadWAV(full.c_str());
    }
    if (!active_voice_) {
        std::printf("[Audio] Voice load failed: %s\n", rel_path.c_str());
        return;
    }
    Mix_Volume(ch, to_sdl_vol(settings_.voice_vol));
    Mix_PlayChannel(ch, active_voice_, 0);
}

void AudioManager::stop_se(int buf) {
    if (!initialized_) return;
    if (buf < 0) Mix_HaltChannel(-1);
    else Mix_HaltChannel(std::clamp(buf, 0, NUM_CHANNELS - 1));
}

void AudioManager::fade_out_se(int buf, int fade_ms) {
    if (!initialized_) return;
    int ms = std::max(10, fade_ms);
    if (buf < 0) Mix_FadeOutChannel(-1, ms);
    else Mix_FadeOutChannel(std::clamp(buf, 0, NUM_CHANNELS - 1), ms);
}

void AudioManager::set_se_buf_volume(int buf, int vol_percent) {
    if (!initialized_) return;
    int ch = std::clamp(buf, 0, NUM_CHANNELS - 1);
    int base_v = (ch >= 7 && ch <= 12) ? settings_.voice_vol : settings_.se_vol;
    Mix_Volume(ch, to_sdl_vol(vol_percent * base_v / 100));
}

void AudioManager::stop_all() {
    if (!initialized_) return;
    stop_bgm();
    Mix_HaltChannel(-1);
}

bool AudioManager::is_voice_playing() const {
    if (!initialized_) return false;
    return Mix_Playing(7) != 0;
}

} // namespace ihanashi
