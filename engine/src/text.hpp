#pragma once

#include <SDL.h>
#include <SDL_ttf.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace ihanashi {

struct RubyMark {
    int char_index = 0; // UTF-8 codepoint index in text
    std::string ruby;
};

struct WrappedLine {
    std::string text;
    int start_cp = 0; // starting codepoint index
    int cp_count = 0;
};

class TextRenderer {
public:
    TextRenderer() = default;
    ~TextRenderer();

    bool init(SDL_Renderer* renderer);
    void shutdown();

    // Draw single-line outlined text at logical coordinates (1280x720)
    void draw_text(const std::string& utf8, float lx, float ly, int logical_size,
                   SDL_Color color = {255, 255, 255, 255}, bool outline = true,
                   int align = 0 /* 0=left, 1=center, 2=right */, float box_w = 0.0f);

    // Measure text width in logical pixels
    int measure_logical_width(const std::string& utf8, int logical_size);

    // Word-wrap UTF-8 CJK text with basic kinsoku (line-break rules)
    std::vector<WrappedLine> wrap_text(const std::string& utf8, int logical_size, int max_logical_w);

    // Draw dialogue box text up to `visible_cps` codepoints with optional ruby marks.
    // Uses cached full-line pre-rendered textures + GPU src_rect clipping so typewriter
    // runs at locked 60fps on real PS Vita hardware with zero per-char FreeType overhead.
    void draw_dialogue(const std::string& utf8, const std::vector<RubyMark>& rubies,
                       int visible_cps, float lx, float ly, int max_logical_w,
                       int logical_size = 32, int line_spacing = 10,
                       SDL_Color color = {255, 255, 255, 255});

    // Draw static wrapped multi-line text using line_cache_ (for Backlog / UI lists - zero per-frame TTF!)
    void draw_wrapped_static(const std::string& utf8, float lx, float ly, int max_logical_w,
                             int logical_size = 24, int line_spacing = 6,
                             SDL_Color color = {255, 255, 255, 255}, int max_lines = 2);

    static int count_codepoints(const std::string& utf8);
    static std::string substr_codepoints(const std::string& utf8, int start_cp, int count_cp);

private:
    struct FontPair {
        TTF_Font* fill = nullptr;
        TTF_Font* outline = nullptr;
    };

    FontPair get_font(int px_size);

    SDL_Renderer* renderer_ = nullptr;
    std::string font_path_;
    std::unordered_map<int, FontPair> fonts_;

    // Cache for rendered static UI/line textures
    struct LineCacheEntry {
        SDL_Texture* tex = nullptr;
        int w = 0;
        int h = 0;
        uint32_t last_used = 0;
    };
    std::unordered_map<std::string, LineCacheEntry> line_cache_;
    uint32_t frame_tick_ = 0;
    static constexpr size_t MAX_LINE_CACHE = 96;

    // Active dialogue layout cache (eliminates per-frame wrap_text & per-char TTF_Render)
    struct CachedDialogueLine {
        WrappedLine line;
        SDL_Texture* tex = nullptr;
        int tex_w = 0;
        int tex_h = 0;
        // prefix_px[k] = pixel width of first k codepoints in this line (size = cp_count + 1)
        std::vector<int> prefix_px;
    };
    struct DialogueCache {
        std::string key;
        std::vector<CachedDialogueLine> lines;
        void clear() {
            for (auto& cl : lines) {
                if (cl.tex) {
                    SDL_DestroyTexture(cl.tex);
                    cl.tex = nullptr;
                }
            }
            lines.clear();
            key.clear();
        }
    };
    DialogueCache dlg_cache_;

    SDL_Texture* create_outlined_texture(const std::string& utf8, int px_size, SDL_Color color, bool outline, int& out_w, int& out_h);
    SDL_Texture* render_outlined_line(const std::string& utf8, int px_size, SDL_Color color, bool outline, int& out_w, int& out_h);
    void prune_cache();
};

} // namespace ihanashi
