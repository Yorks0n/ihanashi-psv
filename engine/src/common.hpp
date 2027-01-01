#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#ifdef __vita__
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#endif

namespace ihanashi {

constexpr int LOGICAL_W = 1280;
constexpr int LOGICAL_H = 720;
constexpr int SCREEN_W  = 960;
constexpr int SCREEN_H  = 544;
constexpr float SCALE_X = static_cast<float>(SCREEN_W) / static_cast<float>(LOGICAL_W); // 0.75
constexpr float SCALE_Y = static_cast<float>(SCREEN_H) / static_cast<float>(LOGICAL_H); // 0.7555

inline int sx(float lx) { return static_cast<int>(std::lround(lx * SCALE_X)); }
inline int sy(float ly) { return static_cast<int>(std::lround(ly * SCALE_Y)); }
inline int sw(float lw) { return std::max(1, static_cast<int>(std::lround(lw * SCALE_X))); }
inline int sh(float lh) { return std::max(1, static_cast<int>(std::lround(lh * SCALE_Y))); }

inline bool file_exists(const std::string& path) {
#ifdef __vita__
    SceIoStat st;
    return sceIoGetstat(path.c_str(), &st) >= 0;
#else
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
#endif
}

inline std::string& mutable_asset_root() {
    static std::string root =
#ifdef __vita__
        "app0:/assets/";
#else
        "assets/";
#endif
    return root;
}

// Auto-detect external data folder (ux0:data/IHAN00001/assets/) before bundled app0:/assets/
// so slim engine-only VPKs can be updated independently without re-transferring 380MB of assets.
inline void init_asset_root() {
#ifdef __vita__
    static const char* kCandidates[3] = {
        "ux0:data/IHAN00001/assets/",
        "ux0:data/IHAN00001/",
        "app0:/assets/",
    };
    for (const char* cand : kCandidates) {
        std::string base(cand);
        if (file_exists(base + "assets.pak") || file_exists(base + "script/chars.json")) {
            mutable_asset_root() = base;
            return;
        }
    }
    mutable_asset_root() = "ux0:data/IHAN00001/assets/";
#else
    mutable_asset_root() = "assets/";
#endif
}

inline const std::string& asset_root() {
    return mutable_asset_root();
}

inline std::string asset_path(const std::string& rel) {
    std::string primary = mutable_asset_root() + rel;
#ifdef __vita__
    if (mutable_asset_root() != "app0:/assets/" && !file_exists(primary)) {
        std::string fallback = "app0:/assets/" + rel;
        if (file_exists(fallback)) return fallback;
    }
#endif
    return primary;
}

inline std::string save_dir() {
#ifdef __vita__
    return "ux0:data/IHAN00001";
#else
    return "saves";
#endif
}

inline void ensure_save_dir() {
#ifdef __vita__
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir("ux0:data/IHAN00001", 0777);
#endif
}

struct InputState {
    // Edge-triggered button presses this frame
    bool confirm = false;   // Cross / Circle
    bool cancel  = false;   // Circle / Cross (opposite of confirm) / B
    bool triangle = false;  // Menu
    bool square  = false;   // Hide text box
    bool l_trig  = false;   // Backlog
    bool r_trig  = false;   // Skip toggle
    bool r_held  = false;   // Hold skip
    bool select  = false;   // Auto toggle
    bool start   = false;   // Quick menu
    bool up      = false;
    bool down    = false;
    bool left    = false;
    bool right   = false;

    // Touch / Mouse in logical 1280x720 coordinates
    bool touch_down = false;
    bool touch_held = false;
    bool touch_up   = false;
    float touch_x   = 0.0f;
    float touch_y   = 0.0f;

    void clear_edges() {
        confirm = cancel = triangle = square = false;
        l_trig = r_trig = select = start = false;
        up = down = left = right = false;
        touch_down = touch_up = false;
    }
};

struct SystemSettings {
    int bgm_vol = 40;        // 0..100
    int se_vol = 40;         // 0..100
    int voice_vol = 50;      // 0..100
    int text_speed = 25;     // ms per char (lower = faster)
    int auto_speed = 1300;   // ms wait after sentence
    int window_opacity = 220;// 0..255
};

inline uint32_t parse_hex_color(const std::string& hex, uint32_t def = 0xFFFFFF) {
    if (hex.empty()) return def;
    std::string s = hex;
    if (s.size() >= 2 && s[0] == 'a' && s[1] == '0') s = s.substr(1); // Handle Tyrano typo "a0xFFFFFF"
    if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s = s.substr(2);
    else if (s[0] == '#') s = s.substr(1);
    try {
        return static_cast<uint32_t>(std::stoul(s, nullptr, 16));
    } catch (...) {
        return def;
    }
}

inline float ease_val(float t, const std::string& type) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (type == "linear") return t;
    // Smooth ease-in-out cubic
    return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) / 2.0f;
}

} // namespace ihanashi
