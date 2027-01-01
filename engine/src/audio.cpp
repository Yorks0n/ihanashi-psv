#include "audio.hpp"
#include "pak.hpp"
#include <algorithm>
#include <cstdio>
#include <vector>

namespace ihanashi {

namespace {

Mix_Chunk* decode_chunk_with_fp(std::FILE* pak_fp, const std::string& rel_path, std::vector<uint8_t>& scratch) {
    Mix_Chunk* chunk = nullptr;
    if (global_pak().is_open()) {
        bool ok = pak_fp ? global_pak().read_bytes_with_fp(pak_fp, rel_path, scratch)
                         : global_pak().read_bytes(rel_path, scratch);
        if (ok && !scratch.empty()) {
            SDL_RWops* rw = SDL_RWFromConstMem(scratch.data(), static_cast<int>(scratch.size()));
            if (rw) chunk = Mix_LoadWAV_RW(rw, 1);
        }
    }
    if (!chunk) {
        std::string full = asset_path(rel_path);
        chunk = Mix_LoadWAV(full.c_str());
    }
    return chunk;
}

bool is_chunk_in_use(Mix_Chunk* c, int num_channels) {
    if (!c) return false;
    for (int ch = 0; ch < num_channels; ++ch) {
        if (Mix_Playing(ch) && Mix_GetChunk(ch) == c) {
            return true;
        }
    }
    return false;
}

} // namespace

AudioManager::~AudioManager() {
    shutdown();
}

int AudioManager::to_sdl_vol(int percent) const {
    percent = std::clamp(percent, 0, 100);
    return (percent * MIX_MAX_VOLUME) / 100;
}

int SDLCALL AudioManager::worker_entry(void* data) {
    static_cast<AudioManager*>(data)->worker_loop();
    return 0;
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

    mtx_ = SDL_CreateMutex();
    cv_ = SDL_CreateCond();
    stop_worker_ = false;
    if (mtx_ && cv_) {
        worker_ = SDL_CreateThreadWithStackSize(AudioManager::worker_entry, "AudioPrefetch", 256 * 1024, this);
    }
    return true;
}

void AudioManager::shutdown() {
    if (!initialized_) return;

    if (mtx_ && cv_ && worker_) {
        SDL_LockMutex(mtx_);
        stop_worker_ = true;
        SDL_CondBroadcast(cv_);
        SDL_UnlockMutex(mtx_);
        SDL_WaitThread(worker_, nullptr);
        worker_ = nullptr;
    }

    stop_all();

    if (mtx_) SDL_LockMutex(mtx_);
    for (auto& cj : completed_) {
        if (cj.chunk) Mix_FreeChunk(cj.chunk);
    }
    completed_.clear();
    prefetch_queue_.clear();
    in_flight_.clear();
    has_pending_play_ = false;
    if (mtx_) SDL_UnlockMutex(mtx_);

    if (cv_) { SDL_DestroyCond(cv_); cv_ = nullptr; }
    if (mtx_) { SDL_DestroyMutex(mtx_); mtx_ = nullptr; }

    drain_deferred_frees(true);

    for (auto& n : voice_lru_) {
        if (n.chunk) Mix_FreeChunk(n.chunk);
    }
    voice_lru_.clear();
    voice_idx_.clear();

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

void AudioManager::worker_loop() {
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
    std::FILE* pak_fp = global_pak().open_raw_fp();
    std::vector<uint8_t> scratch;
    scratch.reserve(96 * 1024);

    while (true) {
        Job job;
        bool got_job = false;
        uint64_t latest_gen = 0;

        SDL_LockMutex(mtx_);
        while (!stop_worker_ && !has_pending_play_ && prefetch_queue_.empty()) {
            SDL_CondWait(cv_, mtx_);
        }
        if (stop_worker_) {
            SDL_UnlockMutex(mtx_);
            break;
        }
        if (has_pending_play_) {
            job = std::move(pending_play_job_);
            has_pending_play_ = false;
            got_job = true;
        } else if (!prefetch_queue_.empty()) {
            job = std::move(prefetch_queue_.front());
            prefetch_queue_.pop_front();
            got_job = true;
        }
        latest_gen = voice_gen_;
        SDL_UnlockMutex(mtx_);

        if (!got_job || job.path.empty()) continue;

        // Skip obsolete immediate voice requests immediately without wasting CPU
        if (job.play_now && job.gen != latest_gen) {
            continue;
        }

        Mix_Chunk* chunk = decode_chunk_with_fp(pak_fp, job.path, scratch);

        SDL_LockMutex(mtx_);
        if (!job.play_now) {
            in_flight_.erase(job.path);
        }
        if (chunk) {
            completed_.push_back({std::move(job.path), chunk, job.is_voice, job.play_now, job.buf, job.gen});
        } else if (job.play_now && job.gen == active_voice_pending_gen_) {
            active_voice_pending_gen_ = 0;
        }
        SDL_UnlockMutex(mtx_);
    }

    if (pak_fp) {
        std::fclose(pak_fp);
    }
}

void AudioManager::drain_deferred_frees(bool force) {
    size_t out = 0;
    for (size_t i = 0; i < deferred_free_.size(); ++i) {
        Mix_Chunk* c = deferred_free_[i];
        if (!c) continue;
        if (force || !is_chunk_in_use(c, NUM_CHANNELS)) {
            Mix_FreeChunk(c);
        } else {
            deferred_free_[out++] = c;
        }
    }
    deferred_free_.resize(out);
}

void AudioManager::cache_voice_chunk(const std::string& rel_path, Mix_Chunk* chunk) {
    if (!chunk) return;
    auto it = voice_idx_.find(rel_path);
    if (it != voice_idx_.end()) {
        voice_lru_.splice(voice_lru_.begin(), voice_lru_, it->second);
        if (it->second->chunk != chunk) {
            deferred_free_.push_back(chunk);
        }
        return;
    }
    while (voice_lru_.size() >= MAX_VOICE_CACHE) {
        auto& back = voice_lru_.back();
        if (back.chunk) {
            if (is_chunk_in_use(back.chunk, NUM_CHANNELS)) {
                deferred_free_.push_back(back.chunk);
            } else {
                Mix_FreeChunk(back.chunk);
            }
        }
        voice_idx_.erase(back.key);
        voice_lru_.pop_back();
    }
    voice_lru_.push_front({rel_path, chunk});
    voice_idx_[rel_path] = voice_lru_.begin();
}

void AudioManager::cache_se_chunk(const std::string& rel_path, Mix_Chunk* chunk) {
    if (!chunk) return;
    if (pinned_chunks_.count(rel_path)) {
        Mix_FreeChunk(chunk);
        return;
    }
    auto it = chunk_idx_.find(rel_path);
    if (it != chunk_idx_.end()) {
        chunk_lru_.splice(chunk_lru_.begin(), chunk_lru_, it->second);
        if (it->second->chunk != chunk) {
            deferred_free_.push_back(chunk);
        }
        return;
    }
    while (chunk_lru_.size() >= MAX_CHUNKS) {
        auto& back = chunk_lru_.back();
        if (back.chunk) {
            if (is_chunk_in_use(back.chunk, NUM_CHANNELS)) {
                deferred_free_.push_back(back.chunk);
            } else {
                Mix_FreeChunk(back.chunk);
            }
        }
        chunk_idx_.erase(back.key);
        chunk_lru_.pop_back();
    }
    chunk_lru_.push_front({rel_path, chunk});
    chunk_idx_[rel_path] = chunk_lru_.begin();
}

Mix_Chunk* AudioManager::find_voice_cached(const std::string& rel_path) {
    auto it = voice_idx_.find(rel_path);
    if (it == voice_idx_.end()) return nullptr;
    voice_lru_.splice(voice_lru_.begin(), voice_lru_, it->second);
    return it->second->chunk;
}

void AudioManager::play_voice_chunk_now(Mix_Chunk* chunk, int buf) {
    if (!chunk) return;
    int ch = std::clamp(buf, 0, NUM_CHANNELS - 1);
    Mix_HaltChannel(ch);
    Mix_Volume(ch, to_sdl_vol(settings_.voice_vol));
    Mix_PlayChannel(ch, chunk, 0);
}

void AudioManager::update() {
    if (!initialized_) return;

    std::vector<CompletedJob> done;
    if (mtx_) {
        SDL_LockMutex(mtx_);
        if (!completed_.empty()) {
            done.swap(completed_);
        }
        SDL_UnlockMutex(mtx_);
    }

    for (auto& cj : done) {
        if (!cj.chunk) continue;
        if (cj.is_voice) {
            cache_voice_chunk(cj.path, cj.chunk);
            if (cj.play_now && cj.gen == voice_gen_) {
                Mix_Chunk* cached = find_voice_cached(cj.path);
                if (cached) play_voice_chunk_now(cached, cj.buf);
                active_voice_pending_gen_ = 0;
            }
        } else {
            cache_se_chunk(cj.path, cj.chunk);
        }
    }

    if (!deferred_free_.empty()) {
        drain_deferred_frees(false);
    }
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
    std::vector<uint8_t> scratch;
    Mix_Chunk* chunk = decode_chunk_with_fp(nullptr, rel_path, scratch);
    if (chunk) {
        pinned_chunks_[rel_path] = chunk;
    }
}

void AudioManager::prefetch_se(const std::string& rel_path) {
    if (!initialized_ || !worker_ || !mtx_ || !cv_ || rel_path.empty()) return;
    if (pinned_chunks_.count(rel_path) || chunk_idx_.count(rel_path)) return;
    SDL_LockMutex(mtx_);
    if (!in_flight_.count(rel_path) && prefetch_queue_.size() < MAX_PREFETCH_QUEUE) {
        in_flight_.insert(rel_path);
        prefetch_queue_.push_back({rel_path, false, false, 0, 0});
        SDL_CondSignal(cv_);
    }
    SDL_UnlockMutex(mtx_);
}

void AudioManager::prefetch_voice(const std::string& rel_path) {
    if (!initialized_ || !worker_ || !mtx_ || !cv_ || rel_path.empty()) return;
    if (voice_idx_.count(rel_path)) return;
    SDL_LockMutex(mtx_);
    if (!in_flight_.count(rel_path) && prefetch_queue_.size() < MAX_PREFETCH_QUEUE) {
        in_flight_.insert(rel_path);
        prefetch_queue_.push_back({rel_path, true, false, 7, 0});
        SDL_CondSignal(cv_);
    }
    SDL_UnlockMutex(mtx_);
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
    update();
    it = chunk_idx_.find(rel_path);
    if (it != chunk_idx_.end()) {
        chunk_lru_.splice(chunk_lru_.begin(), chunk_lru_, it->second);
        return it->second->chunk;
    }
    std::vector<uint8_t> scratch;
    Mix_Chunk* chunk = decode_chunk_with_fp(nullptr, rel_path, scratch);
    if (!chunk) {
        std::printf("[Audio] Mix_LoadWAV failed: %s (%s)\n", rel_path.c_str(), Mix_GetError());
        return nullptr;
    }
    cache_se_chunk(rel_path, chunk);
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
    ++voice_gen_;

    if (Mix_Chunk* cached = find_voice_cached(rel_path)) {
        active_voice_pending_gen_ = 0;
        if (mtx_) {
            SDL_LockMutex(mtx_);
            has_pending_play_ = false;
            SDL_UnlockMutex(mtx_);
        }
        play_voice_chunk_now(cached, ch);
        return;
    }

    update();
    if (Mix_Chunk* cached = find_voice_cached(rel_path)) {
        active_voice_pending_gen_ = 0;
        if (mtx_) {
            SDL_LockMutex(mtx_);
            has_pending_play_ = false;
            SDL_UnlockMutex(mtx_);
        }
        play_voice_chunk_now(cached, ch);
        return;
    }

    if (worker_ && mtx_ && cv_) {
        active_voice_pending_gen_ = voice_gen_;
        SDL_LockMutex(mtx_);
        pending_play_job_ = {rel_path, true, true, ch, voice_gen_};
        has_pending_play_ = true;
        SDL_CondSignal(cv_);
        SDL_UnlockMutex(mtx_);
    } else {
        std::vector<uint8_t> scratch;
        Mix_Chunk* chunk = decode_chunk_with_fp(nullptr, rel_path, scratch);
        if (chunk) {
            cache_voice_chunk(rel_path, chunk);
            play_voice_chunk_now(chunk, ch);
        }
    }
}

void AudioManager::stop_se(int buf) {
    if (!initialized_) return;
    if (buf < 0) {
        Mix_HaltChannel(-1);
        ++voice_gen_;
        active_voice_pending_gen_ = 0;
        if (mtx_) {
            SDL_LockMutex(mtx_);
            has_pending_play_ = false;
            SDL_UnlockMutex(mtx_);
        }
    } else {
        int ch = std::clamp(buf, 0, NUM_CHANNELS - 1);
        Mix_HaltChannel(ch);
        if (ch == 7) {
            ++voice_gen_;
            active_voice_pending_gen_ = 0;
            if (mtx_) {
                SDL_LockMutex(mtx_);
                has_pending_play_ = false;
                SDL_UnlockMutex(mtx_);
            }
        }
    }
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
    ++voice_gen_;
    active_voice_pending_gen_ = 0;
    if (mtx_) {
        SDL_LockMutex(mtx_);
        has_pending_play_ = false;
        SDL_UnlockMutex(mtx_);
    }
}

bool AudioManager::is_voice_playing() const {
    if (!initialized_) return false;
    return Mix_Playing(7) != 0 || (active_voice_pending_gen_ != 0 && active_voice_pending_gen_ == voice_gen_);
}

} // namespace ihanashi
