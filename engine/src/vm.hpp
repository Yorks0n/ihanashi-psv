#pragma once

#include <SDL.h>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include "assets.hpp"
#include "audio.hpp"
#include "common.hpp"
#include "json.hpp"
#include "text.hpp"
#include "video.hpp"

namespace ihanashi {

struct BacklogEntry {
    std::string speaker;
    std::string text;
    std::string voice; // optional voice path for replay
};

struct PersistentData {
    int cleared_chapter = 0; // 0:prologue, 1:akari, 2:tsumugi, 3:riru, 4:truth unlocked
    int phase_tips = 0;      // 0..9
    std::set<std::string> unlocked_cgs;
    std::set<std::string> cleared_tips;
    SystemSettings settings;

    bool load();
    bool save() const;
    void update_truth_phase();
};

struct ChoiceOption {
    std::string text;
    std::string target;
    std::string graphic;
    std::string enterimg;
    float x = 140, y = 200, w = 480, h = 60;
    std::string enterse;
    std::string clickse;
};

struct CharaState {
    std::string name;
    std::string img;
    std::string prev_img;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    bool custom_pos = false;
    bool reflect = false;
    float alpha = 1.0f;
    float target_alpha = 1.0f;
    float fade_dur = 0.0f;
    float fade_elapsed = 0.0f;
    bool removing = false;
    float cross_t = 1.0f;
    float cross_dur = 0.0f;
};

struct LayerElement {
    std::string name;
    int layer = 0;
    bool is_text = false;
    std::string img;
    std::string text;
    int font_size = 24;
    uint32_t color = 0xFFFFFF;
    int align = 0;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    float opacity = 255.0f;
    bool visible = true;

    // Active animation
    bool animating = false;
    float anim_elapsed = 0.0f;
    float anim_dur = 0.0f;
    float start_x = 0, end_x = 0;
    float start_y = 0, end_y = 0;
    float start_w = 0, end_w = 0;
    float start_h = 0, end_h = 0;
    float start_op = 255, end_op = 255;
};

struct CameraState {
    float x = 0.0f;
    float y = 0.0f;
    float zoom = 1.0f;
    bool animating = false;
    float elapsed = 0.0f;
    float dur = 0.0f;
    float sx = 0, sy = 0, sz = 1.0f;
    float ex = 0, ey = 0, ez = 1.0f;
    std::string ease = "ease";
};

struct LayerModeOverlay {
    bool active = false;
    std::string name;
    std::string mode = "screen";
    std::string img;
    uint32_t color = 0xFFFFFF;
    float alpha = 0.0f;
    float start_alpha = 0.0f;
    float target_alpha = 1.0f;
    float elapsed = 0.0f;
    float dur = 0.0f;
    bool removing = false;
};

struct VoiceConfig {
    std::string pattern; // e.g. voice/akari/akari{number}.ogg
    int number = 0;
    int buf = 7;
};

class ScriptVM {
public:
    ScriptVM(SDL_Renderer* renderer, AssetManager& assets, AudioManager& audio,
             TextRenderer& text, VideoPlayer& video, PersistentData& persist);

    bool init();
    bool start_scene(const std::string& scene_id, const std::string& label = "");
    void reset_state();

    // Update VM & animations. Returns pending system event if any ("after_akari", "truth_return", "title", etc.)
    std::string update(float dt, const InputState& in);
    void render(bool ui_hidden_overlay = false);

    // Save / Load slot (0..49)
    bool save_slot(int slot);
    bool load_slot(int slot);
    static bool read_slot_summary(int slot, std::string& out_scene, std::string& out_text, std::string& out_time);

    // Mode toggles
    bool auto_mode() const { return auto_mode_; }
    bool skip_mode() const { return skip_mode_; }
    bool ui_hidden() const { return ui_hidden_; }
    void set_auto_mode(bool v) { auto_mode_ = v; if (v) skip_mode_ = false; }
    void set_skip_mode(bool v) { skip_mode_ = v; if (v) auto_mode_ = false; }
    void toggle_ui_hidden() { ui_hidden_ = !ui_hidden_; }

    const std::deque<BacklogEntry>& backlog() const { return backlog_; }
    const std::string& current_scene_id() const { return scene_id_; }
    const std::string& current_text() const { return cur_text_; }

private:
    bool load_scene_json(const std::string& scene_id);
    void step_ops(int depth = 0);
    void schedule_lookahead();
    bool eval_condition(const std::string& exp) const;
    void layout_characters();
    void push_backlog(const std::string& speaker, const std::string& text, const std::string& voice);
    std::string resolve_voice_for_speaker(const std::string& speaker_id);
    void render_background(float qx, float qy);
    void render_characters(float qx, float qy);
    void render_layers(float qx, float qy);
    void render_overlays();
    void render_view_change();
    void render_message_box();
    void render_choices();

    SDL_Renderer* renderer_;
    AssetManager& assets_;
    AudioManager& audio_;
    TextRenderer& text_;
    VideoPlayer& video_;
    PersistentData& persist_;

    // Metadata
    minijson::Value chars_meta_;
    std::string scene_id_;
    minijson::Value scene_doc_;
    std::unordered_map<std::string, int> labels_;
    int pc_ = 0;
    int last_lookahead_pc_ = -1;
    std::string pending_event_;

    // Variables & voice state
    std::map<std::string, int> vars_;
    std::unordered_map<std::string, VoiceConfig> voconfigs_;
    bool vo_enabled_ = true;
    std::string cur_speaker_id_;
    std::string cur_speaker_name_;
    std::string last_voice_path_;

    // Background & transitions
    std::string cur_bg_;
    std::string prev_bg_;
    std::string bg_method_ = "fadeIn";
    float bg_trans_t_ = 1.0f;
    float bg_trans_dur_ = 0.0f;
    std::string cur_filter_;
    bool bg_mask_active_ = false;
    bool bg_mask_phase2_ = false;
    std::string bg_mask_color_bg_;
    std::string bg_mask_target_bg_;
    std::string bg_mask_img_;
    std::string bg_mask_mode_ = "screen";
    std::string bg_mask_method_ = "fadeIn";
    float bg_mask_elapsed_ = 0.0f;
    float bg_mask_timeb_ = 0.5f;
    float bg_mask_time_ = 1.0f;

    // Characters & foreground layers
    std::vector<CharaState> charas_;
    std::vector<LayerElement> layers_;
    bool layer_visible_[5] = {true, true, true, true, true};

    // Camera
    CameraState camera_;

    // Layermode overlays & mask
    std::vector<LayerModeOverlay> overlays_;
    bool mask_active_ = false;
    uint32_t mask_color_ = 0x000000;
    float mask_alpha_ = 0.0f;
    float mask_target_ = 0.0f;
    float mask_dur_ = 0.0f;
    float mask_elapsed_ = 0.0f;

    // Quake
    float quake_elapsed_ = 0.0f;
    float quake_dur_ = 0.0f;
    int quake_count_ = 0;
    float quake_hmax_ = 0.0f;
    float quake_vmax_ = 0.0f;
    bool loop_quake_ = false;
    float loop_quake_t_ = 0.0f;
    float loop_quake_h_ = 0.0f;
    float loop_quake_v_ = 0.0f;

    // View change transition
    bool view_active_ = false;
    std::string view_person_img_;
    float view_elapsed_ = 0.0f;
    float view_hold_ = 0.9f;

    // Message box & dialogue state
    std::string window_frame_ = "ui/image/window_small.png";
    bool full_window_ = false;
    float msg_box_alpha_ = 0.0f;
    float msg_box_target_ = 0.0f;
    float msg_box_dur_ = 0.0f;
    float msg_box_elapsed_ = 0.0f;

    float name_box_alpha_ = 0.0f;
    float name_box_target_ = 0.0f;

    std::string cur_text_;
    std::vector<RubyMark> cur_rubies_;
    int total_cps_ = 0;
    float visible_cps_f_ = 0.0f;
    int text_size_ = 32;
    uint32_t text_color_ = 0xFFFFFF;
    bool cur_nowait_ = false;
    int delay_override_ = -1;

    // Wait / blocking states
    enum class WaitState {
        None,
        Typing,
        WaitPage,
        WaitClick,
        Timer,
        AnimWait,
        Choice,
        Video,
        ViewChange,
    };
    WaitState wait_state_ = WaitState::None;
    float wait_timer_ = 0.0f;
    float timer_elapsed_ = 0.0f;
    bool wait_skippable_ = false;
    bool is_stop_locked_ = false;

    // Choices
    std::vector<ChoiceOption> choices_;
    int choice_sel_ = 0;

    // Modes & Backlog
    bool auto_mode_ = false;
    float auto_timer_ = 0.0f;
    bool skip_mode_ = false;
    bool ui_hidden_ = false;
    std::deque<BacklogEntry> backlog_;
    static constexpr size_t MAX_BACKLOG = 60;

    // Return stack (for postscript)
    std::vector<std::pair<std::string, int>> call_stack_;
};

} // namespace ihanashi
