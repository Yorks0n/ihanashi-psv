#include "ui.hpp"
#include "pak.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace ihanashi {

namespace {

bool hit_rect(const InputState& in, float x, float y, float w, float h) {
    // Respond immediately on touch_down for snappy PSV touchscreen latency
    return in.touch_down && in.touch_x >= x && in.touch_x <= x + w && in.touch_y >= y && in.touch_y <= y + h;
}

} // namespace

GameApp::GameApp(SDL_Renderer* renderer, AssetManager& assets, AudioManager& audio,
                 TextRenderer& text, VideoPlayer& video)
    : renderer_(renderer), assets_(assets), audio_(audio), text_(text), video_(video),
      vm_(renderer, assets, audio, text, video, persist_) {}

bool GameApp::init() {
    std::srand(static_cast<unsigned>(std::time(nullptr)));
    persist_.load();
    audio_.apply_settings(persist_.settings);
    // Pin frequent UI SFX in RAM so menu/button presses have zero decode latency on PSV
    audio_.preload_pinned_se("se/button_on.ogg");
    audio_.preload_pinned_se("se/ketteibutton33.ogg");
    audio_.preload_pinned_se("se/Kick05.ogg");
    vm_.init();

    // Load CG list
    minijson::Value cg_doc;
    std::string cg_txt;
    if (read_asset_text("script/cg_list.json", cg_txt) && minijson::parse_string(std::move(cg_txt), cg_doc) && cg_doc.is_array()) {
        for (const auto& c : cg_doc.a) {
            CGItem item;
            item.id = c.str("id");
            const auto& gs = c.get("graphics");
            if (gs.is_array()) {
                for (const auto& g : gs.a) if (g.is_string()) item.graphics.push_back(g.s);
            }
            item.thumb = c.str("thumb");
            item.no_graphic = c.str("no_graphic");
            item.x = static_cast<float>(c.integer("x"));
            item.y = static_cast<float>(c.integer("y"));
            item.w = static_cast<float>(c.integer("width", 228));
            item.h = static_cast<float>(c.integer("height", 127));
            cg_items_.push_back(std::move(item));
        }
    }

    // Load Truth list
    minijson::Value tr_doc;
    std::string tr_txt;
    if (read_asset_text("script/truth_list.json", tr_txt) && minijson::parse_string(std::move(tr_txt), tr_doc) && tr_doc.is_object()) {
        const auto& arr = tr_doc.get("items");
        if (arr.is_array()) {
            for (const auto& t : arr.a) {
                TruthItem it;
                it.id = t.str("id");
                it.scene = t.str("scene");
                it.page = t.integer("page", 0);
                it.req_phase = t.integer("req_phase", 0);
                it.x = static_cast<float>(t.integer("x"));
                it.y = static_cast<float>(t.integer("y"));
                it.w = static_cast<float>(t.integer("width", 228));
                it.h = static_cast<float>(t.integer("height", 127));
                it.thumb = t.str("thumb");
                it.hover = t.str("hover");
                it.thumb_star = t.str("thumb_star");
                it.hover_star = t.str("hover_star");
                truth_items_.push_back(std::move(it));
            }
        }
        const auto& tv = tr_doc.get("thankyou_voices");
        if (tv.is_array()) {
            for (const auto& v : tv.a) if (v.is_string()) thankyou_voices_.push_back(v.s);
        }
    }

    screen_ = AppScreen::SplashLogo;
    splash_t_ = 0.0f;
    splash_voiced_ = false;
    return true;
}

void GameApp::play_title_bgm() {
    if (persist_.cleared_chapter < 4) {
        audio_.play_bgm("bgm/kuuhakutoseizyaku.ogg", true);
    } else {
        audio_.play_bgm("bgm/CoffeeAndYou.ogg", true);
    }
}

void GameApp::play_truth_bgm() {
    if (persist_.phase_tips < 4) audio_.play_bgm("bgm/GlobalTech.ogg", true);
    else if (persist_.phase_tips < 6) audio_.play_bgm("bgm/Sensory_Nerve.ogg", true);
    else audio_.play_bgm("bgm/minamo.ogg", true);
}

void GameApp::enter_title(bool play_voice) {
    screen_ = AppScreen::Title;
    in_truth_story_ = false;
    in_extra_story_ = false;
    audio_.stop_se(-1);
    play_title_bgm();
    if (play_voice) {
        static const char* kTitleVoices[5] = {
            "voice/riru/riru1279.ogg",
            "voice/akari/akari1205.ogg",
            "voice/joe/joe0280.ogg",
            "voice/tsumugi/tsumugi0758.ogg",
            "voice/kiriko/kiriko0454.ogg"
        };
        audio_.play_se(kTitleVoices[std::rand() % 5], 2);
    }
}

void GameApp::start_chapter(const std::string& scene_id, bool from_truth, bool from_extra) {
    audio_.stop_all();
    vm_.reset_state();
    in_truth_story_ = from_truth;
    in_extra_story_ = from_extra;
    if (vm_.start_scene(scene_id)) {
        screen_ = AppScreen::InGame;
    } else {
        demo_next_scene_ = scene_id;
        screen_ = AppScreen::DemoNotice;
    }
}

void GameApp::handle_vm_event(const std::string& ev) {
    if (ev.rfind("demo_end:", 0) == 0) {
        demo_next_scene_ = ev.substr(9);
        screen_ = AppScreen::DemoNotice;
        return;
    }
    if (ev == "after_akari") {
        audio_.stop_all();
        if (persist_.cleared_chapter < 2) {
            persist_.cleared_chapter = 2;
            persist_.save();
            banner_img_ = "bg/system/chapter_release_higa.jpg";
            banner_t_ = 0.0f;
            audio_.play_se("se/teleport27.ogg", 1);
            screen_ = AppScreen::ChapterUnlockBanner;
            return;
        }
        enter_title(true);
    } else if (ev == "after_tsumugi") {
        audio_.stop_all();
        if (persist_.cleared_chapter < 3) {
            persist_.cleared_chapter = 3;
            persist_.save();
            banner_img_ = "bg/system/chapter_release_lilun.jpg";
            banner_t_ = 0.0f;
            audio_.play_se("se/teleport27.ogg", 1);
            screen_ = AppScreen::ChapterUnlockBanner;
            return;
        }
        enter_title(true);
    } else if (ev == "after_riru") {
        audio_.stop_all();
        if (persist_.cleared_chapter < 4) {
            persist_.cleared_chapter = 4;
            persist_.save();
            banner_img_ = "bg/system/chapter_release_truth.jpg";
            banner_t_ = 0.0f;
            audio_.play_se("se/teleport27.ogg", 1);
            screen_ = AppScreen::ChapterUnlockBanner;
            return;
        }
        enter_title(true);
    } else if (ev == "truth_return" || (ev == "return_extra" && in_truth_story_)) {
        in_truth_story_ = false;
        persist_.update_truth_phase();
        persist_.save();
        play_truth_bgm();
        screen_ = AppScreen::TruthMenu;
    } else if (ev == "return_extra" && in_extra_story_) {
        in_extra_story_ = false;
        play_title_bgm();
        screen_ = AppScreen::ExtraMenu;
    } else {
        enter_title(false);
    }
}

void GameApp::refresh_saveload_cache() {
    for (int i = 0; i < 10; ++i) {
        int slot = saveload_page_ * 10 + i;
        auto& c = slot_cache_[i];
        c.scene.clear();
        c.text.clear();
        c.timestamp.clear();
        c.exists = ScriptVM::read_slot_summary(slot, c.scene, c.text, c.timestamp);
    }
}

void GameApp::update_splash(float dt, const InputState& in) {
    splash_t_ += dt;
    if (!splash_voiced_ && splash_t_ >= 0.2f) {
        splash_voiced_ = true;
        audio_.play_se("voice/riru/riru1278.ogg", 2);
    }
    if (splash_t_ >= 3.2f || in.confirm || in.cancel || in.start || in.touch_down) {
        enter_title(true);
    }
}

void GameApp::update_title(const InputState& in) {
    if (in.up) {
        title_sel_ = (title_sel_ + 4) % 5;
        audio_.play_se("se/button_on.ogg", 1);
    } else if (in.down) {
        title_sel_ = (title_sel_ + 1) % 5;
        audio_.play_se("se/button_on.ogg", 1);
    }
    int act = -1;
    for (int i = 0; i < 5; ++i) {
        if (hit_rect(in, 0, 453.0f + i * 48.0f, 340.0f, 46.0f)) {
            title_sel_ = i;
            act = i;
            break;
        }
    }
    if (in.confirm) act = title_sel_;
    if (act >= 0) {
        audio_.play_se("se/ketteibutton33.ogg", 1);
        switch (act) {
            case 0:
                chapter_sel_ = 0;
                screen_ = AppScreen::ChapterSelect;
                break;
            case 1:
                saveload_is_save_ = false;
                return_screen_ = AppScreen::Title;
                refresh_saveload_cache();
                screen_ = AppScreen::SaveLoad;
                break;
            case 2:
                config_sel_ = 0;
                return_screen_ = AppScreen::Title;
                screen_ = AppScreen::Config;
                break;
            case 3:
                extra_sel_ = 0;
                screen_ = AppScreen::ExtraMenu;
                break;
            case 4:
                running_ = false;
                break;
        }
    }
}

void GameApp::update_chapter_select(const InputState& in) {
    if (in.select) {
        unlock_all_debug_ = !unlock_all_debug_;
        toast_msg_ = unlock_all_debug_ ? "测试模式：已临时解锁全部章节" : "已恢复按通关进度解锁";
        toast_timer_ = 2.0f;
    }
    int max_unlocked = unlock_all_debug_ ? 3 : std::min(3, persist_.cleared_chapter);
    if (in.up) {
        chapter_sel_ = (chapter_sel_ + max_unlocked) % (max_unlocked + 1);
        audio_.play_se("se/button_on.ogg", 1);
    } else if (in.down) {
        chapter_sel_ = (chapter_sel_ + 1) % (max_unlocked + 1);
        audio_.play_se("se/button_on.ogg", 1);
    }
    if (in.cancel || hit_rect(in, 1102, 20, 150, 70)) {
        audio_.play_se("se/Kick05.ogg", 1);
        screen_ = AppScreen::Title;
        return;
    }
    static const float kChapY[4] = {185.0f, 310.0f, 430.0f, 555.0f};
    static const char* kChapScenes[4] = {"akari__0", "akari__6", "tsumugi__2_1", "riru__3_0"};
    int act = -1;
    for (int i = 0; i <= max_unlocked; ++i) {
        if (hit_rect(in, 416, kChapY[i], 450, 100)) {
            chapter_sel_ = i;
            act = i;
            break;
        }
    }
    if (in.confirm) act = std::clamp(chapter_sel_, 0, max_unlocked);
    if (act >= 0) {
        audio_.play_se("se/ketteibutton33.ogg", 1);
        start_chapter(kChapScenes[act]);
    }
}

void GameApp::update_pause_menu(const InputState& in) {
    constexpr int N = 6;
    if (in.up) {
        pause_sel_ = (pause_sel_ + N - 1) % N;
        audio_.play_se("se/button_on.ogg", 1);
    } else if (in.down) {
        pause_sel_ = (pause_sel_ + 1) % N;
        audio_.play_se("se/button_on.ogg", 1);
    }
    if (in.cancel || in.triangle || in.start) {
        audio_.play_se("se/Kick05.ogg", 1);
        screen_ = AppScreen::InGame;
        return;
    }
    int act = -1;
    for (int i = 0; i < N; ++i) {
        if (hit_rect(in, 440, 175.0f + i * 68.0f, 400, 54)) {
            pause_sel_ = i;
            act = i;
            break;
        }
    }
    if (in.confirm) act = pause_sel_;
    if (act >= 0) {
        audio_.play_se("se/ketteibutton33.ogg", 1);
        switch (act) {
            case 0: screen_ = AppScreen::InGame; break;
            case 1:
                saveload_is_save_ = true;
                return_screen_ = AppScreen::PauseMenu;
                refresh_saveload_cache();
                screen_ = AppScreen::SaveLoad;
                break;
            case 2:
                saveload_is_save_ = false;
                return_screen_ = AppScreen::PauseMenu;
                refresh_saveload_cache();
                screen_ = AppScreen::SaveLoad;
                break;
            case 3:
                backlog_sel_ = std::max(0, static_cast<int>(vm_.backlog().size()) - 1);
                return_screen_ = AppScreen::PauseMenu;
                screen_ = AppScreen::Backlog;
                break;
            case 4:
                config_sel_ = 0;
                return_screen_ = AppScreen::PauseMenu;
                screen_ = AppScreen::Config;
                break;
            case 5:
                enter_title(false);
                break;
        }
    }
}

void GameApp::update_saveload(const InputState& in) {
    if (in.l_trig) {
        saveload_page_ = (saveload_page_ + 4) % 5;
        refresh_saveload_cache();
        audio_.play_se("se/button_on.ogg", 1);
    } else if (in.r_trig) {
        saveload_page_ = (saveload_page_ + 1) % 5;
        refresh_saveload_cache();
        audio_.play_se("se/button_on.ogg", 1);
    }
    if (in.up) { saveload_sel_ = (saveload_sel_ + 9) % 10; audio_.play_se("se/button_on.ogg", 1); }
    else if (in.down) { saveload_sel_ = (saveload_sel_ + 1) % 10; audio_.play_se("se/button_on.ogg", 1); }
    else if (in.left) { saveload_sel_ = (saveload_sel_ + 5) % 10; audio_.play_se("se/button_on.ogg", 1); }
    else if (in.right) { saveload_sel_ = (saveload_sel_ + 5) % 10; audio_.play_se("se/button_on.ogg", 1); }

    if (in.cancel || hit_rect(in, 1102, 20, 150, 70)) {
        audio_.play_se("se/Kick05.ogg", 1);
        screen_ = return_screen_;
        return;
    }

    int act = -1;
    for (int i = 0; i < 10; ++i) {
        int col = i / 5;
        int row = i % 5;
        float x = 90.0f + col * 560.0f;
        float y = 140.0f + row * 102.0f;
        if (hit_rect(in, x, y, 530, 88)) {
            saveload_sel_ = i;
            act = i;
            break;
        }
    }
    if (in.confirm) act = saveload_sel_;
    if (act >= 0) {
        int slot = saveload_page_ * 10 + act;
        if (saveload_is_save_) {
            if (vm_.save_slot(slot)) {
                refresh_saveload_cache();
                audio_.play_se("se/ketteibutton33.ogg", 1);
                toast_msg_ = "已保存到存档位 #" + std::to_string(slot + 1);
                toast_timer_ = 1.8f;
            }
        } else {
            if (vm_.load_slot(slot)) {
                audio_.play_se("se/ketteibutton33.ogg", 1);
                screen_ = AppScreen::InGame;
            } else {
                audio_.play_se("se/Kick05.ogg", 1);
            }
        }
    }
}

void GameApp::update_config(const InputState& in) {
    constexpr int N = 6;
    if (in.up) { config_sel_ = (config_sel_ + N - 1) % N; audio_.play_se("se/button_on.ogg", 1); }
    else if (in.down) { config_sel_ = (config_sel_ + 1) % N; audio_.play_se("se/button_on.ogg", 1); }

    int delta = (in.right ? 1 : 0) - (in.left ? 1 : 0);
    if (delta != 0) {
        auto& st = persist_.settings;
        switch (config_sel_) {
            case 0: st.bgm_vol = std::clamp(st.bgm_vol + delta * 5, 0, 100); break;
            case 1: st.se_vol = std::clamp(st.se_vol + delta * 5, 0, 100); break;
            case 2: st.voice_vol = std::clamp(st.voice_vol + delta * 5, 0, 100); break;
            case 3: st.text_speed = std::clamp(st.text_speed - delta * 5, 5, 60); break;
            case 4: st.auto_speed = std::clamp(st.auto_speed - delta * 200, 300, 3500); break;
            case 5: st.window_opacity = std::clamp(st.window_opacity + delta * 15, 80, 255); break;
        }
        audio_.apply_settings(st);
        audio_.play_se("se/button_on.ogg", 1);
    }

    if (in.cancel || hit_rect(in, 1102, 20, 150, 70)) {
        persist_.save();
        audio_.play_se("se/Kick05.ogg", 1);
        screen_ = return_screen_;
    }
}

void GameApp::update_backlog(const InputState& in) {
    const auto& log = vm_.backlog();
    int n = static_cast<int>(log.size());
    if (n > 0) {
        if (in.up) backlog_sel_ = std::max(0, backlog_sel_ - 1);
        else if (in.down) backlog_sel_ = std::min(n - 1, backlog_sel_ + 1);
        if (in.confirm && !log[backlog_sel_].voice.empty()) {
            audio_.play_voice(log[backlog_sel_].voice, 7);
        }
    }
    if (in.cancel || in.l_trig || hit_rect(in, 1102, 20, 150, 70)) {
        audio_.play_se("se/Kick05.ogg", 1);
        screen_ = return_screen_;
    }
}

void GameApp::update_extra(const InputState& in) {
    constexpr int N = 4; // CG, TRUTH, Postscript, Credit
    if (in.up) { extra_sel_ = (extra_sel_ + N - 1) % N; audio_.play_se("se/button_on.ogg", 1); }
    else if (in.down) { extra_sel_ = (extra_sel_ + 1) % N; audio_.play_se("se/button_on.ogg", 1); }

    if (in.cancel || hit_rect(in, 1102, 20, 150, 70)) {
        audio_.play_se("se/Kick05.ogg", 1);
        screen_ = AppScreen::Title;
        return;
    }

    int act = -1;
    for (int i = 0; i < N; ++i) {
        if (hit_rect(in, 440, 200.0f + i * 90.0f, 400, 68)) {
            extra_sel_ = i;
            act = i;
            break;
        }
    }
    if (in.confirm) act = extra_sel_;
    if (act >= 0) {
        audio_.play_se("se/ketteibutton33.ogg", 1);
        switch (act) {
            case 0:
                cg_sel_ = 0;
                cg_fullscreen_ = false;
                screen_ = AppScreen::CGViewer;
                break;
            case 1:
                truth_page_ = 0;
                truth_sel_ = 0;
                play_truth_bgm();
                screen_ = AppScreen::TruthMenu;
                break;
            case 2:
                start_chapter("postscript", false, true);
                break;
            case 3:
                screen_ = AppScreen::Credit;
                break;
        }
    }
}

void GameApp::update_cg(const InputState& in) {
    if (cg_fullscreen_) {
        if (in.confirm || in.touch_down) {
            const auto& item = cg_items_[cg_sel_];
            cg_variant_idx_++;
            if (cg_variant_idx_ >= static_cast<int>(item.graphics.size())) {
                cg_fullscreen_ = false;
            }
        } else if (in.cancel) {
            cg_fullscreen_ = false;
        }
        return;
    }

    int n = static_cast<int>(cg_items_.size());
    if (n > 0) {
        if (in.left) cg_sel_ = (cg_sel_ + n - 1) % n;
        else if (in.right) cg_sel_ = (cg_sel_ + 1) % n;
        else if (in.up) cg_sel_ = (cg_sel_ + n - 4) % n;
        else if (in.down) cg_sel_ = (cg_sel_ + 4) % n;
    }
    if (in.cancel || hit_rect(in, 1102, 20, 150, 70)) {
        audio_.play_se("se/Kick05.ogg", 1);
        screen_ = AppScreen::ExtraMenu;
        return;
    }
    int act = -1;
    for (int i = 0; i < n; ++i) {
        const auto& it = cg_items_[i];
        if (hit_rect(in, it.x, it.y, it.w, it.h)) { cg_sel_ = i; act = i; break; }
    }
    if (in.confirm && n > 0) act = cg_sel_;
    if (act >= 0) {
        const auto& it = cg_items_[act];
        bool unlocked = unlock_all_debug_ || persist_.unlocked_cgs.count(it.id) > 0;
        if (unlocked && !it.graphics.empty()) {
            audio_.play_se("se/ketteibutton33.ogg", 1);
            cg_variant_idx_ = 0;
            cg_fullscreen_ = true;
        }
    }
}

void GameApp::update_truth(const InputState& in) {
    if (in.l_trig || in.r_trig) {
        truth_page_ = 1 - truth_page_;
        truth_sel_ = 0;
        audio_.play_se("se/button_on.ogg", 1);
    }
    if (in.select) {
        unlock_all_debug_ = !unlock_all_debug_;
        toast_msg_ = unlock_all_debug_ ? "测试模式：已临时展开全部 TRUTH" : "已恢复按阶段解锁 TRUTH";
        toast_timer_ = 2.0f;
    }
    if (in.cancel || hit_rect(in, 1102, 20, 150, 70)) {
        audio_.play_se("se/Kick05.ogg", 1);
        play_title_bgm();
        screen_ = AppScreen::ExtraMenu;
        return;
    }
    // Pager touch
    if (hit_rect(in, 140, 130, 50, 50)) { truth_page_ = 0; truth_sel_ = 0; }
    if (hit_rect(in, 140, 190, 50, 50)) { truth_page_ = 1; truth_sel_ = 0; }

    // Thankyou easter egg button on page 1 when phaseTips >= 9
    if ((persist_.phase_tips >= 9 || unlock_all_debug_) && truth_page_ == 1 && hit_rect(in, 658, 530, 228, 127)) {
        if (!thankyou_voices_.empty()) {
            audio_.play_voice(thankyou_voices_[thankyou_idx_ % thankyou_voices_.size()], 7);
            thankyou_idx_ = (thankyou_idx_ + 1) % static_cast<int>(thankyou_voices_.size());
        }
        return;
    }

    std::vector<int> visible_idx;
    for (int i = 0; i < static_cast<int>(truth_items_.size()); ++i) {
        const auto& t = truth_items_[i];
        if (t.page == truth_page_ && (unlock_all_debug_ || persist_.phase_tips >= t.req_phase)) {
            visible_idx.push_back(i);
        }
    }
    int vn = static_cast<int>(visible_idx.size());
    if (vn > 0) {
        truth_sel_ = std::clamp(truth_sel_, 0, vn - 1);
        if (in.left) truth_sel_ = (truth_sel_ + vn - 1) % vn;
        else if (in.right) truth_sel_ = (truth_sel_ + 1) % vn;
        else if (in.up) truth_sel_ = std::max(0, truth_sel_ - 4);
        else if (in.down) truth_sel_ = std::min(vn - 1, truth_sel_ + 4);

        int chosen = -1;
        for (int k = 0; k < vn; ++k) {
            const auto& t = truth_items_[visible_idx[k]];
            if (hit_rect(in, t.x, t.y, t.w, t.h)) { truth_sel_ = k; chosen = visible_idx[k]; break; }
        }
        if (in.confirm) chosen = visible_idx[truth_sel_];
        if (chosen >= 0) {
            audio_.play_se("se/ketteibutton33.ogg", 1);
            start_chapter(truth_items_[chosen].scene, true, false);
        }
    }
}

bool GameApp::update(float dt, const InputState& in) {
    if (toast_timer_ > 0.0f) toast_timer_ = std::max(0.0f, toast_timer_ - dt);

    // Pump background async audio decode completions, idle VRAM texture uploads,
    // and pre-baked next-line dialogue textures (all <1ms budget per frame).
    audio_.update();
    if (screen_ == AppScreen::InGame) {
        assets_.pump_uploads(1);
        text_.pump_prebake(1);
    }

    switch (screen_) {
        case AppScreen::SplashLogo:
            update_splash(dt, in);
            break;
        case AppScreen::Title:
            update_title(in);
            break;
        case AppScreen::ChapterSelect:
            update_chapter_select(in);
            break;
        case AppScreen::InGame: {
            // Touch shortcuts on the original bottom-right mini buttons (instant touch_down response)
            if (!vm_.ui_hidden() && in.touch_down && in.touch_y >= 670.0f) {
                if (in.touch_x >= 820.0f && in.touch_x < 945.0f) {
                    backlog_sel_ = std::max(0, static_cast<int>(vm_.backlog().size()) - 1);
                    return_screen_ = AppScreen::InGame;
                    screen_ = AppScreen::Backlog;
                    audio_.play_se("se/ketteibutton33.ogg", 1);
                    break;
                } else if (in.touch_x >= 945.0f && in.touch_x < 1025.0f) {
                    vm_.set_auto_mode(!vm_.auto_mode());
                    audio_.play_se("se/ketteibutton33.ogg", 1);
                    break;
                } else if (in.touch_x >= 1025.0f && in.touch_x < 1100.0f) {
                    saveload_is_save_ = true;
                    return_screen_ = AppScreen::InGame;
                    refresh_saveload_cache();
                    screen_ = AppScreen::SaveLoad;
                    audio_.play_se("se/ketteibutton33.ogg", 1);
                    break;
                } else if (in.touch_x >= 1100.0f && in.touch_x < 1185.0f) {
                    saveload_is_save_ = false;
                    return_screen_ = AppScreen::InGame;
                    refresh_saveload_cache();
                    screen_ = AppScreen::SaveLoad;
                    audio_.play_se("se/ketteibutton33.ogg", 1);
                    break;
                } else if (in.touch_x >= 1185.0f) {
                    pause_sel_ = 0;
                    screen_ = AppScreen::PauseMenu;
                    audio_.play_se("se/ketteibutton33.ogg", 1);
                    break;
                }
            }
            if (in.triangle || in.start) {
                pause_sel_ = 0;
                screen_ = AppScreen::PauseMenu;
                audio_.play_se("se/button_on.ogg", 1);
                break;
            }
            if (in.l_trig) {
                backlog_sel_ = std::max(0, static_cast<int>(vm_.backlog().size()) - 1);
                return_screen_ = AppScreen::InGame;
                screen_ = AppScreen::Backlog;
                audio_.play_se("se/button_on.ogg", 1);
                break;
            }
            std::string ev = vm_.update(dt, in);
            if (!ev.empty()) handle_vm_event(ev);
            break;
        }
        case AppScreen::PauseMenu:
            update_pause_menu(in);
            break;
        case AppScreen::SaveLoad:
            update_saveload(in);
            break;
        case AppScreen::Config:
            update_config(in);
            break;
        case AppScreen::Backlog:
            update_backlog(in);
            break;
        case AppScreen::ExtraMenu:
            update_extra(in);
            break;
        case AppScreen::CGViewer:
            update_cg(in);
            break;
        case AppScreen::TruthMenu:
            update_truth(in);
            break;
        case AppScreen::Credit:
            if (in.confirm || in.cancel || in.touch_down) {
                audio_.play_se("se/Kick05.ogg", 1);
                screen_ = AppScreen::ExtraMenu;
            }
            break;
        case AppScreen::ChapterUnlockBanner:
            banner_t_ += dt;
            if (banner_t_ >= 0.8f && (in.confirm || in.cancel || in.touch_down)) {
                enter_title(true);
            }
            break;
        case AppScreen::DemoNotice:
            if (in.confirm || in.cancel || in.touch_down) {
                enter_title(false);
            }
            break;
    }
    return running_;
}

// ==================== Rendering ====================

void GameApp::render_splash() {
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    TexInfo logo = assets_.get_texture("bg/system/circle_logo.png");
    if (logo.tex) {
        float a = 1.0f;
        if (splash_t_ < 0.8f) a = splash_t_ / 0.8f;
        else if (splash_t_ > 2.4f) a = std::max(0.0f, 1.0f - (splash_t_ - 2.4f) / 0.8f);
        SDL_SetTextureAlphaMod(logo.tex, static_cast<uint8_t>(a * 255.0f));
        SDL_Rect dst = {0, 0, SCREEN_W, SCREEN_H};
        SDL_RenderCopy(renderer_, logo.tex, nullptr, &dst);
        SDL_SetTextureAlphaMod(logo.tex, 255);
    }
}

void GameApp::render_title() {
    bool cleared = persist_.cleared_chapter >= 4;
    TexInfo bg = assets_.get_texture(cleared ? "bg/system/title_bg2.png" : "bg/system/title_bg.png");
    if (bg.tex) {
        SDL_Rect dst = {0, 0, SCREEN_W, SCREEN_H};
        SDL_RenderCopy(renderer_, bg.tex, nullptr, &dst);
    }
    TexInfo mbg = assets_.get_texture("ui/image/title/title_menu_bg.png");
    if (mbg.tex) {
        SDL_Rect dst = {sx(0), sy(259), sw(static_cast<float>(mbg.logical_w)), sh(static_cast<float>(mbg.logical_h))};
        SDL_RenderCopy(renderer_, mbg.tex, nullptr, &dst);
    }
    TexInfo logo = assets_.get_texture("ui/image/title/title_logo.png");
    if (logo.tex) {
        float lx = cleared ? 600.0f : 56.0f;
        float ly = cleared ? 490.0f : 25.0f;
        SDL_Rect dst = {sx(lx), sy(ly), sw(static_cast<float>(logo.logical_w)), sh(static_cast<float>(logo.logical_h))};
        SDL_RenderCopy(renderer_, logo.tex, nullptr, &dst);
    }

    static const char* kBtns[5] = {
        "ui/image/title/title_menu_start",
        "ui/image/title/title_menu_load",
        "ui/image/title/title_menu_config",
        "ui/image/title/title_menu_extra",
        "ui/image/title/title_menu_exit",
    };
    for (int i = 0; i < 5; ++i) {
        std::string path = std::string(kBtns[i]) + (i == title_sel_ ? "__hover.png" : ".png");
        TexInfo b = assets_.get_texture(path);
        if (b.tex) {
            SDL_Rect dst = {sx(0), sy(453.0f + i * 48.0f), sw(static_cast<float>(b.logical_w)), sh(static_cast<float>(b.logical_h))};
            SDL_RenderCopy(renderer_, b.tex, nullptr, &dst);
        }
    }
    text_.draw_text("PS Vita Native Port (Scheme C)", 920, 688, 16, {240, 245, 255, 210}, true);
}

void GameApp::render_chapter_select() {
    render_title();
    TexInfo base = assets_.get_texture("ui/system/bg_base.png");
    if (base.tex) { SDL_Rect d = {0, 0, SCREEN_W, SCREEN_H}; SDL_RenderCopy(renderer_, base.tex, nullptr, &d); }
    TexInfo cbg = assets_.get_texture("ui/image/chapter/chapter_bg.png");
    if (cbg.tex) { SDL_Rect d = {0, 0, SCREEN_W, SCREEN_H}; SDL_RenderCopy(renderer_, cbg.tex, nullptr, &d); }

    TexInfo close_b = assets_.get_texture("ui/system/menu_button_close.png");
    if (close_b.tex) {
        SDL_Rect d = {sx(1102), sy(20), sw(static_cast<float>(close_b.logical_w)), sh(static_cast<float>(close_b.logical_h))};
        SDL_RenderCopy(renderer_, close_b.tex, nullptr, &d);
    }

    static const char* kChaps[4] = {
        "ui/image/chapter/chapter_prologue",
        "ui/image/chapter/chapter_akari",
        "ui/image/chapter/chapter_salesperson",
        "ui/image/chapter/chapter_lilun"
    };
    static const float kChapY[4] = {185.0f, 310.0f, 430.0f, 555.0f};
    int max_unlocked = unlock_all_debug_ ? 3 : std::min(3, persist_.cleared_chapter);
    for (int i = 0; i <= max_unlocked; ++i) {
        std::string path = std::string(kChaps[i]) + (i == chapter_sel_ ? "__hover.png" : ".png");
        TexInfo b = assets_.get_texture(path);
        if (b.tex) {
            SDL_Rect d = {sx(416), sy(kChapY[i]), sw(static_cast<float>(b.logical_w)), sh(static_cast<float>(b.logical_h))};
            SDL_RenderCopy(renderer_, b.tex, nullptr, &d);
        }
    }
    text_.draw_text("[○]开始  [×]返回  [SELECT]切换全章节解锁", 360, 680, 18, {230, 240, 255, 220}, true);
}

void GameApp::render_pause_menu() {
    vm_.render(true);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer_, 8, 16, 32, 185);
    SDL_Rect full = {0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(renderer_, &full);

    text_.draw_text("系统菜单", 0, 95, 32, {255, 255, 255, 255}, true, 1, 1280);
    static const char* kItems[6] = {"继续游戏", "保存进度", "读取进度", "对话履历 (Backlog)", "系统设置", "返回标题画面"};
    for (int i = 0; i < 6; ++i) {
        bool sel = (i == pause_sel_);
        SDL_SetRenderDrawColor(renderer_, sel ? 55 : 22, sel ? 120 : 42, sel ? 195 : 80, sel ? 235 : 185);
        SDL_Rect box = {sx(440), sy(175.0f + i * 68.0f), sw(400), sh(54)};
        SDL_RenderFillRect(renderer_, &box);
        SDL_SetRenderDrawColor(renderer_, 255, 255, 255, sel ? 240 : 100);
        SDL_RenderDrawRect(renderer_, &box);
        text_.draw_text(kItems[i], 440, 188.0f + i * 68.0f, 24, sel ? SDL_Color{255, 255, 190, 255} : SDL_Color{255, 255, 255, 255}, true, 1, 400);
    }
}

void GameApp::render_saveload() {
    SDL_SetRenderDrawColor(renderer_, 14, 24, 42, 255);
    SDL_RenderClear(renderer_);
    TexInfo bg = assets_.get_texture("ui/system/bg_base.png");
    if (bg.tex) { SDL_Rect d = {0, 0, SCREEN_W, SCREEN_H}; SDL_RenderCopy(renderer_, bg.tex, nullptr, &d); }

    std::string header = std::string(saveload_is_save_ ? "保存进度  " : "读取进度  ") +
                         "第 " + std::to_string(saveload_page_ + 1) + " / 5 页  ([L/R]翻页)";
    text_.draw_text(header, 90, 52, 28, {255, 255, 255, 255}, true);

    for (int i = 0; i < 10; ++i) {
        int slot = saveload_page_ * 10 + i;
        int col = i / 5;
        int row = i % 5;
        float x = 90.0f + col * 560.0f;
        float y = 135.0f + row * 102.0f;
        bool sel = (i == saveload_sel_);

        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer_, sel ? 50 : 20, sel ? 110 : 38, sel ? 180 : 70, 220);
        SDL_Rect box = {sx(x), sy(y), sw(530), sh(88)};
        SDL_RenderFillRect(renderer_, &box);
        SDL_SetRenderDrawColor(renderer_, 255, 255, 255, sel ? 255 : 100);
        SDL_RenderDrawRect(renderer_, &box);

        const auto& sc = slot_cache_[i];
        std::string title_line = "No." + std::to_string(slot + 1) + (sc.exists ? ("  [" + sc.timestamp + "]  " + sc.scene) : "  --- 空白存档 ---");
        text_.draw_text(title_line, x + 16, y + 10, 20, sel ? SDL_Color{255, 250, 180, 255} : SDL_Color{200, 225, 255, 255}, true);
        if (sc.exists && !sc.text.empty()) {
            std::string snippet = TextRenderer::substr_codepoints(sc.text, 0, 22);
            text_.draw_text(snippet, x + 16, y + 46, 22, {255, 255, 255, 255}, true);
        }
    }
    text_.draw_text("[○]执行  [×]返回", 960, 676, 18, {230, 240, 255, 220}, true);
}

void GameApp::render_config() {
    SDL_SetRenderDrawColor(renderer_, 14, 24, 42, 255);
    SDL_RenderClear(renderer_);
    TexInfo bg = assets_.get_texture("ui/image/config/bg_config.png");
    if (bg.tex) { SDL_Rect d = {0, 0, SCREEN_W, SCREEN_H}; SDL_RenderCopy(renderer_, bg.tex, nullptr, &d); }

    text_.draw_text("系统设置", 110, 56, 30, {255, 255, 255, 255}, true);
    const auto& st = persist_.settings;
    struct Row { const char* name; float ratio; std::string val; };
    Row rows[6] = {
        {"BGM 音量", st.bgm_vol / 100.0f, std::to_string(st.bgm_vol) + "%"},
        {"SE 音效音量", st.se_vol / 100.0f, std::to_string(st.se_vol) + "%"},
        {"语音音量", st.voice_vol / 100.0f, std::to_string(st.voice_vol) + "%"},
        {"文字显示速度", (60 - st.text_speed) / 55.0f, std::to_string(65 - st.text_speed)},
        {"自动阅读速度", (3500 - st.auto_speed) / 3200.0f, std::to_string(st.auto_speed) + "ms"},
        {"对话框透明度", (st.window_opacity - 80) / 175.0f, std::to_string(st.window_opacity * 100 / 255) + "%"},
    };
    for (int i = 0; i < 6; ++i) {
        float y = 160.0f + i * 76.0f;
        bool sel = (i == config_sel_);
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer_, sel ? 45 : 18, sel ? 105 : 34, sel ? 175 : 64, 200);
        SDL_Rect bg_r = {sx(140), sy(y), sw(1000), sh(58)};
        SDL_RenderFillRect(renderer_, &bg_r);

        text_.draw_text(rows[i].name, 170, y + 14, 24, sel ? SDL_Color{255, 255, 185, 255} : SDL_Color{255, 255, 255, 255}, true);
        // Slider bar
        SDL_Rect track = {sx(460), sy(y + 22), sw(500), sh(14)};
        SDL_SetRenderDrawColor(renderer_, 10, 20, 35, 220);
        SDL_RenderFillRect(renderer_, &track);
        SDL_Rect fill = {sx(460), sy(y + 22), sw(500.0f * std::clamp(rows[i].ratio, 0.0f, 1.0f)), sh(14)};
        SDL_SetRenderDrawColor(renderer_, sel ? 120 : 80, sel ? 215 : 170, 255, 255);
        SDL_RenderFillRect(renderer_, &fill);
        text_.draw_text(rows[i].val, 990, y + 14, 22, {255, 255, 255, 255}, true);
    }
    text_.draw_text("[←/→]调整  [×]保存并返回", 860, 672, 18, {235, 245, 255, 220}, true);
}

void GameApp::render_backlog() {
    vm_.render(true);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer_, 8, 14, 28, 225);
    SDL_Rect full = {0, 0, SCREEN_W, SCREEN_H};
    SDL_RenderFillRect(renderer_, &full);

    text_.draw_text("对话履历 (Backlog)   [↑/↓]滚动  [○]重播语音  [×/L]返回", 80, 34, 22, {220, 235, 255, 255}, true);
    const auto& log = vm_.backlog();
    int n = static_cast<int>(log.size());
    if (n == 0) {
        text_.draw_text("暂无履历记录", 0, 320, 26, {200, 200, 200, 255}, true, 1, 1280);
        return;
    }

    int start = std::max(0, backlog_sel_ - 4);
    int end = std::min(n, start + 6);
    float y = 92.0f;
    for (int i = start; i < end; ++i) {
        bool sel = (i == backlog_sel_);
        SDL_SetRenderDrawColor(renderer_, sel ? 48 : 20, sel ? 96 : 32, sel ? 160 : 58, 200);
        SDL_Rect box = {sx(80), sy(y), sw(1120), sh(90)};
        SDL_RenderFillRect(renderer_, &box);
        if (sel) {
            SDL_SetRenderDrawColor(renderer_, 255, 255, 190, 220);
            SDL_RenderDrawRect(renderer_, &box);
        }
        std::string sp = log[i].speaker.empty() ? "旁白" : log[i].speaker;
        if (!log[i].voice.empty()) sp += "  [语音♪]";
        text_.draw_text(sp, 100, y + 6, 22, {160, 220, 255, 255}, true);
        text_.draw_wrapped_static(log[i].text, 100, y + 36, 1080, 24, 6, {255, 255, 255, 255}, 2);
        y += 100.0f;
    }
}

void GameApp::render_extra() {
    render_title();
    TexInfo base = assets_.get_texture("ui/system/bg_base.png");
    if (base.tex) { SDL_Rect d = {0, 0, SCREEN_W, SCREEN_H}; SDL_RenderCopy(renderer_, base.tex, nullptr, &d); }

    text_.draw_text("鉴赏模式 (EXTRA)", 0, 96, 34, {255, 255, 255, 255}, true, 1, 1280);
    static const char* kEx[4] = {"CG 鉴赏 (GALLERY)", "TRUTH 真相词条", "作者后记 (POSTSCRIPT)", "制作人员表 (STAFF)"};
    for (int i = 0; i < 4; ++i) {
        bool sel = (i == extra_sel_);
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer_, sel ? 55 : 22, sel ? 120 : 44, sel ? 195 : 82, 225);
        SDL_Rect box = {sx(440), sy(200.0f + i * 90.0f), sw(400), sh(68)};
        SDL_RenderFillRect(renderer_, &box);
        SDL_SetRenderDrawColor(renderer_, 255, 255, 255, sel ? 255 : 110);
        SDL_RenderDrawRect(renderer_, &box);
        text_.draw_text(kEx[i], 440, 220.0f + i * 90.0f, 24, sel ? SDL_Color{255, 255, 190, 255} : SDL_Color{255, 255, 255, 255}, true, 1, 400);
    }
}

void GameApp::render_cg() {
    if (cg_fullscreen_ && cg_sel_ < static_cast<int>(cg_items_.size())) {
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
        SDL_RenderClear(renderer_);
        const auto& img = cg_items_[cg_sel_].graphics[cg_variant_idx_];
        TexInfo ti = assets_.get_texture(img);
        if (ti.tex) { SDL_Rect d = {0, 0, SCREEN_W, SCREEN_H}; SDL_RenderCopy(renderer_, ti.tex, nullptr, &d); }
        return;
    }

    render_title();
    TexInfo base = assets_.get_texture("ui/system/bg_base.png");
    if (base.tex) { SDL_Rect d = {0, 0, SCREEN_W, SCREEN_H}; SDL_RenderCopy(renderer_, base.tex, nullptr, &d); }
    TexInfo lbl = assets_.get_texture("ui/system/label_cg.png");
    if (lbl.tex) { SDL_Rect d = {0, 0, sw(static_cast<float>(lbl.logical_w)), sh(static_cast<float>(lbl.logical_h))}; SDL_RenderCopy(renderer_, lbl.tex, nullptr, &d); }

    for (int i = 0; i < static_cast<int>(cg_items_.size()); ++i) {
        const auto& it = cg_items_[i];
        bool unlocked = unlock_all_debug_ || persist_.unlocked_cgs.count(it.id) > 0;
        TexInfo ti = assets_.get_texture(unlocked ? it.thumb : it.no_graphic);
        SDL_Rect d = {sx(it.x), sy(it.y), sw(it.w), sh(it.h)};
        if (ti.tex) SDL_RenderCopy(renderer_, ti.tex, nullptr, &d);
        if (i == cg_sel_) {
            SDL_SetRenderDrawColor(renderer_, 255, 240, 120, 255);
            SDL_RenderDrawRect(renderer_, &d);
        }
    }
}

void GameApp::render_truth() {
    render_title();
    TexInfo base = assets_.get_texture("ui/system/bg_base.png");
    if (base.tex) { SDL_Rect d = {0, 0, SCREEN_W, SCREEN_H}; SDL_RenderCopy(renderer_, base.tex, nullptr, &d); }
    TexInfo lbl = assets_.get_texture("ui/system/label_truth.png");
    if (lbl.tex) { SDL_Rect d = {0, 0, sw(static_cast<float>(lbl.logical_w)), sh(static_cast<float>(lbl.logical_h))}; SDL_RenderCopy(renderer_, lbl.tex, nullptr, &d); }

    // Pager icons
    TexInfo p1 = assets_.get_texture(truth_page_ == 0 ? "ui/image/ui/pager_1__selected.png" : "ui/image/ui/pager_1.png");
    TexInfo p2 = assets_.get_texture(truth_page_ == 1 ? "ui/image/ui/pager_2__selected.png" : "ui/image/ui/pager_2.png");
    if (p1.tex) { SDL_Rect d = {sx(140), sy(130), sw(static_cast<float>(p1.logical_w)), sh(static_cast<float>(p1.logical_h))}; SDL_RenderCopy(renderer_, p1.tex, nullptr, &d); }
    if (p2.tex) { SDL_Rect d = {sx(140), sy(190), sw(static_cast<float>(p2.logical_w)), sh(static_cast<float>(p2.logical_h))}; SDL_RenderCopy(renderer_, p2.tex, nullptr, &d); }

    std::vector<int> visible_idx;
    for (int i = 0; i < static_cast<int>(truth_items_.size()); ++i) {
        const auto& t = truth_items_[i];
        if (t.page == truth_page_ && (unlock_all_debug_ || persist_.phase_tips >= t.req_phase)) {
            visible_idx.push_back(i);
        }
    }
    for (int k = 0; k < static_cast<int>(visible_idx.size()); ++k) {
        const auto& t = truth_items_[visible_idx[k]];
        bool cleared = persist_.cleared_tips.count(t.id) > 0;
        bool sel = (k == truth_sel_);
        std::string path = cleared ? (sel ? t.hover_star : t.thumb_star) : (sel ? t.hover : t.thumb);
        TexInfo ti = assets_.get_texture(path);
        SDL_Rect d = {sx(t.x), sy(t.y), sw(t.w), sh(t.h)};
        if (ti.tex) SDL_RenderCopy(renderer_, ti.tex, nullptr, &d);
    }

    if ((persist_.phase_tips >= 9 || unlock_all_debug_) && truth_page_ == 1) {
        TexInfo tfp = assets_.get_texture("ui/image/title/tfp.png");
        if (tfp.tex) {
            SDL_Rect d = {sx(658), sy(530), sw(static_cast<float>(tfp.logical_w)), sh(static_cast<float>(tfp.logical_h))};
            SDL_RenderCopy(renderer_, tfp.tex, nullptr, &d);
        }
    }
    text_.draw_text("[L/R]翻页  [○]阅读  [SELECT]测试解锁  [×]返回", 240, 680, 18, {230, 240, 255, 220}, true);
}

void GameApp::render_credit() {
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    TexInfo cr = assets_.get_texture("ui/image/title/credit.png");
    if (cr.tex) { SDL_Rect d = {0, 0, SCREEN_W, SCREEN_H}; SDL_RenderCopy(renderer_, cr.tex, nullptr, &d); }
}

void GameApp::render_banner() {
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    TexInfo b = assets_.get_texture(banner_img_);
    if (b.tex) { SDL_Rect d = {0, 0, SCREEN_W, SCREEN_H}; SDL_RenderCopy(renderer_, b.tex, nullptr, &d); }
}

void GameApp::render_demo_notice() {
    SDL_SetRenderDrawColor(renderer_, 12, 22, 38, 255);
    SDL_RenderClear(renderer_);
    text_.draw_text("试玩章节播放完毕！", 0, 240, 34, {255, 245, 180, 255}, true, 1, 1280);
    text_.draw_text("下一场景 (" + demo_next_scene_ + ") 尚未包含在当前 Demo 包中。", 0, 315, 24, {255, 255, 255, 255}, true, 1, 1280);
    text_.draw_text("按 ○ 键返回标题画面", 0, 390, 22, {180, 220, 255, 255}, true, 1, 1280);
}

void GameApp::render() {
    switch (screen_) {
        case AppScreen::SplashLogo: render_splash(); break;
        case AppScreen::Title: render_title(); break;
        case AppScreen::ChapterSelect: render_chapter_select(); break;
        case AppScreen::InGame: vm_.render(false); break;
        case AppScreen::PauseMenu: render_pause_menu(); break;
        case AppScreen::SaveLoad: render_saveload(); break;
        case AppScreen::Config: render_config(); break;
        case AppScreen::Backlog: render_backlog(); break;
        case AppScreen::ExtraMenu: render_extra(); break;
        case AppScreen::CGViewer: render_cg(); break;
        case AppScreen::TruthMenu: render_truth(); break;
        case AppScreen::Credit: render_credit(); break;
        case AppScreen::ChapterUnlockBanner: render_banner(); break;
        case AppScreen::DemoNotice: render_demo_notice(); break;
    }

    if (toast_timer_ > 0.0f && !toast_msg_.empty()) {
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 190);
        SDL_Rect box = {sx(340), sy(24), sw(600), sh(46)};
        SDL_RenderFillRect(renderer_, &box);
        text_.draw_text(toast_msg_, 340, 34, 20, {255, 250, 180, 255}, true, 1, 600);
    }
}

} // namespace ihanashi
