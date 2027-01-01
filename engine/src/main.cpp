#include <SDL.h>
#include <SDL_image.h>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>
#include "assets.hpp"
#include "audio.hpp"
#include "common.hpp"
#include "pak.hpp"
#include "text.hpp"
#include "ui.hpp"
#include "video.hpp"

#ifdef __vita__
#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/power.h>
#include <psp2/touch.h>
// Request generous newlib heap (192 MB) for comfortable CJK font + texture/audio caches
unsigned int _newlib_heap_size_user = 192 * 1024 * 1024;
#endif

int main(int argc, char* argv[]) {
    using namespace ihanashi;

#ifdef __vita__
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
#endif

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) < 0) {
        std::printf("[Main] SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    int img_flags = IMG_INIT_PNG | IMG_INIT_JPG;
    if ((IMG_Init(img_flags) & img_flags) != img_flags) {
        std::printf("[Main] IMG_Init warning: %s\n", IMG_GetError());
    }

    SDL_Window* window = SDL_CreateWindow(
        "传述之魔女",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        SCREEN_W, SCREEN_H,
        SDL_WINDOW_SHOWN
    );
    if (!window) {
        std::printf("[Main] SDL_CreateWindow failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Renderer* renderer = SDL_CreateRenderer(
        window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC
    );
    if (!renderer) {
        renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!renderer) {
        std::printf("[Main] SDL_CreateRenderer failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");

    // Detect external data pack (ux0:data/IHAN00001/assets/) or bundled app0:/assets/
    init_asset_root();
    std::printf("[Main] Asset root: %s\n", asset_root().c_str());

    // Open packed assets archive if present (falls back cleanly to loose files if absent)
    bool pak_ok = global_pak().open(asset_path("assets.pak"));
    if (!pak_ok && !file_exists(asset_path("script/chars.json"))) {
        std::printf("[Main] ERROR: Game assets not found under %s or app0:/assets/\n", asset_root().c_str());
        SDL_ShowSimpleMessageBox(
            SDL_MESSAGEBOX_ERROR,
            "Missing Game Data",
            "Game assets were not found.\n\n"
            "Please copy the data pack (assets.pak, font/game.ttc, video/*.mp4) to:\n"
            "ux0:data/IHAN00001/assets/",
            window
        );
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        IMG_Quit();
        SDL_Quit();
#ifdef __vita__
        sceKernelExitProcess(1);
#endif
        return 1;
    }

    AssetManager assets;
    assets.init(renderer);

    SystemSettings default_settings;
    AudioManager audio;
    audio.init(default_settings);

    TextRenderer text;
    if (!text.init(renderer)) {
        std::printf("[Main] TextRenderer init failed!\n");
    }

    VideoPlayer video;
    video.init(renderer);

    GameApp app(renderer, assets, audio, text, video);
    app.init();

    // Optional automated Vita3K test driver (inactive unless ux0:data/IHAN00001/autotest.txt exists)
    bool autotest = false;
    std::vector<std::string> test_scenes;
    {
        std::ifstream tf(save_dir() + "/autotest.txt");
        if (tf) {
            autotest = true;
            std::string line;
            while (std::getline(tf, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
                if (!line.empty()) test_scenes.push_back(line);
            }
        }
    }
    int test_frame = 0;
    int test_stage = 0;
    int test_shot_idx = 0;

    auto save_screenshot = [&](const std::string& name) {
        ensure_save_dir();
        SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, SCREEN_W, SCREEN_H, 32, SDL_PIXELFORMAT_ARGB8888);
        if (!surf) return;
        // Flush GXM swapchain + Vita3K GPU->CPU readback queue cleanly so every shot is exact & non-black
        for (int f = 0; f < 4; ++f) {
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
            app.render();
            SDL_RenderPresent(renderer);
            SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, surf->pixels, surf->pitch);
        }
        std::string outp = save_dir() + "/" + name + ".bmp";
        SDL_SaveBMP(surf, outp.c_str());
        std::printf("[AutoTest] Saved screenshot: %s\n", outp.c_str());
        SDL_FreeSurface(surf);
    };

    InputState input;
    uint32_t prev_ticks = SDL_GetTicks();

#ifdef __vita__
    uint32_t prev_buttons = 0;
    bool prev_touch = false;
#endif

    bool running = true;
    while (running) {
        uint32_t now = SDL_GetTicks();
        float dt = (now - prev_ticks) / 1000.0f;
        prev_ticks = now;
        if (dt > 0.1f) dt = 0.1f;

        input.clear_edges();

        // Pump SDL events (works on desktop + handles system quit/touch fallback)
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                running = false;
            } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                switch (ev.key.keysym.sym) {
                    case SDLK_RETURN:
                    case SDLK_SPACE:
                    case SDLK_z: input.confirm = true; break;
                    case SDLK_ESCAPE:
                    case SDLK_x: input.cancel = true; break;
                    case SDLK_m: input.triangle = true; break;
                    case SDLK_h: input.square = true; break;
                    case SDLK_l: input.l_trig = true; break;
                    case SDLK_r: input.r_trig = true; break;
                    case SDLK_a: input.select = true; break;
                    case SDLK_UP: input.up = true; break;
                    case SDLK_DOWN: input.down = true; break;
                    case SDLK_LEFT: input.left = true; break;
                    case SDLK_RIGHT: input.right = true; break;
                    default: break;
                }
            } else if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
                input.touch_down = true;
                input.touch_x = ev.button.x / SCALE_X;
                input.touch_y = ev.button.y / SCALE_Y;
            } else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) {
                input.touch_up = true;
                input.touch_x = ev.button.x / SCALE_X;
                input.touch_y = ev.button.y / SCALE_Y;
            }
        }

#ifdef __vita__
        // Direct PSV hardware polling for crisp zero-latency input on real hardware & Vita3K
        SceCtrlData pad;
        if (sceCtrlPeekBufferPositive(0, &pad, 1) >= 0) {
            uint32_t cur = pad.buttons;
            uint32_t pressed = cur & (~prev_buttons);
            prev_buttons = cur;

            // Standard JP/Asian PS Vita layout: Circle = Confirm/Advance, Cross = Cancel/Back
            if (pressed & SCE_CTRL_CIRCLE)   input.confirm = true;
            if (pressed & SCE_CTRL_CROSS)    input.cancel = true;
            if (pressed & SCE_CTRL_TRIANGLE) input.triangle = true;
            if (pressed & SCE_CTRL_SQUARE)   input.square = true;
            if (pressed & SCE_CTRL_LTRIGGER) input.l_trig = true;
            if (pressed & SCE_CTRL_RTRIGGER) input.r_trig = true;
            input.r_held = (cur & SCE_CTRL_RTRIGGER) != 0;
            if (pressed & SCE_CTRL_SELECT)   input.select = true;
            if (pressed & SCE_CTRL_START)    input.start = true;
            if (pressed & SCE_CTRL_UP)       input.up = true;
            if (pressed & SCE_CTRL_DOWN)     input.down = true;
            if (pressed & SCE_CTRL_LEFT)     input.left = true;
            if (pressed & SCE_CTRL_RIGHT)    input.right = true;
        }

        SceTouchData touch;
        if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1) >= 0) {
            bool cur_touch = touch.reportNum > 0;
            if (cur_touch) {
                // Front touch panel reports 1920x1088
                input.touch_x = (touch.report[0].x / 1920.0f) * LOGICAL_W;
                input.touch_y = (touch.report[0].y / 1088.0f) * LOGICAL_H;
                if (!prev_touch) input.touch_down = true;
                input.touch_held = true;
            } else {
                if (prev_touch) input.touch_up = true;
                input.touch_held = false;
            }
            prev_touch = cur_touch;
        }
#endif

        std::string pending_shot;
        if (autotest) {
            ++test_frame;
            if (test_frame == 20) input.confirm = true;
            if (test_frame == 90) {
                pending_shot = "shot_00_title";
            } else if (test_frame == 95) {
                if (!test_scenes.empty()) {
                    app.debug_jump_scene(test_scenes[0]);
                    test_stage = 0;
                } else {
                    running = false;
                }
            }
            if (test_frame > 100 && !test_scenes.empty()) {
                int rel = test_frame - 100;
                int per_scene = 150;
                int idx = rel / per_scene;
                int local = rel % per_scene;
                if (idx >= static_cast<int>(test_scenes.size())) {
                    running = false;
                } else {
                    if (idx != test_stage) {
                        test_stage = idx;
                        app.debug_jump_scene(test_scenes[idx]);
                    }
                    if (local < 130 && local % 8 == 4) input.confirm = true;
                    if (local == 145) {
                        char nm[64];
                        std::snprintf(nm, sizeof(nm), "shot_%02d_%s", ++test_shot_idx, test_scenes[idx].c_str());
                        pending_shot = nm;
                    }
                }
            }
        }

        if (!app.update(dt, input)) {
            running = false;
            break;
        }

        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        app.render();
        SDL_RenderPresent(renderer);
        if (!pending_shot.empty()) {
            save_screenshot(pending_shot);
        }
    }

    video.shutdown();
    text.shutdown();
    audio.shutdown();
    assets.shutdown();
    global_pak().close();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    IMG_Quit();
    SDL_Quit();

#ifdef __vita__
    sceKernelExitProcess(0);
#endif
    return 0;
}
