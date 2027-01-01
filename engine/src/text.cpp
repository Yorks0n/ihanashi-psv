#include "text.hpp"
#include "common.hpp"
#include <algorithm>
#include <cstdio>

namespace ihanashi {

namespace {

bool is_no_line_start(const std::string& ch) {
    static const char* kForbiddenStart[] = {
        "。", "、", "，", "．", "！", "？", "：", "；", "」", "』", "）", "】", "》", "”", "’",
        "…", "—", ".", ",", "!", "?", ")", "]", "}", "ー", "っ", "ッ"
    };
    for (const char* s : kForbiddenStart) {
        if (ch == s) return true;
    }
    return false;
}

std::vector<std::string> split_utf8_chars(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 1;
        if ((c & 0x80) == 0) len = 1;
        else if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > s.size()) len = s.size() - i;
        out.push_back(s.substr(i, len));
        i += len;
    }
    return out;
}

} // namespace

TextRenderer::~TextRenderer() {
    shutdown();
}

bool TextRenderer::init(SDL_Renderer* renderer) {
    renderer_ = renderer;
    if (TTF_Init() < 0) {
        std::printf("[Text] TTF_Init failed: %s\n", TTF_GetError());
        return false;
    }
    font_path_ = asset_path("font/game.ttc");
    // Pre-open default dialogue font size
    auto fp = get_font(std::max(10, static_cast<int>(std::lround(26 * SCALE_Y))));
    if (!fp.fill) {
        std::printf("[Text] Failed to open font: %s (%s)\n", font_path_.c_str(), TTF_GetError());
        return false;
    }
    return true;
}

void TextRenderer::shutdown() {
    for (auto& kv : line_cache_) {
        if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    }
    line_cache_.clear();
    for (auto& kv : fonts_) {
        if (kv.second.fill) TTF_CloseFont(kv.second.fill);
        if (kv.second.outline) TTF_CloseFont(kv.second.outline);
    }
    fonts_.clear();
    TTF_Quit();
    renderer_ = nullptr;
}

TextRenderer::FontPair TextRenderer::get_font(int px_size) {
    px_size = std::clamp(px_size, 8, 64);
    auto it = fonts_.find(px_size);
    if (it != fonts_.end()) return it->second;

    FontPair fp;
    fp.fill = TTF_OpenFont(font_path_.c_str(), px_size);
    fp.outline = TTF_OpenFont(font_path_.c_str(), px_size);
    if (fp.outline) {
        TTF_SetFontOutline(fp.outline, 2);
    }
    if (fp.fill) {
        fonts_[px_size] = fp;
    }
    return fp;
}

void TextRenderer::prune_cache() {
    if (line_cache_.size() <= MAX_LINE_CACHE) return;
    // Drop oldest half
    std::vector<std::pair<uint32_t, std::string>> order;
    order.reserve(line_cache_.size());
    for (const auto& kv : line_cache_) {
        order.emplace_back(kv.second.last_used, kv.first);
    }
    std::sort(order.begin(), order.end());
    size_t to_remove = line_cache_.size() / 2;
    for (size_t i = 0; i < to_remove; ++i) {
        auto it = line_cache_.find(order[i].second);
        if (it != line_cache_.end()) {
            if (it->second.tex) SDL_DestroyTexture(it->second.tex);
            line_cache_.erase(it);
        }
    }
}

SDL_Texture* TextRenderer::render_outlined_line(const std::string& utf8, int px_size, SDL_Color color, bool outline, int& out_w, int& out_h) {
    out_w = 0;
    out_h = 0;
    if (!renderer_ || utf8.empty()) return nullptr;

    ++frame_tick_;
    char key_buf[64];
    std::snprintf(key_buf, sizeof(key_buf), "%d|%u,%u,%u|%d|", px_size, color.r, color.g, color.b, outline ? 1 : 0);
    std::string cache_key = std::string(key_buf) + utf8;

    auto it = line_cache_.find(cache_key);
    if (it != line_cache_.end()) {
        it->second.last_used = frame_tick_;
        out_w = it->second.w;
        out_h = it->second.h;
        return it->second.tex;
    }

    auto fp = get_font(px_size);
    if (!fp.fill) return nullptr;

    SDL_Surface* fg = TTF_RenderUTF8_Blended(fp.fill, utf8.c_str(), color);
    if (!fg) return nullptr;

    SDL_Surface* final_surf = fg;
    if (outline && fp.outline) {
        SDL_Color black = {0, 0, 0, 235};
        SDL_Surface* bg = TTF_RenderUTF8_Blended(fp.outline, utf8.c_str(), black);
        if (bg) {
            SDL_Rect dst = {2, 2, fg->w, fg->h};
            SDL_SetSurfaceBlendMode(fg, SDL_BLENDMODE_BLEND);
            SDL_BlitSurface(fg, nullptr, bg, &dst);
            SDL_FreeSurface(fg);
            final_surf = bg;
        }
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer_, final_surf);
    out_w = final_surf->w;
    out_h = final_surf->h;
    SDL_FreeSurface(final_surf);

    if (!tex) return nullptr;
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    prune_cache();
    line_cache_[cache_key] = {tex, out_w, out_h, frame_tick_};
    return tex;
}

int TextRenderer::measure_logical_width(const std::string& utf8, int logical_size) {
    if (utf8.empty()) return 0;
    int px = std::max(8, static_cast<int>(std::lround(logical_size * SCALE_Y)));
    auto fp = get_font(px);
    if (!fp.fill) return 0;
    int w = 0, h = 0;
    TTF_SizeUTF8(fp.fill, utf8.c_str(), &w, &h);
    return static_cast<int>(std::lround(w / SCALE_X));
}

void TextRenderer::draw_text(const std::string& utf8, float lx, float ly, int logical_size,
                             SDL_Color color, bool outline, int align, float box_w) {
    if (utf8.empty() || !renderer_) return;
    int px = std::max(8, static_cast<int>(std::lround(logical_size * SCALE_Y)));
    int tw = 0, th = 0;
    SDL_Texture* tex = render_outlined_line(utf8, px, color, outline, tw, th);
    if (!tex) return;
    SDL_SetTextureAlphaMod(tex, color.a);

    int dx = sx(lx);
    int dy = sy(ly);
    if (align == 1 && box_w > 0.0f) {
        dx = sx(lx) + (sw(box_w) - tw) / 2;
    } else if (align == 2 && box_w > 0.0f) {
        dx = sx(lx) + sw(box_w) - tw;
    }
    SDL_Rect dst = {dx, dy, tw, th};
    SDL_RenderCopy(renderer_, tex, nullptr, &dst);
}

std::vector<WrappedLine> TextRenderer::wrap_text(const std::string& utf8, int logical_size, int max_logical_w) {
    std::vector<WrappedLine> lines;
    auto chars = split_utf8_chars(utf8);
    int px = std::max(8, static_cast<int>(std::lround(logical_size * SCALE_Y)));
    auto fp = get_font(px);
    if (!fp.fill) return lines;

    int max_px = sw(static_cast<float>(max_logical_w));
    std::string cur;
    int cur_start = 0;
    int cur_count = 0;

    for (int i = 0; i < static_cast<int>(chars.size()); ++i) {
        const std::string& ch = chars[i];
        if (ch == "\n") {
            lines.push_back({cur, cur_start, cur_count});
            cur.clear();
            cur_start = i + 1;
            cur_count = 0;
            continue;
        }
        std::string trial = cur + ch;
        int w = 0, h = 0;
        TTF_SizeUTF8(fp.fill, trial.c_str(), &w, &h);
        if (w > max_px && cur_count > 0 && !is_no_line_start(ch)) {
            lines.push_back({cur, cur_start, cur_count});
            cur = ch;
            cur_start = i;
            cur_count = 1;
        } else {
            cur = trial;
            cur_count++;
        }
    }
    if (!cur.empty() || lines.empty()) {
        lines.push_back({cur, cur_start, cur_count});
    }
    return lines;
}

int TextRenderer::count_codepoints(const std::string& utf8) {
    int count = 0;
    for (unsigned char c : utf8) {
        if ((c & 0xC0) != 0x80) ++count;
    }
    return count;
}

std::string TextRenderer::substr_codepoints(const std::string& utf8, int start_cp, int count_cp) {
    if (count_cp <= 0) return "";
    auto chars = split_utf8_chars(utf8);
    std::string out;
    int end_cp = std::min(static_cast<int>(chars.size()), start_cp + count_cp);
    for (int i = std::max(0, start_cp); i < end_cp; ++i) {
        out += chars[i];
    }
    return out;
}

void TextRenderer::draw_dialogue(const std::string& utf8, const std::vector<RubyMark>& rubies,
                                 int visible_cps, float lx, float ly, int max_logical_w,
                                 int logical_size, int line_spacing, SDL_Color color) {
    if (utf8.empty() || visible_cps <= 0) return;
    auto lines = wrap_text(utf8, logical_size, max_logical_w);
    float cur_y = ly;
    int step_y = logical_size + line_spacing;

    for (const auto& ln : lines) {
        if (ln.start_cp >= visible_cps) break;
        int show_n = std::min(ln.cp_count, visible_cps - ln.start_cp);
        std::string part = substr_codepoints(ln.text, 0, show_n);
        draw_text(part, lx, cur_y, logical_size, color, true);

        // Draw ruby annotations attached to visible characters on this line
        for (const auto& rb : rubies) {
            if (rb.char_index >= ln.start_cp && rb.char_index < ln.start_cp + show_n) {
                int rel_cp = rb.char_index - ln.start_cp;
                std::string prefix = substr_codepoints(ln.text, 0, rel_cp);
                int ox = measure_logical_width(prefix, logical_size);
                draw_text(rb.ruby, lx + static_cast<float>(ox), cur_y - 12.0f, 12, color, true);
            }
        }
        cur_y += static_cast<float>(step_y);
    }
}

} // namespace ihanashi
