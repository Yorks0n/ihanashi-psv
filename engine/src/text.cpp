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
    // Pre-open all 4 quantized PSV font tiers at startup so opening menus never stalls on 22MB TTC!
    static const int kLogicalTiers[4] = {16, 22, 26, 32};
    bool ok = false;
    for (int lsz : kLogicalTiers) {
        auto fp = get_font(std::max(10, static_cast<int>(std::lround(lsz * SCALE_Y))));
        if (fp.fill) ok = true;
    }
    if (!ok) {
        std::printf("[Text] Failed to open font: %s (%s)\n", font_path_.c_str(), TTF_GetError());
        return false;
    }
    return true;
}

void TextRenderer::shutdown() {
    dlg_cache_.clear();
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
    // Quantize to 4 fixed physical tiers matching logical {16, 22, 26, 32} to avoid
    // opening the 22MB CJK TTC file repeatedly on PS Vita when entering new UI screens.
    int q = 24;
    if (px_size <= 14) q = static_cast<int>(std::lround(16 * SCALE_Y));      // 12px (ruby/hints)
    else if (px_size <= 18) q = static_cast<int>(std::lround(22 * SCALE_Y)); // 17px (small UI)
    else if (px_size <= 22) q = static_cast<int>(std::lround(26 * SCALE_Y)); // 20px (names/menus)
    else if (px_size <= 28) q = static_cast<int>(std::lround(32 * SCALE_Y)); // 24px (dialogue/headers)
    else q = std::clamp(px_size, 29, 48);

    auto it = fonts_.find(q);
    if (it != fonts_.end()) return it->second;

    FontPair fp;
    fp.fill = TTF_OpenFont(font_path_.c_str(), q);
    fp.outline = TTF_OpenFont(font_path_.c_str(), q);
    if (fp.outline) {
        TTF_SetFontOutline(fp.outline, 2);
    }
    if (fp.fill) {
        fonts_[q] = fp;
    }
    return fp;
}

void TextRenderer::prune_cache() {
    if (line_cache_.size() <= MAX_LINE_CACHE) return;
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

SDL_Texture* TextRenderer::create_outlined_texture(const std::string& utf8, int px_size, SDL_Color color, bool outline, int& out_w, int& out_h) {
    out_w = 0;
    out_h = 0;
    if (!renderer_ || utf8.empty()) return nullptr;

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
    return tex;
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

    SDL_Texture* tex = create_outlined_texture(utf8, px_size, color, outline, out_w, out_h);
    if (!tex) return nullptr;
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

void TextRenderer::draw_wrapped_static(const std::string& utf8, float lx, float ly, int max_logical_w,
                                       int logical_size, int line_spacing, SDL_Color color, int max_lines) {
    if (utf8.empty() || !renderer_) return;
    // Fast char-count approximation for static backlog rows to avoid per-frame TTF_SizeUTF8
    int approx_chars = std::max(10, max_logical_w / std::max(12, logical_size));
    auto chars = split_utf8_chars(utf8);
    float cur_y = ly;
    int step_y = logical_size + line_spacing;
    int line_no = 0;
    size_t idx = 0;
    while (idx < chars.size() && line_no < max_lines) {
        std::string line;
        int cnt = 0;
        while (idx < chars.size() && cnt < approx_chars) {
            if (chars[idx] == "\n") { ++idx; break; }
            line += chars[idx++];
            ++cnt;
        }
        draw_text(line, lx, cur_y, logical_size, color, true);
        cur_y += static_cast<float>(step_y);
        ++line_no;
    }
}

void TextRenderer::draw_dialogue(const std::string& utf8, const std::vector<RubyMark>& rubies,
                                 int visible_cps, float lx, float ly, int max_logical_w,
                                 int logical_size, int line_spacing, SDL_Color color) {
    if (utf8.empty() || visible_cps <= 0 || !renderer_) return;

    int px = std::max(8, static_cast<int>(std::lround(logical_size * SCALE_Y)));
    char kbuf[80];
    std::snprintf(kbuf, sizeof(kbuf), "%d|%d|%u,%u,%u|", px, max_logical_w, color.r, color.g, color.b);
    std::string cache_key = std::string(kbuf) + utf8;

    // Rebuild dialogue cache ONLY once when the sentence changes (0 FreeType work per typewriter char!)
    if (dlg_cache_.key != cache_key) {
        dlg_cache_.clear();
        dlg_cache_.key = cache_key;
        auto fp = get_font(px);
        auto wrapped = wrap_text(utf8, logical_size, max_logical_w);
        dlg_cache_.lines.reserve(wrapped.size());
        for (auto& wl : wrapped) {
            CachedDialogueLine cl;
            cl.line = std::move(wl);
            cl.prefix_px.reserve(cl.line.cp_count + 1);
            cl.prefix_px.push_back(0);
            if (!cl.line.text.empty() && fp.fill) {
                cl.tex = create_outlined_texture(cl.line.text, px, color, true, cl.tex_w, cl.tex_h);
                auto chars = split_utf8_chars(cl.line.text);
                std::string acc;
                for (const auto& ch : chars) {
                    acc += ch;
                    int pw = 0, ph = 0;
                    TTF_SizeUTF8(fp.fill, acc.c_str(), &pw, &ph);
                    cl.prefix_px.push_back(pw);
                }
            }
            dlg_cache_.lines.push_back(std::move(cl));
        }
    }

    float cur_y = ly;
    int step_y = logical_size + line_spacing;
    int base_dx = sx(lx);

    for (const auto& cl : dlg_cache_.lines) {
        if (cl.line.start_cp >= visible_cps) break;
        int show_n = std::min(cl.line.cp_count, visible_cps - cl.line.start_cp);
        if (cl.tex && show_n > 0) {
            int clip_w = cl.tex_w;
            if (show_n < cl.line.cp_count && show_n < static_cast<int>(cl.prefix_px.size())) {
                // +2 for left outline offset, +2 for right outline halo of last visible char
                clip_w = std::min(cl.tex_w, cl.prefix_px[show_n] + 4);
            }
            if (clip_w > 0) {
                SDL_SetTextureAlphaMod(cl.tex, color.a);
                SDL_Rect src = {0, 0, clip_w, cl.tex_h};
                SDL_Rect dst = {base_dx, sy(cur_y), clip_w, cl.tex_h};
                SDL_RenderCopy(renderer_, cl.tex, &src, &dst);
            }
        }

        // Draw ruby annotations attached to visible characters on this line
        for (const auto& rb : rubies) {
            if (rb.char_index >= cl.line.start_cp && rb.char_index < cl.line.start_cp + show_n) {
                int rel_cp = rb.char_index - cl.line.start_cp;
                int px_off = (rel_cp >= 0 && rel_cp < static_cast<int>(cl.prefix_px.size())) ? cl.prefix_px[rel_cp] : 0;
                float lx_off = static_cast<float>(px_off) / SCALE_X;
                draw_text(rb.ruby, lx + lx_off, cur_y - 15.0f, 15, color, true);
            }
        }
        cur_y += static_cast<float>(step_y);
    }
}

} // namespace ihanashi
