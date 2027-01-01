#include "video.hpp"
#include "common.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __vita__
#include <malloc.h>
#include <psp2/audioout.h>
#include <psp2/avplayer.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>
#endif

namespace ihanashi {

#ifdef __vita__
namespace {

void* av_alloc(void* /*arg*/, uint32_t align, uint32_t size) {
    if (align < 16) align = 16;
    return memalign(align, size);
}

void av_free(void* /*arg*/, void* ptr) {
    free(ptr);
}

void* av_alloc_tex(void* /*arg*/, uint32_t align, uint32_t size) {
    if (align < 256) align = 256;
    return memalign(align, size);
}

struct AvAudioCtx {
    SceAvPlayerHandle handle;
    volatile bool* running;
};

int av_audio_thread(SceSize args, void* argp) {
    AvAudioCtx ctx = *reinterpret_cast<AvAudioCtx*>(argp);
    int port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, 1024, 48000, SCE_AUDIO_OUT_MODE_STEREO);
    if (port < 0) return 0;
    int vols[2] = {SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB};
    sceAudioOutSetVolume(port, static_cast<SceAudioOutChannelFlag>(SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH), vols);

    SceAvPlayerFrameInfo frame;
    std::memset(&frame, 0, sizeof(frame));
    while (*ctx.running && sceAvPlayerIsActive(ctx.handle)) {
        if (sceAvPlayerGetAudioData(ctx.handle, &frame)) {
            if (frame.pData) {
                sceAudioOutOutput(port, frame.pData);
            }
        } else {
            sceKernelDelayThread(1000);
        }
    }
    sceAudioOutReleasePort(port);
    return 0;
}

} // namespace
#endif

VideoPlayer::~VideoPlayer() {
    shutdown();
}

bool VideoPlayer::init(SDL_Renderer* renderer) {
    renderer_ = renderer;
#ifdef __vita__
    if (sceSysmoduleIsLoaded(SCE_SYSMODULE_AVPLAYER) != SCE_SYSMODULE_LOADED) {
        if (sceSysmoduleLoadModule(SCE_SYSMODULE_AVPLAYER) >= 0) {
            av_module_loaded_ = true;
        }
    } else {
        av_module_loaded_ = true;
    }
#endif
    return true;
}

void VideoPlayer::shutdown() {
    stop_mp4();
    stop_bgmovie();
    renderer_ = nullptr;
}

bool VideoPlayer::start_mp4(const std::string& rel_path, bool skippable) {
    stop_mp4();
    mp4_skippable_ = skippable;
    std::string full = asset_path(rel_path);
#ifdef __vita__
    if (!av_module_loaded_) {
        std::printf("[Video] AVPlayer module not loaded, skipping %s\n", full.c_str());
        return false;
    }
    SceAvPlayerInitData init_data;
    std::memset(&init_data, 0, sizeof(init_data));
    init_data.memoryReplacement.allocate = av_alloc;
    init_data.memoryReplacement.deallocate = av_free;
    init_data.memoryReplacement.allocateTexture = av_alloc_tex;
    init_data.memoryReplacement.deallocateTexture = av_free;
    init_data.basePriority = 0xA0;
    init_data.numOutputVideoFrameBuffers = 2;
    init_data.autoStart = SCE_TRUE;

    SceAvPlayerHandle h = sceAvPlayerInit(&init_data);
    if (h == 0) {
        std::printf("[Video] sceAvPlayerInit failed\n");
        return false;
    }
    if (sceAvPlayerAddSource(h, full.c_str()) < 0) {
        std::printf("[Video] sceAvPlayerAddSource failed: %s\n", full.c_str());
        sceAvPlayerClose(h);
        return false;
    }
    av_handle_ = reinterpret_cast<void*>(static_cast<uintptr_t>(h));
    mp4_active_ = true;
    av_audio_run_ = true;

    AvAudioCtx ctx{h, &av_audio_run_};
    SceUID th = sceKernelCreateThread("ihanashi_av_audio", av_audio_thread, 0x10000100, 0x10000, 0, 0, nullptr);
    if (th >= 0) {
        av_thread_uid_ = static_cast<uint32_t>(th);
        sceKernelStartThread(th, sizeof(ctx), &ctx);
    }
    return true;
#else
    std::printf("[Video] Desktop stub skipping MP4: %s\n", full.c_str());
    return false;
#endif
}

void VideoPlayer::stop_mp4() {
#ifdef __vita__
    if (mp4_active_) {
        av_audio_run_ = false;
        SceAvPlayerHandle h = static_cast<SceAvPlayerHandle>(reinterpret_cast<uintptr_t>(av_handle_));
        if (h) {
            sceAvPlayerStop(h);
        }
        if (av_thread_uid_) {
            sceKernelWaitThreadEnd(static_cast<SceUID>(av_thread_uid_), nullptr, nullptr);
            sceKernelDeleteThread(static_cast<SceUID>(av_thread_uid_));
            av_thread_uid_ = 0;
        }
        if (h) {
            sceAvPlayerClose(h);
            av_handle_ = nullptr;
        }
    }
#endif
    if (yuv_tex_) {
        SDL_DestroyTexture(yuv_tex_);
        yuv_tex_ = nullptr;
    }
    vid_w_ = vid_h_ = 0;
    mp4_active_ = false;
}

bool VideoPlayer::update_and_render_mp4(float /*dt*/, bool skip_requested) {
    if (!mp4_active_) return false;
    if (skip_requested && mp4_skippable_) {
        stop_mp4();
        return false;
    }
#ifdef __vita__
    SceAvPlayerHandle h = static_cast<SceAvPlayerHandle>(reinterpret_cast<uintptr_t>(av_handle_));
    if (!h || !sceAvPlayerIsActive(h)) {
        stop_mp4();
        return false;
    }
    SceAvPlayerFrameInfo frame;
    std::memset(&frame, 0, sizeof(frame));
    if (sceAvPlayerGetVideoData(h, &frame) && frame.pData) {
        int w = static_cast<int>(frame.details.video.width);
        int h_px = static_cast<int>(frame.details.video.height);
        if (w > 0 && h_px > 0) {
            if (!yuv_tex_ || vid_w_ != w || vid_h_ != h_px) {
                if (yuv_tex_) SDL_DestroyTexture(yuv_tex_);
                yuv_tex_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_NV12, SDL_TEXTUREACCESS_STREAMING, w, h_px);
                vid_w_ = w;
                vid_h_ = h_px;
            }
            if (yuv_tex_) {
                const uint8_t* y_plane = reinterpret_cast<const uint8_t*>(frame.pData);
                const uint8_t* uv_plane = y_plane + (w * h_px);
                SDL_UpdateNVTexture(yuv_tex_, nullptr, y_plane, w, uv_plane, w);
            }
        }
    }
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    if (yuv_tex_) {
        SDL_Rect dst = {0, 0, SCREEN_W, SCREEN_H};
        SDL_RenderCopy(renderer_, yuv_tex_, nullptr, &dst);
    }
    return true;
#else
    stop_mp4();
    return false;
#endif
}

void VideoPlayer::start_bgmovie(const std::string& rel_dir, bool loop, int fps, int total_frames) {
    bgm_dir_ = rel_dir;
    bgm_loop_ = loop;
    bgm_fps_ = fps > 0 ? fps : 15;
    bgm_total_ = total_frames > 0 ? total_frames : 30;
    bgm_elapsed_ = 0.0f;
    bgm_active_ = true;
}

void VideoPlayer::stop_bgmovie() {
    bgm_active_ = false;
}

void VideoPlayer::update_bgmovie(float dt) {
    if (!bgm_active_) return;
    bgm_elapsed_ += dt;
    float dur = static_cast<float>(bgm_total_) / static_cast<float>(bgm_fps_);
    if (bgm_elapsed_ >= dur) {
        if (bgm_loop_) {
            bgm_elapsed_ = std::fmod(bgm_elapsed_, dur);
        } else {
            bgm_active_ = false;
        }
    }
}

void VideoPlayer::render_bgmovie(AssetManager& assets) {
    if (!bgm_active_ || !renderer_) return;
    int idx = static_cast<int>(bgm_elapsed_ * bgm_fps_) + 1;
    idx = std::clamp(idx, 1, bgm_total_);
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s/frame_%03d.jpg", bgm_dir_.c_str(), idx);
    TexInfo ti = assets.get_texture(buf);
    if (!ti.tex) return;
    SDL_SetTextureBlendMode(ti.tex, SDL_BLENDMODE_ADD);
    SDL_SetTextureAlphaMod(ti.tex, 210);
    SDL_Rect dst = {0, (SCREEN_H - ti.tex_h) / 2, SCREEN_W, ti.tex_h};
    SDL_RenderCopy(renderer_, ti.tex, nullptr, &dst);
    SDL_SetTextureBlendMode(ti.tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureAlphaMod(ti.tex, 255);
}

} // namespace ihanashi
