#pragma once

#include <SDL.h>
#include <string>
#include <vector>
#include "assets.hpp"
#include "audio.hpp"
#include "common.hpp"
#include "json.hpp"
#include "text.hpp"
#include "video.hpp"
#include "vm.hpp"

namespace ihanashi {

enum class AppScreen {
    SplashLogo,
    Title,
    ChapterSelect,
    InGame,
    PauseMenu,
    SaveLoad,
    Config,
    Backlog,
    ExtraMenu,
    CGViewer,
    TruthMenu,
    Credit,
    ChapterUnlockBanner,
    DemoNotice,
};

struct CGItem {
    std::string id;
    std::vector<std::string> graphics;
    std::string thumb;
    std::string no_graphic;
    float x = 0, y = 0, w = 228, h = 127;
};

struct TruthItem {
    std::string id;
    std::string scene;
    int page = 0;
    int req_phase = 0;
    float x = 0, y = 0, w = 228, h = 127;
    std::string thumb;
    std::string hover;
    std::string thumb_star;
    std::string hover_star;
};

class GameApp {
public:
    GameApp(SDL_Renderer* renderer, AssetManager& assets, AudioManager& audio,
            TextRenderer& text, VideoPlayer& video);

    bool init();
    // Returns false when user requests exit
    bool update(float dt, const InputState& in);
    void render();

    // Optional automated test helper (only triggered if ux0:data/IHAN00001/autotest.txt exists)
    void debug_jump_scene(const std::string& scene_id) { start_chapter(scene_id); }
    AppScreen current_screen() const { return screen_; }
    const ScriptVM& vm() const { return vm_; }

private:
    void enter_title(bool play_voice);
    void play_title_bgm();
    void play_truth_bgm();
    void start_chapter(const std::string& scene_id, bool from_truth = false, bool from_extra = false);
    void handle_vm_event(const std::string& ev);

    void update_splash(float dt, const InputState& in);
    void update_title(const InputState& in);
    void update_chapter_select(const InputState& in);
    void update_pause_menu(const InputState& in);
    void update_saveload(const InputState& in);
    void update_config(const InputState& in);
    void update_backlog(const InputState& in);
    void update_extra(const InputState& in);
    void update_cg(const InputState& in);
    void update_truth(const InputState& in);

    void render_splash();
    void render_title();
    void render_chapter_select();
    void render_pause_menu();
    void render_saveload();
    void render_config();
    void render_backlog();
    void render_extra();
    void render_cg();
    void render_truth();
    void render_credit();
    void render_banner();
    void render_demo_notice();

    SDL_Renderer* renderer_;
    AssetManager& assets_;
    AudioManager& audio_;
    TextRenderer& text_;
    VideoPlayer& video_;

    PersistentData persist_;
    ScriptVM vm_;

    AppScreen screen_ = AppScreen::SplashLogo;
    AppScreen return_screen_ = AppScreen::Title;
    bool running_ = true;

    // Splash
    float splash_t_ = 0.0f;
    bool splash_voiced_ = false;

    // Menu cursors
    int title_sel_ = 0;
    int chapter_sel_ = 0;
    bool unlock_all_debug_ = false;
    int pause_sel_ = 0;
    int extra_sel_ = 0;

    // Save/Load
    struct SlotSummaryCache {
        bool exists = false;
        std::string scene;
        std::string text;
        std::string timestamp;
    };
    void refresh_saveload_cache();
    bool saveload_is_save_ = false;
    int saveload_page_ = 0; // 0..4 (10 slots per page)
    int saveload_sel_ = 0;  // 0..9
    SlotSummaryCache slot_cache_[10];
    std::string toast_msg_;
    float toast_timer_ = 0.0f;

    // Config
    int config_sel_ = 0;

    // Backlog
    int backlog_sel_ = 0;

    // CG
    std::vector<CGItem> cg_items_;
    int cg_sel_ = 0;
    bool cg_fullscreen_ = false;
    int cg_variant_idx_ = 0;

    // Truth
    std::vector<TruthItem> truth_items_;
    std::vector<std::string> thankyou_voices_;
    int thankyou_idx_ = 0;
    int truth_page_ = 0;
    int truth_sel_ = 0;
    bool in_truth_story_ = false;
    bool in_extra_story_ = false;

    // Banner / Demo notice
    std::string banner_img_;
    float banner_t_ = 0.0f;
    std::string demo_next_scene_;
};

} // namespace ihanashi
