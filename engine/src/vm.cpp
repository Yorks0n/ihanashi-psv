#include "vm.hpp"
#include "pak.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace ihanashi {

// ==================== PersistentData ====================

bool PersistentData::load() {
    minijson::Value doc;
    if (!minijson::parse_file(save_dir() + "/system.json", doc)) {
        return false;
    }
    cleared_chapter = doc.integer("cleared_chapter", 0);
    phase_tips = doc.integer("phase_tips", 0);
    unlocked_cgs.clear();
    const auto& cgs = doc.get("unlocked_cgs");
    if (cgs.is_array()) {
        for (const auto& v : cgs.a) if (v.is_string()) unlocked_cgs.insert(v.s);
    }
    cleared_tips.clear();
    const auto& tips = doc.get("cleared_tips");
    if (tips.is_array()) {
        for (const auto& v : tips.a) if (v.is_string()) cleared_tips.insert(v.s);
    }
    const auto& st = doc.get("settings");
    if (st.is_object()) {
        settings.bgm_vol = st.integer("bgm_vol", 40);
        settings.se_vol = st.integer("se_vol", 40);
        settings.voice_vol = st.integer("voice_vol", 50);
        settings.text_speed = st.integer("text_speed", 25);
        settings.auto_speed = st.integer("auto_speed", 1300);
        settings.window_opacity = st.integer("window_opacity", 220);
    }
    return true;
}

bool PersistentData::save() const {
    ensure_save_dir();
    minijson::Value doc = minijson::Value::object();
    doc["cleared_chapter"] = cleared_chapter;
    doc["phase_tips"] = phase_tips;
    minijson::Value cgs = minijson::Value::array();
    for (const auto& s : unlocked_cgs) cgs.push_back(s);
    doc["unlocked_cgs"] = std::move(cgs);
    minijson::Value tips = minijson::Value::array();
    for (const auto& s : cleared_tips) tips.push_back(s);
    doc["cleared_tips"] = std::move(tips);
    minijson::Value st = minijson::Value::object();
    st["bgm_vol"] = settings.bgm_vol;
    st["se_vol"] = settings.se_vol;
    st["voice_vol"] = settings.voice_vol;
    st["text_speed"] = settings.text_speed;
    st["auto_speed"] = settings.auto_speed;
    st["window_opacity"] = settings.window_opacity;
    doc["settings"] = std::move(st);
    return minijson::write_file(save_dir() + "/system.json", doc);
}

void PersistentData::update_truth_phase() {
    auto has_all = [&](std::initializer_list<const char*> reqs) {
        for (const char* r : reqs) {
            if (cleared_tips.find(r) == cleared_tips.end()) return false;
        }
        return true;
    };
    if (phase_tips == 0 && has_all({"a_1", "a_2", "a_3", "a_4", "a_5"})) phase_tips = 1;
    if (phase_tips == 1 && has_all({"f_5", "f_2", "b_2", "b_3"})) phase_tips = 2;
    if (phase_tips == 2 && has_all({"c_1", "c_2", "c_3", "c_4", "c_5"})) phase_tips = 3;
    if (phase_tips == 3 && has_all({"c_6"})) phase_tips = 4;
    if (phase_tips == 4 && has_all({"d_1", "d_2", "d_4", "d_5", "f_3", "f_4"})) phase_tips = 5;
    if (phase_tips == 5 && has_all({"riru", "f_1", "e_1", "e_2"})) phase_tips = 6;
    if (phase_tips == 6 && has_all({"matsubun"})) phase_tips = 7;
    if (phase_tips == 7 && has_all({"kenzoku", "seijo"})) phase_tips = 8;
    if (phase_tips == 8 && has_all({"matsubun2"})) phase_tips = 9;
}

// ==================== ScriptVM ====================

ScriptVM::ScriptVM(SDL_Renderer* renderer, AssetManager& assets, AudioManager& audio,
                   TextRenderer& text, VideoPlayer& video, PersistentData& persist)
    : renderer_(renderer), assets_(assets), audio_(audio), text_(text), video_(video), persist_(persist) {}

bool ScriptVM::init() {
    std::string txt;
    if (read_asset_text("script/chars.json", txt)) {
        minijson::parse_string(std::move(txt), chars_meta_);
    }
    return true;
}

void ScriptVM::reset_state() {
    scene_id_.clear();
    labels_.clear();
    pc_ = 0;
    last_lookahead_pc_ = -1;
    pending_event_.clear();
    vars_.clear();
    voconfigs_.clear();
    vo_enabled_ = true;
    cur_speaker_id_.clear();
    cur_speaker_name_.clear();
    last_voice_path_.clear();
    cur_bg_ = "bg/black.jpg";
    prev_bg_.clear();
    bg_trans_t_ = 1.0f;
    bg_trans_dur_ = 0.0f;
    cur_filter_.clear();
    bg_mask_active_ = false;
    bg_mask_phase2_ = false;
    bg_mask_color_bg_.clear();
    bg_mask_target_bg_.clear();
    bg_mask_elapsed_ = 0.0f;
    charas_.clear();
    layers_.clear();
    for (int i = 0; i < 5; ++i) layer_visible_[i] = true;
    camera_ = CameraState{};
    overlays_.clear();
    mask_active_ = false;
    mask_alpha_ = mask_target_ = 0.0f;
    quake_dur_ = 0.0f;
    loop_quake_ = false;
    view_active_ = false;
    window_frame_ = "ui/image/window_small.png";
    full_window_ = false;
    msg_box_alpha_ = msg_box_target_ = 0.0f;
    name_box_alpha_ = name_box_target_ = 0.0f;
    cur_text_.clear();
    cur_rubies_.clear();
    total_cps_ = 0;
    visible_cps_f_ = 0.0f;
    wait_state_ = WaitState::None;
    wait_timer_ = 0.0f;
    timer_elapsed_ = 0.0f;
    is_stop_locked_ = false;
    choices_.clear();
    choice_sel_ = 0;
    auto_mode_ = false;
    skip_mode_ = false;
    ui_hidden_ = false;
    backlog_.clear();
    call_stack_.clear();
    video_.stop_bgmovie();
}

bool ScriptVM::load_scene_json(const std::string& scene_id) {
    std::string rel = "script/scenes/" + scene_id + ".json";
    std::string txt;
    minijson::Value doc;
    if (!read_asset_text(rel, txt) || !minijson::parse_string(std::move(txt), doc)) {
        std::printf("[VM] Scene not found: %s\n", rel.c_str());
        return false;
    }
    std::printf("[VM] Loaded scene: %s\n", scene_id.c_str());
    scene_id_ = scene_id;
    scene_doc_ = std::move(doc);
    labels_.clear();
    const auto& lbs = scene_doc_.get("labels");
    if (lbs.is_object()) {
        for (const auto& kv : lbs.o) {
            labels_[kv.first] = static_cast<int>(kv.second.n);
        }
    }
    pc_ = 0;
    last_lookahead_pc_ = -1;
    return true;
}

void ScriptVM::schedule_lookahead() {
    if (last_lookahead_pc_ == pc_) return;
    last_lookahead_pc_ = pc_;

    const auto& ops = scene_doc_.get("ops");
    if (!ops.is_array() || pc_ >= static_cast<int>(ops.a.size())) return;

    // Dry-run copies so we never mutate real VM state
    auto sim_vo = voconfigs_;
    bool sim_vo_enabled = vo_enabled_;
    std::string sim_filter = cur_filter_;
    bool sim_full_window = full_window_;
    int max_ops = std::min(static_cast<int>(ops.a.size()), pc_ + 28);
    int say_prebaked = 0;
    int voices_queued = 0;

    for (int i = pc_; i < max_ops; ++i) {
        const auto& ins = ops.a[i];
        const std::string op = ins.str("op");

        if (op == "jump_scene" || op == "return") {
            break;
        } else if (op == "set_window") {
            sim_full_window = ins.boolean("full", false);
        } else if (op == "vostart") {
            sim_vo_enabled = true;
        } else if (op == "vostop") {
            sim_vo_enabled = false;
        } else if (op == "voconfig") {
            std::string nm = ins.str("name");
            if (!nm.empty()) {
                auto& existing = sim_vo[nm];
                std::string pat = ins.str("vostorage");
                if (!pat.empty()) existing.pattern = pat;
                existing.number = ins.integer("number", 0);
                existing.buf = ins.integer("buf", 7);
            }
        } else if (op == "filter") {
            sim_filter = ins.str("key");
        } else if (op == "free_filter") {
            sim_filter.clear();
        } else if (op == "speaker") {
            std::string sid = ins.str("id");
            if (sim_vo_enabled && !sid.empty() && voices_queued < 5) {
                auto it = sim_vo.find(sid);
                if (it != sim_vo.end()) {
                    char num_buf[16];
                    std::snprintf(num_buf, sizeof(num_buf), "%04d", it->second.number);
                    it->second.number += 1;
                    std::string path = it->second.pattern;
                    size_t pos = path.find("{number}");
                    if (pos != std::string::npos) path.replace(pos, 8, num_buf);
                    audio_.prefetch_voice(path);
                    ++voices_queued;
                }
            }
            if (ins.has("face") && !sid.empty()) {
                std::string face = ins.str("face");
                const auto& cm = chars_meta_.get(sid);
                std::string new_img = cm.get("faces").str(face);
                if (!new_img.empty()) assets_.prefetch_texture(new_img);
            }
        } else if (op == "bg") {
            std::string img = ins.str("img");
            if (!img.empty()) assets_.prefetch_texture(assets_.resolve_filtered_bg(img, sim_filter));
        } else if (op == "bg_mask") {
            std::string img = ins.str("img");
            std::string cbg = ins.str("color_bg");
            std::string mask = ins.str("mask");
            if (!cbg.empty()) assets_.prefetch_texture(cbg);
            if (!img.empty()) assets_.prefetch_texture(assets_.resolve_filtered_bg(img, sim_filter));
            if (!mask.empty()) assets_.prefetch_texture(mask);
        } else if (op == "chara_show" || op == "chara_mod") {
            std::string img = ins.str("img");
            if (!img.empty()) assets_.prefetch_texture(img);
        } else if (op == "image" || op == "layermode") {
            std::string img = ins.str("img");
            if (!img.empty()) assets_.prefetch_texture(img);
        } else if (op == "se") {
            std::string path = ins.str("audio");
            if (!path.empty() && path.rfind("voice/", 0) != 0) {
                audio_.prefetch_se(path);
            }
        } else if (op == "say" && say_prebaked < 2) {
            std::string t = ins.str("text");
            if (!t.empty()) {
                int sz = 32;
                uint32_t col_hex = 0xFFFFFF;
                const auto& fnt = ins.get("font");
                if (fnt.is_object()) {
                    int raw_sz = fnt.integer("size", 26);
                    sz = std::clamp(static_cast<int>(std::lround(raw_sz * 1.23f)), 24, 54);
                    if (fnt.has("color")) col_hex = parse_hex_color(fnt.str("color"), 0xFFFFFF);
                }
                SDL_Color col = {
                    static_cast<uint8_t>((col_hex >> 16) & 0xFF),
                    static_cast<uint8_t>((col_hex >> 8) & 0xFF),
                    static_cast<uint8_t>(col_hex & 0xFF),
                    255
                };
                int max_w = sim_full_window ? 760 : 825;
                text_.queue_prebake_dialogue(t, max_w, sz, col);
                ++say_prebaked;
            }
        }
    }
}

bool ScriptVM::start_scene(const std::string& scene_id, const std::string& label) {
    if (!load_scene_json(scene_id)) return false;
    if (!label.empty()) {
        auto it = labels_.find(label);
        if (it != labels_.end()) pc_ = it->second;
    }
    wait_state_ = WaitState::None;
    return true;
}

bool ScriptVM::eval_condition(const std::string& exp) const {
    auto getv = [&](const std::string& k) -> int {
        auto it = vars_.find(k);
        return it == vars_.end() ? 0 : it->second;
    };
    if (exp == "f.shigotoCount >= 3") return getv("f.shigotoCount") >= 3;
    if (exp == "f.shigotoCount >= 1 && f.shigotoCount < 3") {
        int c = getv("f.shigotoCount");
        return c >= 1 && c < 3;
    }
    if (exp == "f.shigotoCount == 0") return getv("f.shigotoCount") == 0;
    if (exp == "f.shigotoCount == 1") return getv("f.shigotoCount") == 1;
    if (exp == "f.shigotoCount == 2") return getv("f.shigotoCount") == 2;
    if (exp == "!f.shigoto1") return getv("f.shigoto1") == 0;
    if (exp == "!f.shigoto2") return getv("f.shigoto2") == 0;
    if (exp == "!f.shigoto3") return getv("f.shigoto3") == 0;
    if (exp == "!f.shigoto4") return getv("f.shigoto4") == 0;
    if (exp == "sf.debug") return false;
    return getv(exp) != 0;
}

void ScriptVM::layout_characters() {
    // Count active non-removing characters without explicit left override
    std::vector<int> auto_idx;
    for (int i = 0; i < static_cast<int>(charas_.size()); ++i) {
        if (!charas_[i].removing && !charas_[i].custom_pos) {
            auto_idx.push_back(i);
        }
    }
    int n = static_cast<int>(auto_idx.size());
    if (n == 0) return;
    // TyranoScript spreads characters evenly across 1280px logical width
    float slot_w = static_cast<float>(LOGICAL_W) / static_cast<float>(n);
    for (int k = 0; k < n; ++k) {
        auto& ch = charas_[auto_idx[k]];
        TexInfo ti = assets_.get_texture(ch.img);
        float cw = ch.w > 0 ? ch.w : (ti.logical_w > 0 ? static_cast<float>(ti.logical_w) : 460.0f);
        float ch_h = ch.h > 0 ? ch.h : (ti.logical_h > 0 ? static_cast<float>(ti.logical_h) : 720.0f);
        float center_x = slot_w * (k + 0.5f);
        ch.x = center_x - cw * 0.5f;
        ch.y = static_cast<float>(LOGICAL_H) - ch_h;
    }
}

void ScriptVM::push_backlog(const std::string& speaker, const std::string& text, const std::string& voice) {
    if (text.empty()) return;
    backlog_.push_back({speaker, text, voice});
    while (backlog_.size() > MAX_BACKLOG) backlog_.pop_front();
}

std::string ScriptVM::resolve_voice_for_speaker(const std::string& speaker_id) {
    if (!vo_enabled_ || speaker_id.empty()) return "";
    auto it = voconfigs_.find(speaker_id);
    if (it == voconfigs_.end()) return "";
    VoiceConfig& vc = it->second;
    char num_buf[16];
    std::snprintf(num_buf, sizeof(num_buf), "%04d", vc.number);
    vc.number += 1;
    std::string path = vc.pattern;
    size_t pos = path.find("{number}");
    if (pos != std::string::npos) {
        path.replace(pos, 8, num_buf);
    }
    audio_.play_voice(path, vc.buf);
    return path;
}

void ScriptVM::step_ops(int depth) {
    const auto& ops = scene_doc_.get("ops");
    if (!ops.is_array()) return;

    int safety = 0;
    while (wait_state_ == WaitState::None && pc_ < static_cast<int>(ops.a.size()) && safety < 256) {
        ++safety;
        const auto& ins = ops.a[pc_++];
        const std::string op = ins.str("op");

        if (op == "say") {
            std::string t = ins.str("text");
            int t_cps = TextRenderer::count_codepoints(t);
            int offset_cp = 0;
            if (cur_text_.empty()) {
                cur_text_ = t;
                cur_rubies_.clear();
                visible_cps_f_ = 0.0f;
                total_cps_ = t_cps;
            } else {
                // Append to current page (after [l] or inline tag)
                offset_cp = total_cps_;
                cur_text_ += t;
                visible_cps_f_ = static_cast<float>(offset_cp);
                total_cps_ += t_cps;
            }
            const auto& rbs = ins.get("rubies");
            if (rbs.is_array()) {
                for (const auto& rb : rbs.a) {
                    cur_rubies_.push_back({offset_cp + rb.integer("pos", 0), rb.str("text")});
                }
            }
            cur_nowait_ = ins.boolean("nowait", false);
            text_size_ = 32;
            text_color_ = 0xFFFFFF;
            const auto& fnt = ins.get("font");
            if (fnt.is_object()) {
                int raw_sz = fnt.integer("size", 26);
                text_size_ = std::clamp(static_cast<int>(std::lround(raw_sz * 1.23f)), 24, 54);
                if (fnt.has("color")) text_color_ = parse_hex_color(fnt.str("color"), 0xFFFFFF);
            }

            bool wp = ins.boolean("wait_page", false);
            bool wc = ins.boolean("wait_click", false);

            if (cur_nowait_ || skip_mode_) {
                visible_cps_f_ = static_cast<float>(total_cps_);
                if (wp) {
                    push_backlog(cur_speaker_name_, cur_text_, last_voice_path_);
                    last_voice_path_.clear();
                    wait_state_ = WaitState::WaitPage;
                } else if (wc) {
                    wait_state_ = WaitState::WaitClick;
                }
            } else if (wp || wc) {
                if (wp) {
                    push_backlog(cur_speaker_name_, cur_text_, last_voice_path_);
                    last_voice_path_.clear();
                }
                wait_state_ = WaitState::Typing;
                // Record whether after typing we wait page or click via timer flag
                wait_skippable_ = wp; // true=WaitPage, false=WaitClick
            } else {
                visible_cps_f_ = static_cast<float>(total_cps_);
            }
        } else if (op == "wait_page") {
            wait_state_ = WaitState::WaitPage;
        } else if (op == "wait_click") {
            wait_state_ = WaitState::WaitClick;
        } else if (op == "speaker") {
            cur_speaker_id_ = ins.str("id");
            cur_speaker_name_ = ins.str("name");
            if (!cur_speaker_id_.empty()) {
                last_voice_path_ = resolve_voice_for_speaker(cur_speaker_id_);
            } else {
                last_voice_path_.clear();
            }
            if (ins.has("face") && !cur_speaker_id_.empty()) {
                std::string face = ins.str("face");
                const auto& cm = chars_meta_.get(cur_speaker_id_);
                std::string new_img = cm.get("faces").str(face);
                if (!new_img.empty()) {
                    for (auto& ch : charas_) {
                        if (ch.name == cur_speaker_id_ && !ch.removing) {
                            ch.prev_img = ch.img;
                            ch.img = new_img;
                            ch.cross_t = 0.0f;
                            ch.cross_dur = 0.1f;
                        }
                    }
                }
            }
        } else if (op == "voconfig") {
            VoiceConfig vc;
            vc.pattern = ins.str("vostorage");
            vc.number = ins.integer("number", 0);
            vc.buf = ins.integer("buf", 7);
            std::string nm = ins.str("name");
            if (!nm.empty()) {
                auto& existing = voconfigs_[nm];
                if (!vc.pattern.empty()) existing.pattern = vc.pattern;
                existing.number = vc.number;
                existing.buf = vc.buf;
            }
        } else if (op == "vostart") {
            vo_enabled_ = true;
        } else if (op == "vostop") {
            vo_enabled_ = false;
        } else if (op == "set_window") {
            window_frame_ = ins.str("frame", "ui/image/window_small.png");
            full_window_ = ins.boolean("full", false);
        } else if (op == "msg_box") {
            bool vis = ins.boolean("visible", true);
            int ms = ins.integer("time", 100);
            msg_box_target_ = vis ? 1.0f : 0.0f;
            msg_box_dur_ = skip_mode_ ? 0.0f : (ms / 1000.0f);
            msg_box_elapsed_ = 0.0f;
            if (msg_box_dur_ <= 0.001f) msg_box_alpha_ = msg_box_target_;
            if (!vis) {
                cur_text_.clear();
                cur_rubies_.clear();
                total_cps_ = 0;
                visible_cps_f_ = 0.0f;
            }
        } else if (op == "name_box") {
            bool vis = ins.boolean("visible", true);
            name_box_target_ = vis ? 1.0f : 0.0f;
            name_box_alpha_ = name_box_target_;
        } else if (op == "clear_msg") {
            cur_text_.clear();
            cur_rubies_.clear();
            total_cps_ = 0;
            visible_cps_f_ = 0.0f;
        } else if (op == "bg") {
            std::string img = ins.str("img");
            int ms = ins.integer("time", 500);
            prev_bg_ = cur_bg_;
            cur_bg_ = img;
            bg_method_ = ins.str("method", "fadeIn");
            bg_trans_dur_ = skip_mode_ ? 0.0f : (ms / 1000.0f);
            bg_trans_t_ = bg_trans_dur_ > 0.001f ? 0.0f : 1.0f;
            // Preload texture immediately
            if (!cur_bg_.empty()) assets_.get_texture(assets_.resolve_filtered_bg(cur_bg_, cur_filter_));
            if (ins.boolean("wait", true) && bg_trans_dur_ > 0.01f && !skip_mode_) {
                wait_state_ = WaitState::Timer;
                wait_timer_ = bg_trans_dur_;
                timer_elapsed_ = 0.0f;
                wait_skippable_ = true;
            }
        } else if (op == "bg_mask") {
            // Faithful 2-phase TyranoScript bg_mask ([bmb]/[bmw]):
            // Phase 1 (timeb): fade old scene + characters smoothly into solid black/white color_bg.
            // Phase 2 (time):  fade new target BG in from color_bg while grayscale alpha mask dissolves 1 -> 0.
            std::string target_img = ins.str("img");
            std::string mode = ins.str("mode", "screen");
            std::string default_cbg = (mode == "multiply") ? "bg/black.jpg" : "bg/white.jpg";
            std::string color_bg = ins.str("color_bg", default_cbg);
            if (color_bg.empty()) color_bg = default_cbg;
            std::string mask_img = ins.str("mask", "ui/image/mask/sun.jpg");
            std::string method = ins.str("method", "fadeIn");
            int timeb_ms = ins.integer("timeb", 500);
            int time_ms = ins.integer("time", 1000);

            if (skip_mode_ || (timeb_ms <= 10 && time_ms <= 10)) {
                prev_bg_.clear();
                cur_bg_ = target_img;
                bg_trans_dur_ = 0.0f;
                bg_trans_t_ = 1.0f;
                bg_mask_active_ = false;
                bg_mask_phase2_ = false;
                charas_.clear();
                if (!cur_bg_.empty()) assets_.get_texture(assets_.resolve_filtered_bg(cur_bg_, cur_filter_));
            } else {
                bg_mask_color_bg_ = color_bg;
                bg_mask_target_bg_ = target_img;
                bg_mask_img_ = mask_img;
                bg_mask_mode_ = mode;
                bg_mask_method_ = method;
                bg_mask_timeb_ = std::max(0.05f, timeb_ms / 1000.0f);
                bg_mask_time_ = std::max(0.05f, time_ms / 1000.0f);
                bg_mask_elapsed_ = 0.0f;
                bg_mask_active_ = true;
                bg_mask_phase2_ = false;

                // Phase 1: smoothly fade current BG -> color_bg and fade out characters
                prev_bg_ = cur_bg_;
                cur_bg_ = bg_mask_color_bg_;
                bg_method_ = "fadeIn";
                bg_trans_dur_ = bg_mask_timeb_;
                bg_trans_t_ = 0.0f;

                float ch_fade = std::min(0.25f, bg_mask_timeb_);
                for (auto& ch : charas_) {
                    if (!ch.removing) {
                        ch.removing = true;
                        ch.target_alpha = 0.0f;
                        ch.fade_dur = ch_fade;
                        ch.fade_elapsed = 0.0f;
                    }
                }

                // Ensure color_bg is ready immediately and decode target_bg off-thread during Phase 1
                assets_.get_texture(bg_mask_color_bg_);
                if (!bg_mask_target_bg_.empty()) {
                    assets_.prefetch_texture(assets_.resolve_filtered_bg(bg_mask_target_bg_, cur_filter_));
                }
                if (!bg_mask_img_.empty()) {
                    assets_.get_mask_texture(bg_mask_img_, bg_mask_mode_ == "multiply");
                }

                wait_state_ = WaitState::Timer;
                wait_timer_ = bg_mask_timeb_ + bg_mask_time_;
                timer_elapsed_ = 0.0f;
                wait_skippable_ = true;
            }
        } else if (op == "chara_show") {
            std::string name = ins.str("name");
            std::string img = ins.str("img");
            int ms = ins.integer("time", 300);
            // Update if already present
            CharaState* target = nullptr;
            for (auto& ch : charas_) {
                if (ch.name == name) { target = &ch; break; }
            }
            if (!target) {
                charas_.push_back(CharaState{});
                target = &charas_.back();
            }
            target->name = name;
            target->img = img;
            target->prev_img.clear();
            target->reflect = ins.boolean("reflect", false);
            target->removing = false;
            target->alpha = (skip_mode_ || ms <= 0) ? 1.0f : 0.0f;
            target->target_alpha = 1.0f;
            target->fade_dur = skip_mode_ ? 0.0f : (ms / 1000.0f);
            target->fade_elapsed = 0.0f;
            target->cross_t = 1.0f;
            if (ins.has("width")) target->w = static_cast<float>(ins.integer("width"));
            if (ins.has("height")) target->h = static_cast<float>(ins.integer("height"));
            if (ins.has("left") || ins.has("top")) {
                target->custom_pos = true;
                target->x = static_cast<float>(ins.integer("left", 0));
                TexInfo ti = assets_.get_texture(img);
                float ch_h = target->h > 0 ? target->h : (ti.logical_h > 0 ? static_cast<float>(ti.logical_h) : 720.0f);
                target->y = ins.has("top") ? static_cast<float>(ins.integer("top")) : (LOGICAL_H - ch_h);
            } else {
                target->custom_pos = false;
            }
            layout_characters();
            if (ins.boolean("wait", true) && target->fade_dur > 0.01f && !skip_mode_) {
                wait_state_ = WaitState::Timer;
                wait_timer_ = target->fade_dur;
                wait_skippable_ = true;
            }
        } else if (op == "chara_mod") {
            std::string name = ins.str("name");
            std::string img = ins.str("img");
            int ms = ins.integer("time", 100);
            for (auto& ch : charas_) {
                if (ch.name == name && !ch.removing) {
                    ch.prev_img = ch.img;
                    ch.img = img;
                    if (ins.has("reflect")) ch.reflect = ins.boolean("reflect", ch.reflect);
                    ch.cross_dur = skip_mode_ ? 0.0f : (ms / 1000.0f);
                    ch.cross_t = ch.cross_dur > 0.001f ? 0.0f : 1.0f;
                    break;
                }
            }
        } else if (op == "chara_hide") {
            std::string name = ins.str("name");
            int ms = ins.integer("time", 200);
            float dur = skip_mode_ ? 0.0f : (ms / 1000.0f);
            for (auto& ch : charas_) {
                if (ch.name == name) {
                    ch.removing = true;
                    ch.target_alpha = 0.0f;
                    ch.fade_dur = dur;
                    ch.fade_elapsed = 0.0f;
                    if (dur <= 0.001f) ch.alpha = 0.0f;
                }
            }
            if (ins.boolean("wait", true) && dur > 0.01f && !skip_mode_) {
                wait_state_ = WaitState::Timer;
                wait_timer_ = dur;
                wait_skippable_ = true;
            }
        } else if (op == "chara_hide_all") {
            int ms = ins.integer("time", 200);
            float dur = skip_mode_ ? 0.0f : (ms / 1000.0f);
            if (!charas_.empty()) {
                for (auto& ch : charas_) {
                    ch.removing = true;
                    ch.target_alpha = 0.0f;
                    ch.fade_dur = dur;
                    ch.fade_elapsed = 0.0f;
                    if (dur <= 0.001f) ch.alpha = 0.0f;
                }
                if (ins.boolean("wait", true) && dur > 0.01f && !skip_mode_) {
                    wait_state_ = WaitState::Timer;
                    wait_timer_ = dur;
                    wait_skippable_ = true;
                }
            }
        } else if (op == "image") {
            LayerElement el;
            el.layer = std::clamp(ins.integer("layer", 0), 0, 4);
            el.img = ins.str("img");
            el.name = ins.str("name");
            el.x = static_cast<float>(ins.integer("x", 0));
            el.y = static_cast<float>(ins.integer("y", 0));
            TexInfo ti = assets_.get_texture(el.img);
            el.w = ins.has("width") ? static_cast<float>(ins.integer("width")) : static_cast<float>(ti.logical_w);
            el.h = ins.has("height") ? static_cast<float>(ins.integer("height")) : static_cast<float>(ti.logical_h);
            // Maintain aspect if only width specified
            if (ins.has("width") && !ins.has("height") && ti.logical_w > 0) {
                el.h = el.w * (static_cast<float>(ti.logical_h) / static_cast<float>(ti.logical_w));
            }
            el.visible = ins.boolean("visible", true);
            int ms = ins.integer("time", 0);
            if (ms > 0 && !skip_mode_) {
                el.opacity = 0.0f;
                el.animating = true;
                el.anim_elapsed = 0.0f;
                el.anim_dur = ms / 1000.0f;
                el.start_x = el.end_x = el.x;
                el.start_y = el.end_y = el.y;
                el.start_w = el.end_w = el.w;
                el.start_h = el.end_h = el.h;
                el.start_op = 0.0f;
                el.end_op = 255.0f;
            }
            layers_.push_back(std::move(el));
            if (ins.boolean("wait", true) && ms > 0 && !skip_mode_) {
                wait_state_ = WaitState::Timer;
                wait_timer_ = ms / 1000.0f;
                wait_skippable_ = true;
            }
        } else if (op == "ptext") {
            LayerElement el;
            el.is_text = true;
            el.layer = std::clamp(ins.integer("layer", 0), 0, 4);
            el.name = ins.str("name");
            el.text = ins.str("text");
            el.x = static_cast<float>(ins.integer("x", 0));
            el.y = static_cast<float>(ins.integer("y", 0));
            el.font_size = ins.integer("size", 24);
            el.color = parse_hex_color(ins.str("color", "0xffffff"));
            std::string al = ins.str("align", "left");
            el.align = (al == "center") ? 1 : (al == "right" ? 2 : 0);
            el.visible = true;
            layers_.push_back(std::move(el));
        } else if (op == "freeimage") {
            int lyr = ins.integer("layer", 0);
            layers_.erase(std::remove_if(layers_.begin(), layers_.end(),
                                         [&](const LayerElement& e) { return e.layer == lyr; }),
                          layers_.end());
        } else if (op == "free") {
            std::string nm = ins.str("name");
            layers_.erase(std::remove_if(layers_.begin(), layers_.end(),
                                         [&](const LayerElement& e) { return e.name == nm; }),
                          layers_.end());
        } else if (op == "layopt") {
            int lyr = std::clamp(ins.integer("layer", 0), 0, 4);
            layer_visible_[lyr] = ins.boolean("visible", true);
        } else if (op == "anim") {
            std::string nm = ins.str("name");
            int lyr = ins.integer("layer", -1);
            int ms = ins.integer("time", 500);
            float dur = skip_mode_ ? 0.0f : (ms / 1000.0f);
            auto parse_rel = [](float cur, const std::string& val) -> float {
                if (val.rfind("+=", 0) == 0) return cur + std::stof(val.substr(2));
                if (val.rfind("-=", 0) == 0) return cur - std::stof(val.substr(2));
                return std::stof(val);
            };
            for (auto& el : layers_) {
                bool match = (!nm.empty() && el.name == nm) || (nm.empty() && lyr >= 0 && el.layer == lyr);
                if (!match) continue;
                el.start_x = el.x; el.end_x = ins.has("left") ? parse_rel(el.x, ins.str("left")) : el.x;
                el.start_y = el.y; el.end_y = ins.has("top") ? parse_rel(el.y, ins.str("top")) : el.y;
                el.start_w = el.w; el.end_w = ins.has("width") ? parse_rel(el.w, ins.str("width")) : el.w;
                el.start_h = el.h; el.end_h = ins.has("height") ? parse_rel(el.h, ins.str("height")) : el.h;
                el.start_op = el.opacity; el.end_op = ins.has("opacity") ? parse_rel(el.opacity, ins.str("opacity")) : el.opacity;
                if (dur <= 0.001f) {
                    el.x = el.end_x; el.y = el.end_y; el.w = el.end_w; el.h = el.end_h; el.opacity = el.end_op;
                    el.animating = false;
                } else {
                    el.animating = true;
                    el.anim_elapsed = 0.0f;
                    el.anim_dur = dur;
                }
            }
        } else if (op == "wa") {
            bool any_anim = false;
            for (const auto& el : layers_) if (el.animating) any_anim = true;
            if (any_anim && !skip_mode_) {
                wait_state_ = WaitState::AnimWait;
            }
        } else if (op == "camera") {
            int ms = ins.integer("time", 1000);
            camera_.sx = ins.has("from_x") ? static_cast<float>(ins.num("from_x")) : camera_.x;
            camera_.sy = ins.has("from_y") ? static_cast<float>(ins.num("from_y")) : camera_.y;
            camera_.sz = ins.has("from_zoom") ? static_cast<float>(ins.num("from_zoom")) : camera_.zoom;
            camera_.ex = ins.has("x") ? static_cast<float>(ins.num("x")) : camera_.sx;
            camera_.ey = ins.has("y") ? static_cast<float>(ins.num("y")) : camera_.sy;
            camera_.ez = ins.has("zoom") ? static_cast<float>(ins.num("zoom")) : camera_.sz;
            camera_.ease = ins.str("ease", "ease");
            camera_.x = camera_.sx;
            camera_.y = camera_.sy;
            camera_.zoom = camera_.sz;
            camera_.dur = skip_mode_ ? 0.0f : (ms / 1000.0f);
            camera_.elapsed = 0.0f;
            camera_.animating = camera_.dur > 0.001f;
            if (!camera_.animating) {
                camera_.x = camera_.ex; camera_.y = camera_.ey; camera_.zoom = camera_.ez;
            } else if (ins.boolean("wait", true)) {
                wait_state_ = WaitState::Timer;
                wait_timer_ = camera_.dur;
                wait_skippable_ = true;
            }
        } else if (op == "reset_camera") {
            int ms = ins.integer("time", 500);
            camera_.sx = camera_.x; camera_.sy = camera_.y; camera_.sz = camera_.zoom;
            camera_.ex = 0.0f; camera_.ey = 0.0f; camera_.ez = 1.0f;
            camera_.dur = skip_mode_ ? 0.0f : (ms / 1000.0f);
            camera_.elapsed = 0.0f;
            camera_.animating = camera_.dur > 0.001f;
            if (!camera_.animating) { camera_.x = 0; camera_.y = 0; camera_.zoom = 1.0f; }
        } else if (op == "layermode") {
            LayerModeOverlay ov;
            ov.active = true;
            ov.name = ins.str("name");
            ov.mode = ins.str("mode", "screen");
            ov.img = ins.str("img");
            ov.color = parse_hex_color(ins.str("color", "0xFFFFFF"));
            ov.target_alpha = ins.integer("opacity", 255) / 255.0f;
            int ms = ins.integer("time", 0);
            ov.dur = skip_mode_ ? 0.0f : (ms / 1000.0f);
            ov.start_alpha = ov.dur > 0.001f ? 0.0f : ov.target_alpha;
            ov.alpha = ov.start_alpha;
            ov.elapsed = 0.0f;
            overlays_.push_back(ov);
            if (ins.boolean("wait", true) && ov.dur > 0.01f && !skip_mode_) {
                wait_state_ = WaitState::Timer;
                wait_timer_ = ov.dur;
                wait_skippable_ = true;
            }
        } else if (op == "free_layermode") {
            std::string nm = ins.str("name");
            int ms = ins.integer("time", 0);
            float dur = skip_mode_ ? 0.0f : (ms / 1000.0f);
            for (auto& ov : overlays_) {
                if (nm.empty() || ov.name == nm) {
                    ov.removing = true;
                    ov.start_alpha = ov.alpha;
                    ov.target_alpha = 0.0f;
                    ov.dur = dur;
                    ov.elapsed = 0.0f;
                    if (dur <= 0.001f) ov.alpha = 0.0f;
                }
            }
            if (ins.boolean("wait", true) && dur > 0.01f && !skip_mode_) {
                wait_state_ = WaitState::Timer;
                wait_timer_ = dur;
                wait_skippable_ = true;
            }
        } else if (op == "filter") {
            cur_filter_ = ins.str("key");
            if (!cur_bg_.empty()) {
                assets_.get_texture(assets_.resolve_filtered_bg(cur_bg_, cur_filter_));
            }
        } else if (op == "free_filter") {
            cur_filter_.clear();
        } else if (op == "mask") {
            mask_active_ = true;
            mask_color_ = parse_hex_color(ins.str("color", "0x000000"));
            mask_target_ = 1.0f;
            mask_dur_ = skip_mode_ ? 0.0f : (ins.integer("time", 500) / 1000.0f);
            mask_elapsed_ = 0.0f;
            if (mask_dur_ <= 0.001f) mask_alpha_ = 1.0f;
            else { wait_state_ = WaitState::Timer; wait_timer_ = mask_dur_; wait_skippable_ = true; }
        } else if (op == "mask_off") {
            mask_target_ = 0.0f;
            mask_dur_ = skip_mode_ ? 0.0f : (ins.integer("time", 500) / 1000.0f);
            mask_elapsed_ = 0.0f;
            if (mask_dur_ <= 0.001f) { mask_alpha_ = 0.0f; mask_active_ = false; }
            else { wait_state_ = WaitState::Timer; wait_timer_ = mask_dur_; wait_skippable_ = true; }
        } else if (op == "quake") {
            if (!skip_mode_) {
                quake_dur_ = ins.integer("time", 300) / 1000.0f;
                quake_elapsed_ = 0.0f;
                quake_count_ = std::max(1, ins.integer("count", 3));
                quake_hmax_ = static_cast<float>(ins.integer("hmax", 10));
                quake_vmax_ = static_cast<float>(ins.integer("vmax", 10));
                if (ins.boolean("wait", true)) {
                    wait_state_ = WaitState::Timer;
                    wait_timer_ = quake_dur_;
                    wait_skippable_ = ins.boolean("skippable", true);
                }
            }
        } else if (op == "loop_quake") {
            loop_quake_ = true;
            loop_quake_t_ = 0.0f;
            loop_quake_h_ = static_cast<float>(ins.integer("hmax", 5));
            loop_quake_v_ = static_cast<float>(ins.integer("vmax", 5));
        } else if (op == "loop_quake_stop") {
            loop_quake_ = false;
        } else if (op == "view_change") {
            if (!skip_mode_) {
                view_active_ = true;
                view_person_img_ = ins.str("img");
                view_elapsed_ = 0.0f;
                view_hold_ = ins.integer("time", 900) / 1000.0f;
                wait_state_ = WaitState::ViewChange;
            }
        } else if (op == "wait") {
            int ms = ins.integer("time", 500);
            if (!skip_mode_ && ms > 0) {
                wait_state_ = WaitState::Timer;
                wait_timer_ = ms / 1000.0f;
                wait_skippable_ = ins.boolean("skippable", true);
            }
        } else if (op == "bgm") {
            audio_.play_bgm(ins.str("audio"), ins.boolean("loop", true), ins.integer("fade_in", 0), ins.integer("volume", -1));
        } else if (op == "fadeoutbgm") {
            audio_.fade_out_bgm(ins.integer("time", 1000));
        } else if (op == "stopbgm") {
            audio_.stop_bgm();
        } else if (op == "bgmopt") {
            audio_.set_bgm_volume_override(ins.integer("volume", 100));
        } else if (op == "reset_bgm_vol") {
            audio_.set_bgm_volume_override(100);
        } else if (op == "se") {
            audio_.play_se(ins.str("audio"), ins.integer("buf", 0), ins.boolean("loop", false), ins.integer("fade_in", 0), ins.integer("volume", -1));
        } else if (op == "stopse") {
            audio_.stop_se(ins.integer("buf", -1));
        } else if (op == "fadeoutse") {
            audio_.fade_out_se(ins.integer("buf", -1), ins.integer("time", 1000));
        } else if (op == "seopt") {
            audio_.set_se_buf_volume(ins.integer("buf", 0), ins.integer("volume", 100));
        } else if (op == "movie") {
            audio_.stop_all();
            if (video_.start_mp4(ins.str("video"), ins.boolean("skip", false))) {
                wait_state_ = WaitState::Video;
            }
        } else if (op == "bgmovie") {
            video_.start_bgmovie(ins.str("video"), ins.boolean("loop", false), 15, 30);
        } else if (op == "stop_bgmovie") {
            video_.stop_bgmovie();
        } else if (op == "choice") {
            choices_.clear();
            const auto& arr = ins.get("options");
            if (arr.is_array()) {
                for (const auto& o : arr.a) {
                    ChoiceOption co;
                    co.text = o.str("text");
                    co.target = o.str("target");
                    co.graphic = o.str("graphic");
                    co.enterimg = o.str("enterimg");
                    co.x = static_cast<float>(o.integer("x", 140));
                    co.y = static_cast<float>(o.integer("y", 200));
                    co.w = static_cast<float>(o.integer("width", 480));
                    co.h = static_cast<float>(o.integer("height", 60));
                    co.enterse = o.str("enterse");
                    co.clickse = o.str("clickse");
                    choices_.push_back(std::move(co));
                }
            }
            choice_sel_ = 0;
            skip_mode_ = false;
            auto_mode_ = false;
            wait_state_ = WaitState::Choice;
        } else if (op == "jump_label") {
            auto it = labels_.find(ins.str("target"));
            if (it != labels_.end()) pc_ = it->second;
        } else if (op == "jump_idx") {
            pc_ = ins.integer("to", pc_);
        } else if (op == "if_false_jump") {
            if (!eval_condition(ins.str("exp"))) {
                pc_ = ins.integer("to", pc_);
            }
        } else if (op == "jump_scene") {
            std::string next_sc = ins.str("scene");
            std::string next_lb = ins.str("target");
            if (!start_scene(next_sc, next_lb)) {
                // In demo mode, next chapter may not be compiled yet -> notify UI
                pending_event_ = "demo_end:" + next_sc;
                return;
            }
            // Immediately execute opening ops of the next scene on the same frame
            // to prevent a 1-frame stale/blank flash between scenes.
            if (depth < 4) {
                step_ops(depth + 1);
            }
            return;
        } else if (op == "system_event") {
            pending_event_ = ins.str("event");
            return;
        } else if (op == "return") {
            if (!call_stack_.empty()) {
                auto back = call_stack_.back();
                call_stack_.pop_back();
                if (load_scene_json(back.first)) pc_ = back.second;
            } else {
                pending_event_ = "return_extra";
                return;
            }
        } else if (op == "unlock_cg") {
            if (persist_.unlocked_cgs.insert(ins.str("cg")).second) {
                persist_.save();
            }
        } else if (op == "unlock_tip") {
            if (persist_.cleared_tips.insert(ins.str("tip")).second) {
                persist_.update_truth_phase();
                persist_.save();
            }
        } else if (op == "set_cleared_chapter") {
            int val = ins.integer("value", 0);
            if (val > persist_.cleared_chapter) {
                persist_.cleared_chapter = val;
                persist_.save();
            }
        } else if (op == "set_var") {
            vars_[ins.str("name")] = ins.integer("value", 0);
        } else if (op == "inc_var") {
            vars_[ins.str("name")] += ins.integer("delta", 1);
        } else if (op == "set_stop") {
            is_stop_locked_ = ins.boolean("value", false);
        } else if (op == "delay") {
            delay_override_ = ins.integer("speed", -1);
        }
    }

    if (wait_state_ == WaitState::Timer) {
        timer_elapsed_ = 0.0f;
    }

    // As soon as VM pauses on a line/timer/choice, queue upcoming voices/images/dialogue text
    // so the next Circle press executes in <0.1ms on real PS Vita hardware.
    schedule_lookahead();
}

std::string ScriptVM::update(float dt, const InputState& in) {
    if (!pending_event_.empty()) {
        std::string ev = pending_event_;
        pending_event_.clear();
        return ev;
    }

    // Video playback takes full control
    if (wait_state_ == WaitState::Video) {
        bool skip_req = in.confirm || in.cancel || in.start;
        if (!video_.update_and_render_mp4(dt, skip_req)) {
            wait_state_ = WaitState::None;
        }
        return "";
    }

    video_.update_bgmovie(dt);

    // Handle quick mode keys
    if (in.square) ui_hidden_ = !ui_hidden_;
    if (in.select) set_auto_mode(!auto_mode_);
    if (in.r_trig) set_skip_mode(!skip_mode_);
    bool fast_skip = skip_mode_ || in.r_held;

    // Clamp per-frame transition delta so a single slow frame never jumps chunks of a fade
    float anim_dt = std::min(dt, 0.033f);

    // Update transitions
    if (bg_mask_active_) {
        bg_mask_elapsed_ += anim_dt;
        if (bg_mask_elapsed_ < bg_mask_timeb_) {
            // Phase 1: smooth fade old BG -> color_bg (black/white)
            bg_trans_t_ = std::clamp(bg_mask_elapsed_ / bg_mask_timeb_, 0.0f, 1.0f);
        } else {
            if (!bg_mask_phase2_) {
                // Midpoint: screen is now solid black/white -> swap to target BG cleanly
                bg_mask_phase2_ = true;
                charas_.clear();
                prev_bg_ = bg_mask_color_bg_;
                cur_bg_ = bg_mask_target_bg_;
                bg_method_ = bg_mask_method_;
                bg_trans_dur_ = bg_mask_time_;
                bg_trans_t_ = 0.0f;
                if (!cur_bg_.empty()) {
                    assets_.get_texture(assets_.resolve_filtered_bg(cur_bg_, cur_filter_));
                }
            }
            float p2 = std::clamp((bg_mask_elapsed_ - bg_mask_timeb_) / bg_mask_time_, 0.0f, 1.0f);
            bg_trans_t_ = p2;
            if (p2 >= 1.0f) {
                bg_mask_active_ = false;
                bg_mask_phase2_ = false;
                prev_bg_.clear();
            }
        }
    } else if (bg_trans_t_ < 1.0f && bg_trans_dur_ > 0.0f) {
        bg_trans_t_ = std::min(1.0f, bg_trans_t_ + anim_dt / bg_trans_dur_);
    }

    // Update message box fade
    if (msg_box_dur_ > 0.0f && msg_box_alpha_ != msg_box_target_) {
        msg_box_elapsed_ += anim_dt;
        float t = std::clamp(msg_box_elapsed_ / msg_box_dur_, 0.0f, 1.0f);
        msg_box_alpha_ = msg_box_target_ > 0.5f ? t : (1.0f - t);
    }

    // Update characters
    for (auto& ch : charas_) {
        if (ch.fade_dur > 0.0f && ch.alpha != ch.target_alpha) {
            ch.fade_elapsed += anim_dt;
            float t = std::clamp(ch.fade_elapsed / ch.fade_dur, 0.0f, 1.0f);
            ch.alpha = ch.target_alpha > 0.5f ? t : (1.0f - t);
        }
        if (ch.cross_t < 1.0f && ch.cross_dur > 0.0f) {
            ch.cross_t = std::min(1.0f, ch.cross_t + anim_dt / ch.cross_dur);
        }
    }
    charas_.erase(std::remove_if(charas_.begin(), charas_.end(),
                                 [](const CharaState& c) { return c.removing && c.alpha <= 0.001f; }),
                  charas_.end());

    // Update layer animations
    bool any_anim = false;
    for (auto& el : layers_) {
        if (el.animating) {
            el.anim_elapsed += anim_dt;
            float t = std::clamp(el.anim_elapsed / std::max(0.001f, el.anim_dur), 0.0f, 1.0f);
            float e = ease_val(t, "ease");
            el.x = el.start_x + (el.end_x - el.start_x) * e;
            el.y = el.start_y + (el.end_y - el.start_y) * e;
            el.w = el.start_w + (el.end_w - el.start_w) * e;
            el.h = el.start_h + (el.end_h - el.start_h) * e;
            el.opacity = el.start_op + (el.end_op - el.start_op) * e;
            if (t >= 1.0f) el.animating = false;
            else any_anim = true;
        }
    }

    // Update camera
    if (camera_.animating) {
        camera_.elapsed += anim_dt;
        float t = std::clamp(camera_.elapsed / std::max(0.001f, camera_.dur), 0.0f, 1.0f);
        float e = ease_val(t, camera_.ease);
        camera_.x = camera_.sx + (camera_.ex - camera_.sx) * e;
        camera_.y = camera_.sy + (camera_.ey - camera_.sy) * e;
        camera_.zoom = camera_.sz + (camera_.ez - camera_.sz) * e;
        if (t >= 1.0f) camera_.animating = false;
    }

    // Update overlays & mask
    for (auto& ov : overlays_) {
        if (ov.dur > 0.0f && ov.alpha != ov.target_alpha) {
            ov.elapsed += anim_dt;
            float t = std::clamp(ov.elapsed / ov.dur, 0.0f, 1.0f);
            ov.alpha = ov.start_alpha + (ov.target_alpha - ov.start_alpha) * t;
        }
    }
    overlays_.erase(std::remove_if(overlays_.begin(), overlays_.end(),
                                   [](const LayerModeOverlay& o) { return o.removing && o.alpha <= 0.001f; }),
                    overlays_.end());

    if (mask_active_ && mask_dur_ > 0.0f && mask_alpha_ != mask_target_) {
        mask_elapsed_ += anim_dt;
        float t = std::clamp(mask_elapsed_ / mask_dur_, 0.0f, 1.0f);
        mask_alpha_ = mask_target_ > 0.5f ? t : (1.0f - t);
        if (t >= 1.0f && mask_target_ <= 0.0f) mask_active_ = false;
    }

    // Update quake
    if (quake_dur_ > 0.0f) {
        quake_elapsed_ += dt;
        if (quake_elapsed_ >= quake_dur_) quake_dur_ = 0.0f;
    }
    if (loop_quake_) loop_quake_t_ += dt;

    // Input advance check (instant touch_down response for crisp PSV touchscreen feel)
    bool advance = (!ui_hidden_ && !is_stop_locked_) && (in.confirm || in.touch_down);
    if (ui_hidden_ && (in.confirm || in.cancel || in.touch_down)) {
        ui_hidden_ = false;
        return "";
    }

    // Handle wait states
    switch (wait_state_) {
        case WaitState::None:
            step_ops();
            break;

        case WaitState::Typing: {
            int ms_per_ch = (delay_override_ >= 0) ? delay_override_ : persist_.settings.text_speed;
            float cps = 1000.0f / std::max(5.0f, static_cast<float>(ms_per_ch));
            visible_cps_f_ += dt * cps;
            if (advance || fast_skip || visible_cps_f_ >= static_cast<float>(total_cps_)) {
                visible_cps_f_ = static_cast<float>(total_cps_);
                wait_state_ = wait_skippable_ ? WaitState::WaitPage : WaitState::WaitClick;
                auto_timer_ = 0.0f;
            }
            break;
        }

        case WaitState::WaitPage:
        case WaitState::WaitClick: {
            bool auto_ready = false;
            if (auto_mode_ && !audio_.is_voice_playing()) {
                auto_timer_ += dt * 1000.0f;
                if (auto_timer_ >= static_cast<float>(persist_.settings.auto_speed)) {
                    auto_ready = true;
                }
            }
            if (advance || fast_skip || auto_ready) {
                if (wait_state_ == WaitState::WaitPage) {
                    cur_text_.clear();
                    cur_rubies_.clear();
                    total_cps_ = 0;
                    visible_cps_f_ = 0.0f;
                }
                wait_state_ = WaitState::None;
                auto_timer_ = 0.0f;
                step_ops();
            }
            break;
        }

        case WaitState::Timer: {
            wait_timer_ -= anim_dt;
            timer_elapsed_ += anim_dt;
            bool manual_skip = wait_skippable_ && advance && timer_elapsed_ >= 0.18f;
            if (wait_timer_ <= 0.0f || fast_skip || manual_skip) {
                wait_timer_ = 0.0f;
                timer_elapsed_ = 0.0f;
                if (bg_mask_active_) {
                    cur_bg_ = bg_mask_target_bg_;
                    prev_bg_.clear();
                    bg_mask_active_ = false;
                    bg_mask_phase2_ = false;
                    charas_.clear();
                    if (!cur_bg_.empty()) {
                        assets_.get_texture(assets_.resolve_filtered_bg(cur_bg_, cur_filter_));
                    }
                }
                bg_trans_t_ = 1.0f;
                prev_bg_.clear();
                // Cleanly finalize any mid-fade removals when timer completes or is skipped
                charas_.erase(std::remove_if(charas_.begin(), charas_.end(),
                                             [](const CharaState& c) { return c.removing; }),
                              charas_.end());
                for (auto& ov : overlays_) {
                    if (ov.removing) ov.alpha = 0.0f;
                }
                overlays_.erase(std::remove_if(overlays_.begin(), overlays_.end(),
                                               [](const LayerModeOverlay& o) { return o.removing; }),
                                overlays_.end());
                wait_state_ = WaitState::None;
                step_ops();
            }
            break;
        }

        case WaitState::AnimWait: {
            if (!any_anim || fast_skip) {
                wait_state_ = WaitState::None;
                step_ops();
            }
            break;
        }

        case WaitState::ViewChange: {
            view_elapsed_ += dt;
            float total_view = 0.4f + view_hold_ + 0.4f;
            if (view_elapsed_ >= total_view || fast_skip) {
                view_active_ = false;
                wait_state_ = WaitState::None;
                step_ops();
            }
            break;
        }

        case WaitState::Choice: {
            if (!choices_.empty()) {
                if (in.up) {
                    choice_sel_ = (choice_sel_ - 1 + static_cast<int>(choices_.size())) % static_cast<int>(choices_.size());
                    audio_.play_se(choices_[choice_sel_].enterse, 1);
                } else if (in.down) {
                    choice_sel_ = (choice_sel_ + 1) % static_cast<int>(choices_.size());
                    audio_.play_se(choices_[choice_sel_].enterse, 1);
                }
                // Touch hit-test on choice buttons (instant touch_down response)
                int chosen = -1;
                if (in.touch_down) {
                    for (int i = 0; i < static_cast<int>(choices_.size()); ++i) {
                        const auto& c = choices_[i];
                        if (in.touch_x >= c.x && in.touch_x <= c.x + std::max(c.w, 460.0f) &&
                            in.touch_y >= c.y && in.touch_y <= c.y + std::max(c.h, 60.0f)) {
                            chosen = i;
                            break;
                        }
                    }
                } else if (in.confirm) {
                    chosen = choice_sel_;
                }
                if (chosen >= 0 && chosen < static_cast<int>(choices_.size())) {
                    audio_.play_se(choices_[chosen].clickse, 1);
                    std::string tgt = choices_[chosen].target;
                    choices_.clear();
                    wait_state_ = WaitState::None;
                    auto it = labels_.find(tgt);
                    if (it != labels_.end()) pc_ = it->second;
                    step_ops();
                }
            }
            break;
        }

        case WaitState::Video:
            break;
    }

    if (!pending_event_.empty()) {
        std::string ev = pending_event_;
        pending_event_.clear();
        return ev;
    }
    return "";
}

void ScriptVM::render_background(float qx, float qy) {
    auto draw_bg_tex = [&](const std::string& bg_rel, uint8_t alpha, float off_x, float off_y) {
        if (bg_rel.empty()) return;
        std::string resolved = assets_.resolve_filtered_bg(bg_rel, cur_filter_);
        TexInfo ti = assets_.get_texture(resolved);
        if (!ti.tex) return;
        SDL_SetTextureAlphaMod(ti.tex, alpha);
        float z = camera_.zoom;
        float dw = LOGICAL_W * z;
        float dh = LOGICAL_H * z;
        // Exact TyranoScript kag.tag_camera.js convention: translate(-x, +y) with center origin
        float dx = (LOGICAL_W - dw) * 0.5f - camera_.x + off_x + qx;
        float dy = (LOGICAL_H - dh) * 0.5f + camera_.y + off_y + qy;
        // If tall/wide panorama (e.g. 1280x2772 cave), draw at logical ratio
        if (ti.logical_w > 1350 || ti.logical_h > 800) {
            dw = ti.logical_w * z;
            dh = ti.logical_h * z;
            dx = -camera_.x + off_x + qx;
            dy = camera_.y + off_y + qy;
        }
        SDL_Rect dst = {sx(dx), sy(dy), sw(dw), sh(dh)};
        SDL_RenderCopy(renderer_, ti.tex, nullptr, &dst);
        SDL_SetTextureAlphaMod(ti.tex, 255);
    };

    if (bg_trans_t_ < 1.0f && !prev_bg_.empty()) {
        draw_bg_tex(prev_bg_, 255, 0.0f, 0.0f);
        float t = std::clamp(bg_trans_t_, 0.0f, 1.0f);
        // Smooth cubic ease-out for slide motion so directional transitions feel fluid
        float inv = 1.0f - t;
        float rem = inv * inv * inv;
        uint8_t a = static_cast<uint8_t>(t * 255.0f);
        float off_x = 0.0f, off_y = 0.0f;
        if (bg_method_ == "fadeInLeft") off_x = -80.0f * rem;
        else if (bg_method_ == "fadeInRight") off_x = 80.0f * rem;
        else if (bg_method_ == "fadeInUp") off_y = 48.0f * rem;
        else if (bg_method_ == "fadeInDown") off_y = -48.0f * rem;
        draw_bg_tex(cur_bg_, a, off_x, off_y);
    } else {
        draw_bg_tex(cur_bg_, 255, 0.0f, 0.0f);
    }

    // Phase 2 of bg_mask: smoothly dissolve the hardware alpha-mask overlay from 1.0 -> 0.0
    if (bg_mask_active_ && bg_mask_phase2_ && !bg_mask_img_.empty()) {
        bool is_mul = (bg_mask_mode_ == "multiply");
        TexInfo mi = assets_.get_mask_texture(bg_mask_img_, is_mul);
        if (mi.tex) {
            float p2 = std::clamp((bg_mask_elapsed_ - bg_mask_timeb_) / std::max(0.01f, bg_mask_time_), 0.0f, 1.0f);
            float mask_a = 1.0f - p2;
            uint8_t a = static_cast<uint8_t>(mask_a * 255.0f);
            if (a > 0) {
                SDL_SetTextureBlendMode(mi.tex, SDL_BLENDMODE_BLEND);
                SDL_SetTextureAlphaMod(mi.tex, a);
                SDL_Rect dst = {0, 0, SCREEN_W, SCREEN_H};
                SDL_RenderCopy(renderer_, mi.tex, nullptr, &dst);
                SDL_SetTextureAlphaMod(mi.tex, 255);
            }
        }
    }
}

void ScriptVM::render_characters(float qx, float qy) {
    for (const auto& ch : charas_) {
        if (ch.alpha <= 0.005f) continue;
        TexInfo ti = assets_.get_texture(ch.img);
        if (!ti.tex) continue;
        float cw = ch.w > 0 ? ch.w : static_cast<float>(ti.logical_w);
        float ch_h = ch.h > 0 ? ch.h : static_cast<float>(ti.logical_h);
        SDL_Rect dst = {sx(ch.x + qx), sy(ch.y + qy), sw(cw), sh(ch_h)};
        SDL_RendererFlip flip = ch.reflect ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE;

        if (ch.cross_t < 1.0f && !ch.prev_img.empty()) {
            TexInfo pti = assets_.get_texture(ch.prev_img);
            if (pti.tex) {
                SDL_SetTextureAlphaMod(pti.tex, static_cast<uint8_t>(ch.alpha * (1.0f - ch.cross_t) * 255.0f));
                SDL_RenderCopyEx(renderer_, pti.tex, nullptr, &dst, 0.0, nullptr, flip);
                SDL_SetTextureAlphaMod(pti.tex, 255);
            }
        }
        SDL_SetTextureAlphaMod(ti.tex, static_cast<uint8_t>(ch.alpha * 255.0f));
        SDL_RenderCopyEx(renderer_, ti.tex, nullptr, &dst, 0.0, nullptr, flip);
        SDL_SetTextureAlphaMod(ti.tex, 255);
    }
}

void ScriptVM::render_layers(float qx, float qy) {
    for (int lyr = 0; lyr <= 4; ++lyr) {
        if (!layer_visible_[lyr]) continue;
        for (const auto& el : layers_) {
            if (el.layer != lyr || !el.visible || el.opacity <= 1.0f) continue;
            if (el.is_text) {
                SDL_Color col = {
                    static_cast<uint8_t>((el.color >> 16) & 0xFF),
                    static_cast<uint8_t>((el.color >> 8) & 0xFF),
                    static_cast<uint8_t>(el.color & 0xFF),
                    static_cast<uint8_t>(std::clamp(el.opacity, 0.0f, 255.0f))
                };
                text_.draw_text(el.text, el.x + qx, el.y + qy, el.font_size, col, true, el.align, 0.0f);
            } else {
                TexInfo ti = assets_.get_texture(el.img);
                if (!ti.tex) continue;
                SDL_SetTextureAlphaMod(ti.tex, static_cast<uint8_t>(std::clamp(el.opacity, 0.0f, 255.0f)));
                float z = (lyr == 0 || lyr == 1) ? camera_.zoom : 1.0f;
                float bw = el.w > 0 ? el.w : static_cast<float>(ti.logical_w);
                float bh = el.h > 0 ? el.h : static_cast<float>(ti.logical_h);
                float dw = bw * z;
                float dh = bh * z;
                // TyranoScript camera transforms layer around canvas center: translate(-x, +y) scale(z)
                float cx = LOGICAL_W * 0.5f;
                float cy = LOGICAL_H * 0.5f;
                float dx = (lyr == 0 || lyr == 1) ? (cx + (el.x - cx) * z - camera_.x + qx) : (el.x + qx);
                float dy = (lyr == 0 || lyr == 1) ? (cy + (el.y - cy) * z + camera_.y + qy) : (el.y + qy);
                SDL_Rect dst = {sx(dx), sy(dy), sw(dw), sh(dh)};
                SDL_RenderCopy(renderer_, ti.tex, nullptr, &dst);
                SDL_SetTextureAlphaMod(ti.tex, 255);
            }
        }
    }
}

void ScriptVM::render_overlays() {
    for (const auto& ov : overlays_) {
        if (ov.alpha <= 0.005f) continue;
        uint8_t a = static_cast<uint8_t>(std::clamp(ov.alpha, 0.0f, 1.0f) * 255.0f);
        if (!ov.img.empty()) {
            bool is_mul = (ov.mode == "multiply");
            bool is_scr = (ov.mode == "screen" || ov.mode == "lighten");
            TexInfo ti = (is_mul || is_scr)
                ? assets_.get_mask_texture(ov.img, is_mul)
                : assets_.get_texture(ov.img);
            if (!ti.tex) continue;
            SDL_SetTextureBlendMode(ti.tex, SDL_BLENDMODE_BLEND);
            SDL_SetTextureAlphaMod(ti.tex, a);
            SDL_Rect dst = {0, 0, SCREEN_W, SCREEN_H};
            SDL_RenderCopy(renderer_, ti.tex, nullptr, &dst);
            SDL_SetTextureAlphaMod(ti.tex, 255);
        } else {
            // CSS multiply with pure white (0xFFFFFF) and screen with pure black (0x000000) are no-ops
            if (ov.mode == "multiply" && (ov.color & 0xFFFFFF) == 0xFFFFFF) continue;
            if ((ov.mode == "screen" || ov.mode == "lighten") && (ov.color & 0xFFFFFF) == 0x000000) continue;
            SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(renderer_,
                                   (ov.color >> 16) & 0xFF,
                                   (ov.color >> 8) & 0xFF,
                                   ov.color & 0xFF, a);
            SDL_Rect full = {0, 0, SCREEN_W, SCREEN_H};
            SDL_RenderFillRect(renderer_, &full);
        }
    }
    if (mask_active_ && mask_alpha_ > 0.005f) {
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer_,
                               (mask_color_ >> 16) & 0xFF,
                               (mask_color_ >> 8) & 0xFF,
                               mask_color_ & 0xFF,
                               static_cast<uint8_t>(mask_alpha_ * 255.0f));
        SDL_Rect full = {0, 0, SCREEN_W, SCREEN_H};
        SDL_RenderFillRect(renderer_, &full);
    }
}

void ScriptVM::render_view_change() {
    if (!view_active_) return;
    float in_t = std::clamp(view_elapsed_ / 0.4f, 0.0f, 1.0f);
    float out_start = 0.4f + view_hold_;
    float out_t = view_elapsed_ > out_start ? std::clamp((view_elapsed_ - out_start) / 0.4f, 0.0f, 1.0f) : 0.0f;
    float alpha = in_t * (1.0f - out_t);
    uint8_t a = static_cast<uint8_t>(alpha * 255.0f);
    float slide = (1.0f - in_t) * 15.0f - out_t * 15.0f;

    auto draw_part = [&](const std::string& rel, float lx, float ly, float lw) {
        TexInfo ti = assets_.get_texture(rel);
        if (!ti.tex) return;
        SDL_SetTextureAlphaMod(ti.tex, a);
        float w = lw > 0 ? lw : static_cast<float>(ti.logical_w);
        float h = (lw > 0 && ti.logical_w > 0) ? (w * ti.logical_h / ti.logical_w) : static_cast<float>(ti.logical_h);
        SDL_Rect dst = {sx(lx), sy(ly), sw(w), sh(h)};
        SDL_RenderCopy(renderer_, ti.tex, nullptr, &dst);
        SDL_SetTextureAlphaMod(ti.tex, 255);
    };
    draw_part("ui/image/view/viewchange_bg.png", 0, 0, 1280);
    draw_part(view_person_img_, 490 + slide, 320, 300);
    draw_part("ui/image/view/viewchange_bar.png", 90 + slide, 400, 0);
    draw_part("ui/image/view/viewchange_text.png", 105 + slide, 383, 160);
}

void ScriptVM::render_message_box() {
    if (msg_box_alpha_ <= 0.01f || ui_hidden_) return;

    uint8_t frame_a = static_cast<uint8_t>(msg_box_alpha_ * persist_.settings.window_opacity);
    TexInfo frame = assets_.get_texture(window_frame_);
    if (frame.tex) {
        SDL_SetTextureAlphaMod(frame.tex, frame_a);
        SDL_Rect dst = full_window_ ? SDL_Rect{0, 0, SCREEN_W, SCREEN_H}
                                    : SDL_Rect{sx(0), sy(505), sw(1280), sh(215)};
        SDL_RenderCopy(renderer_, frame.tex, nullptr, &dst);
        SDL_SetTextureAlphaMod(frame.tex, 255);
    }

    // Name window
    if (name_box_alpha_ > 0.01f && !cur_speaker_name_.empty() && !full_window_) {
        TexInfo nbg = assets_.get_texture("ui/image/window_name_bg.png");
        if (nbg.tex) {
            SDL_SetTextureAlphaMod(nbg.tex, frame_a);
            SDL_Rect dst = {sx(210), sy(492), sw(static_cast<float>(nbg.logical_w)), sh(static_cast<float>(nbg.logical_h))};
            SDL_RenderCopy(renderer_, nbg.tex, nullptr, &dst);
            SDL_SetTextureAlphaMod(nbg.tex, 255);
        }
        text_.draw_text(cur_speaker_name_, 240.0f, 495.0f, 26, {255, 255, 255, 255}, true);
    }

    // Dialogue body (sized for comfortable 5-inch PS Vita readability)
    if (!cur_text_.empty()) {
        SDL_Color col = {
            static_cast<uint8_t>((text_color_ >> 16) & 0xFF),
            static_cast<uint8_t>((text_color_ >> 8) & 0xFF),
            static_cast<uint8_t>(text_color_ & 0xFF),
            255
        };
        float lx = full_window_ ? 260.0f : 235.0f;
        float ly = full_window_ ? 40.0f : 536.0f;
        int max_w = full_window_ ? 760 : 825;
        text_.draw_dialogue(cur_text_, cur_rubies_, static_cast<int>(visible_cps_f_), lx, ly, max_w, text_size_, 10, col);
    }

    // Mode indicators & original bottom-right mini menu buttons
    if (!full_window_) {
        if (auto_mode_) {
            text_.draw_text("AUTO", 1180, 514, 16, {135, 220, 255, 255}, true);
        } else if (skip_mode_) {
            text_.draw_text("SKIP", 1180, 514, 16, {255, 220, 120, 255}, true);
        }
        struct MiniBtn { const char* img; float x; };
        static const MiniBtn kMini[5] = {
            {"ui/image/window_menu_backlog.png", 833.0f},
            {"ui/image/window_menu_auto.png",    953.0f},
            {"ui/image/window_menu_save.png",    1035.0f},
            {"ui/image/window_menu_load.png",    1110.0f},
            {"ui/image/window_menu_menu.png",    1195.0f},
        };
        for (int i = 0; i < 5; ++i) {
            TexInfo bi = assets_.get_texture(kMini[i].img);
            if (bi.tex) {
                SDL_SetTextureAlphaMod(bi.tex, static_cast<uint8_t>(msg_box_alpha_ * 235.0f));
                SDL_Rect bd = {sx(kMini[i].x), sy(684), sw(static_cast<float>(bi.logical_w)), sh(static_cast<float>(bi.logical_h))};
                SDL_RenderCopy(renderer_, bi.tex, nullptr, &bd);
                SDL_SetTextureAlphaMod(bi.tex, 255);
            }
        }
    }
}

void ScriptVM::render_choices() {
    if (wait_state_ != WaitState::Choice) return;
    for (int i = 0; i < static_cast<int>(choices_.size()); ++i) {
        const auto& c = choices_[i];
        bool sel = (i == choice_sel_);
        TexInfo bg = assets_.get_texture(sel ? c.enterimg : c.graphic);
        float bw = std::max(c.w, 480.0f);
        float bh = std::max(c.h, 58.0f);
        if (bg.tex) {
            SDL_Rect dst = {sx(c.x), sy(c.y), sw(bw), sh(bh)};
            SDL_RenderCopy(renderer_, bg.tex, nullptr, &dst);
        } else {
            SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(renderer_, sel ? 50 : 20, sel ? 100 : 40, sel ? 170 : 75, 220);
            SDL_Rect dst = {sx(c.x), sy(c.y), sw(bw), sh(bh)};
            SDL_RenderFillRect(renderer_, &dst);
        }
        SDL_Color tc = sel ? SDL_Color{255, 255, 190, 255} : SDL_Color{255, 255, 255, 255};
        text_.draw_text(c.text, c.x, c.y + 12.0f, 25, tc, true, 1, bw);
    }
}

void ScriptVM::render(bool ui_hidden_overlay) {
    if (wait_state_ == WaitState::Video) return;

    float qx = 0.0f, qy = 0.0f;
    if (quake_dur_ > 0.0f) {
        float phase = (quake_elapsed_ / quake_dur_) * quake_count_ * 6.283185f;
        float decay = 1.0f - (quake_elapsed_ / quake_dur_);
        qx += std::sin(phase) * quake_hmax_ * decay;
        qy += std::cos(phase * 1.3f) * quake_vmax_ * decay;
    }
    if (loop_quake_) {
        qx += std::sin(loop_quake_t_ * 45.0f) * loop_quake_h_;
        qy += std::cos(loop_quake_t_ * 53.0f) * loop_quake_v_;
    }

    render_background(qx, qy);
    video_.render_bgmovie(assets_);
    render_characters(qx, qy);
    render_layers(qx, qy);
    render_overlays();
    render_view_change();
    if (!ui_hidden_overlay) {
        render_message_box();
        render_choices();
    }
}

// ==================== Save / Load ====================

bool ScriptVM::save_slot(int slot) {
    ensure_save_dir();
    minijson::Value s = minijson::Value::object();
    s["scene_id"] = scene_id_;
    // Step back 1 op if currently paused on a dialogue so reloading re-displays that line
    int save_pc = pc_;
    if (wait_state_ == WaitState::WaitPage || wait_state_ == WaitState::WaitClick || wait_state_ == WaitState::Typing) {
        if (save_pc > 0) save_pc -= 1;
    }
    s["pc"] = save_pc;
    s["cur_bg"] = cur_bg_;
    s["cur_filter"] = cur_filter_;
    s["window_frame"] = window_frame_;
    s["full_window"] = full_window_;
    s["msg_visible"] = (msg_box_target_ > 0.5f);
    s["name_visible"] = (name_box_target_ > 0.5f);
    s["speaker_id"] = cur_speaker_id_;
    s["speaker_name"] = cur_speaker_name_;
    s["bgm"] = audio_.current_bgm();
    s["vo_enabled"] = vo_enabled_;
    s["preview_text"] = cur_text_.empty() && !backlog_.empty() ? backlog_.back().text : cur_text_;

    std::time_t now = std::time(nullptr);
    char tbuf[64];
    std::strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M", std::localtime(&now));
    s["timestamp"] = std::string(tbuf);

    minijson::Value vmap = minijson::Value::object();
    for (const auto& kv : vars_) vmap[kv.first] = kv.second;
    s["vars"] = std::move(vmap);

    minijson::Value vos = minijson::Value::object();
    for (const auto& kv : voconfigs_) {
        minijson::Value vo = minijson::Value::object();
        vo["pattern"] = kv.second.pattern;
        vo["number"] = kv.second.number;
        vo["buf"] = kv.second.buf;
        vos[kv.first] = std::move(vo);
    }
    s["voconfigs"] = std::move(vos);

    minijson::Value chs = minijson::Value::array();
    for (const auto& ch : charas_) {
        if (ch.removing) continue;
        minijson::Value c = minijson::Value::object();
        c["name"] = ch.name;
        c["img"] = ch.img;
        c["x"] = ch.x;
        c["y"] = ch.y;
        c["w"] = ch.w;
        c["h"] = ch.h;
        c["custom_pos"] = ch.custom_pos;
        c["reflect"] = ch.reflect;
        chs.push_back(std::move(c));
    }
    s["charas"] = std::move(chs);

    char path[128];
    std::snprintf(path, sizeof(path), "%s/save_%02d.json", save_dir().c_str(), slot);
    return minijson::write_file(path, s);
}

bool ScriptVM::load_slot(int slot) {
    char path[128];
    std::snprintf(path, sizeof(path), "%s/save_%02d.json", save_dir().c_str(), slot);
    minijson::Value s;
    if (!minijson::parse_file(path, s)) return false;

    reset_state();
    std::string sid = s.str("scene_id");
    if (!load_scene_json(sid)) return false;
    pc_ = s.integer("pc", 0);
    cur_bg_ = s.str("cur_bg", "bg/black.jpg");
    cur_filter_ = s.str("cur_filter");
    window_frame_ = s.str("window_frame", "ui/image/window_small.png");
    full_window_ = s.boolean("full_window", false);
    msg_box_alpha_ = msg_box_target_ = s.boolean("msg_visible", true) ? 1.0f : 0.0f;
    name_box_alpha_ = name_box_target_ = s.boolean("name_visible", false) ? 1.0f : 0.0f;
    cur_speaker_id_ = s.str("speaker_id");
    cur_speaker_name_ = s.str("speaker_name");
    vo_enabled_ = s.boolean("vo_enabled", true);

    std::string bgm = s.str("bgm");
    audio_.stop_all();
    if (!bgm.empty()) audio_.play_bgm(bgm, true);

    const auto& vmap = s.get("vars");
    if (vmap.is_object()) {
        for (const auto& kv : vmap.o) vars_[kv.first] = static_cast<int>(kv.second.n);
    }
    const auto& vos = s.get("voconfigs");
    if (vos.is_object()) {
        for (const auto& kv : vos.o) {
            voconfigs_[kv.first] = {kv.second.str("pattern"), kv.second.integer("number"), kv.second.integer("buf", 7)};
        }
    }
    const auto& chs = s.get("charas");
    if (chs.is_array()) {
        for (const auto& c : chs.a) {
            CharaState ch;
            ch.name = c.str("name");
            ch.img = c.str("img");
            ch.x = static_cast<float>(c.num("x"));
            ch.y = static_cast<float>(c.num("y"));
            ch.w = static_cast<float>(c.num("w"));
            ch.h = static_cast<float>(c.num("h"));
            ch.custom_pos = c.boolean("custom_pos");
            ch.reflect = c.boolean("reflect");
            ch.alpha = ch.target_alpha = 1.0f;
            charas_.push_back(std::move(ch));
        }
    }
    wait_state_ = WaitState::None;
    return true;
}

bool ScriptVM::read_slot_summary(int slot, std::string& out_scene, std::string& out_text, std::string& out_time) {
    char path[128];
    std::snprintf(path, sizeof(path), "%s/save_%02d.json", save_dir().c_str(), slot);
    minijson::Value s;
    if (!minijson::parse_file(path, s)) return false;
    out_scene = s.str("scene_id");
    out_text = s.str("preview_text");
    out_time = s.str("timestamp");
    return true;
}

} // namespace ihanashi
