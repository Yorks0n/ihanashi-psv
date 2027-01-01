#include "text.hpp"
#include "common.hpp"
#include "pak.hpp"
#include <algorithm>
#include <cstdio>
#include <fstream>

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

uint32_t decode_utf8_cp(const std::string& s, size_t& i, size_t& out_len) {
    unsigned char c0 = static_cast<unsigned char>(s[i]);
    if ((c0 & 0x80) == 0) {
        out_len = 1;
        return c0;
    } else if ((c0 & 0xE0) == 0xC0 && i + 1 < s.size()) {
        out_len = 2;
        return ((c0 & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
    } else if ((c0 & 0xF0) == 0xE0 && i + 2 < s.size()) {
        out_len = 3;
        return ((c0 & 0x0F) << 12) |
               ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
               (static_cast<unsigned char>(s[i + 2]) & 0x3F);
    } else if ((c0 & 0xF8) == 0xF0 && i + 3 < s.size()) {
        out_len = 4;
        return ((c0 & 0x07) << 18) |
               ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
               ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
               (static_cast<unsigned char>(s[i + 3]) & 0x3F);
    }
    out_len = 1;
    return c0;
}

std::vector<std::string> split_utf8_chars(const std::string& s) {
    std::vector<std::string> out;
    out.reserve(s.size() / 2 + 1);
    size_t i = 0;
    while (i < s.size()) {
        size_t len = 1;
        decode_utf8_cp(s, i, len);
        if (i + len > s.size()) len = s.size() - i;
        out.push_back(s.substr(i, len));
        i += len;
    }
    return out;
}

int quantize_font_px(int px_size) {
    if (px_size <= 14) return static_cast<int>(std::lround(16 * SCALE_Y));      // 12px (ruby/hints)
    if (px_size <= 18) return static_cast<int>(std::lround(22 * SCALE_Y));      // 17px (small UI)
    if (px_size <= 22) return static_cast<int>(std::lround(26 * SCALE_Y));      // 20px (names/menus)
    if (px_size <= 28) return static_cast<int>(std::lround(32 * SCALE_Y));      // 24px (dialogue/headers)
    return std::clamp(px_size, 29, 48);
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

    // Load the entire 22MB CJK TTC into RAM once so FreeType NEVER touches slow PSV flash again.
    {
        std::ifstream ifs(font_path_, std::ios::binary | std::ios::ate);
        if (ifs) {
            std::streamsize sz = ifs.tellg();
            if (sz > 0) {
                ifs.seekg(0, std::ios::beg);
                font_bytes_.resize(static_cast<size_t>(sz));
                if (!ifs.read(reinterpret_cast<char*>(font_bytes_.data()), sz)) {
                    font_bytes_.clear();
                } else {
                    std::printf("[Text] Loaded font into RAM: %.1f MB\n", sz / (1024.0 * 1024.0));
                }
            }
        }
        if (font_bytes_.empty() && global_pak().is_open()) {
            if (global_pak().read_bytes("font/game.ttc", font_bytes_) && !font_bytes_.empty()) {
                std::printf("[Text] Loaded font from assets.pak into RAM: %.1f MB\n",
                            font_bytes_.size() / (1024.0 * 1024.0));
            }
        }
    }

    // Pre-open all 4 quantized PSV font tiers at startup so opening menus never stalls!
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
    prebake_queue_.clear();
    for (auto& d : dlg_lru_) d.clear();
    dlg_lru_.clear();
    dlg_idx_.clear();

    for (auto& kv : line_cache_) {
        if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    }
    line_cache_.clear();
    for (auto& kv : fonts_) {
        if (kv.second.fill) TTF_CloseFont(kv.second.fill);
        if (kv.second.outline) TTF_CloseFont(kv.second.outline);
    }
    fonts_.clear();
    advance_cache_.clear();
    font_bytes_.clear();
    TTF_Quit();
    renderer_ = nullptr;
}

TextRenderer::FontPair TextRenderer::get_font(int px_size) {
    int q = quantize_font_px(px_size);
    auto it = fonts_.find(q);
    if (it != fonts_.end()) return it->second;

    FontPair fp;
    fp.tier_px = q;
    if (!font_bytes_.empty()) {
        SDL_RWops* rw1 = SDL_RWFromConstMem(font_bytes_.data(), static_cast<int>(font_bytes_.size()));
        SDL_RWops* rw2 = SDL_RWFromConstMem(font_bytes_.data(), static_cast<int>(font_bytes_.size()));
        if (rw1) fp.fill = TTF_OpenFontRW(rw1, 1, q);
        if (rw2) fp.outline = TTF_OpenFontRW(rw2, 1, q);
    } else {
        fp.fill = TTF_OpenFont(font_path_.c_str(), q);
        fp.outline = TTF_OpenFont(font_path_.c_str(), q);
    }
    if (fp.outline) {
        TTF_SetFontOutline(fp.outline, 2);
    }
    if (fp.fill) {
        fonts_[q] = fp;
    }
    return fp;
}

int TextRenderer::get_glyph_advance(const FontPair& fp, uint32_t cp) {
    if (!fp.fill) return fp.tier_px;
    uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(fp.tier_px)) << 32) | cp;
    auto it = advance_cache_.find(key);
    if (it != advance_cache_.end()) return it->second;

    int adv = fp.tier_px;
#if defined(SDL_TTF_VERSION_ATLEAST) && SDL_TTF_VERSION_ATLEAST(2, 0, 18)
    if (TTF_GlyphMetrics32(fp.fill, cp, nullptr, nullptr, nullptr, nullptr, &adv) != 0 || adv <= 0) {
        adv = fp.tier_px;
    }
#else
    if (cp <= 0xFFFF) {
        if (TTF_GlyphMetrics(fp.fill, static_cast<Uint16>(cp), nullptr, nullptr, nullptr, nullptr, &adv) != 0 || adv <= 0) {
            adv = fp.tier_px;
        }
    }
#endif
    advance_cache_.emplace(key, adv);
    return adv;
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
    std::snprintf(key_buf, sizeof(key_buf), "%d|%u,%u,%u|%d|", quantize_font_px(px_size), color.r, color.g, color.b, outline ? 1 : 0);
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
    int w = 0;
    size_t i = 0;
    while (i < utf8.size()) {
        size_t len = 1;
        uint32_t cp = decode_utf8_cp(utf8, i, len);
        w += get_glyph_advance(fp, cp);
        i += len;
    }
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

// O(N) fast line wrapper using cached per-codepoint glyph advances (zero O(N^2) TTF_SizeUTF8!)
std::vector<WrappedLine> TextRenderer::wrap_text_fast(const std::string& utf8, const FontPair& fp,
                                                      int max_logical_w,
                                                      std::vector<std::vector<int>>* out_prefixes) {
    std::vector<WrappedLine> lines;
    if (out_prefixes) out_prefixes->clear();
    if (!fp.fill) return lines;

    int max_px = sw(static_cast<float>(max_logical_w));
    std::string cur;
    std::vector<int> cur_pref;
    cur_pref.push_back(0);
    int cur_w = 0;
    int cur_start = 0;
    int cur_count = 0;
    int cp_idx = 0;

    size_t i = 0;
    while (i < utf8.size()) {
        size_t len = 1;
        uint32_t cp = decode_utf8_cp(utf8, i, len);
        if (i + len > utf8.size()) len = utf8.size() - i;

        if (cp == '\n') {
            lines.push_back({std::move(cur), cur_start, cur_count});
            if (out_prefixes) out_prefixes->push_back(std::move(cur_pref));
            cur.clear();
            cur_pref.clear();
            cur_pref.push_back(0);
            cur_w = 0;
            cur_start = cp_idx + 1;
            cur_count = 0;
            ++cp_idx;
            i += len;
            continue;
        }

        std::string ch = utf8.substr(i, len);
        int adv = get_glyph_advance(fp, cp);
        if (cur_w + adv > max_px && cur_count > 0 && !is_no_line_start(ch)) {
            lines.push_back({std::move(cur), cur_start, cur_count});
            if (out_prefixes) out_prefixes->push_back(std::move(cur_pref));
            cur = std::move(ch);
            cur_pref.clear();
            cur_pref.push_back(0);
            cur_pref.push_back(adv);
            cur_w = adv;
            cur_start = cp_idx;
            cur_count = 1;
        } else {
            cur += ch;
            cur_w += adv;
            cur_pref.push_back(cur_w);
            ++cur_count;
        }
        ++cp_idx;
        i += len;
    }

    if (!cur.empty() || lines.empty()) {
        lines.push_back({std::move(cur), cur_start, cur_count});
        if (out_prefixes) out_prefixes->push_back(std::move(cur_pref));
    }
    return lines;
}

std::vector<WrappedLine> TextRenderer::wrap_text(const std::string& utf8, int logical_size, int max_logical_w) {
    int px = std::max(8, static_cast<int>(std::lround(logical_size * SCALE_Y)));
    auto fp = get_font(px);
    return wrap_text_fast(utf8, fp, max_logical_w, nullptr);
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

std::string TextRenderer::make_dlg_key(const std::string& utf8, int px, int max_logical_w, SDL_Color color) const {
    char kbuf[80];
    std::snprintf(kbuf, sizeof(kbuf), "%d|%d|%u,%u,%u|", quantize_font_px(px), max_logical_w, color.r, color.g, color.b);
    return std::string(kbuf) + utf8;
}

TextRenderer::DialogueEntry* TextRenderer::get_or_build_dialogue(const std::string& utf8, int max_logical_w,
                                                                 int logical_size, SDL_Color color) {
    if (utf8.empty() || !renderer_) return nullptr;
    int px = std::max(8, static_cast<int>(std::lround(logical_size * SCALE_Y)));
    std::string cache_key = make_dlg_key(utf8, px, max_logical_w, color);

    auto it = dlg_idx_.find(cache_key);
    if (it != dlg_idx_.end()) {
        dlg_lru_.splice(dlg_lru_.begin(), dlg_lru_, it->second);
        return &(*it->second);
    }

    auto fp = get_font(px);
    std::vector<std::vector<int>> prefixes;
    auto wrapped = wrap_text_fast(utf8, fp, max_logical_w, &prefixes);

    DialogueEntry entry;
    entry.key = cache_key;
    entry.lines.reserve(wrapped.size());
    for (size_t i = 0; i < wrapped.size(); ++i) {
        CachedDialogueLine cl;
        cl.line = std::move(wrapped[i]);
        if (i < prefixes.size()) {
            cl.prefix_px = std::move(prefixes[i]);
        }
        if (!cl.line.text.empty() && fp.fill) {
            cl.tex = create_outlined_texture(cl.line.text, px, color, true, cl.tex_w, cl.tex_h);
        }
        entry.lines.push_back(std::move(cl));
    }

    while (dlg_lru_.size() >= MAX_DLG_CACHE) {
        auto& back = dlg_lru_.back();
        dlg_idx_.erase(back.key);
        back.clear();
        dlg_lru_.pop_back();
    }

    dlg_lru_.push_front(std::move(entry));
    dlg_idx_[dlg_lru_.front().key] = dlg_lru_.begin();
    return &dlg_lru_.front();
}

void TextRenderer::queue_prebake_dialogue(const std::string& utf8, int max_logical_w,
                                          int logical_size, SDL_Color color) {
    if (utf8.empty() || !renderer_) return;
    int px = std::max(8, static_cast<int>(std::lround(logical_size * SCALE_Y)));
    std::string cache_key = make_dlg_key(utf8, px, max_logical_w, color);
    if (dlg_idx_.count(cache_key)) return;
    if (prebake_queue_.size() >= 3) return;
    for (const auto& q : prebake_queue_) {
        if (q.utf8 == utf8 && q.max_logical_w == max_logical_w && q.logical_size == logical_size) return;
    }
    prebake_queue_.push_back({utf8, max_logical_w, logical_size, color});
}

void TextRenderer::pump_prebake(int max_items) {
    if (!renderer_ || max_items <= 0) return;
    for (int i = 0; i < max_items && !prebake_queue_.empty(); ++i) {
        PrebakeReq req = std::move(prebake_queue_.front());
        prebake_queue_.pop_front();
        get_or_build_dialogue(req.utf8, req.max_logical_w, req.logical_size, req.color);
    }
}

void TextRenderer::draw_dialogue(const std::string& utf8, const std::vector<RubyMark>& rubies,
                                 int visible_cps, float lx, float ly, int max_logical_w,
                                 int logical_size, int line_spacing, SDL_Color color) {
    if (utf8.empty() || visible_cps <= 0 || !renderer_) return;

    DialogueEntry* entry = get_or_build_dialogue(utf8, max_logical_w, logical_size, color);
    if (!entry) return;

    float cur_y = ly;
    int step_y = logical_size + line_spacing;
    int base_dx = sx(lx);

    for (const auto& cl : entry->lines) {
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
