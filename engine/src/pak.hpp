#pragma once

#include <SDL.h>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

namespace ihanashi {

struct PakEntry {
    uint64_t offset = 0;
    uint64_t size = 0;
};

class PakArchive {
public:
    PakArchive() = default;
    ~PakArchive();

    bool open(const std::string& pak_path);
    void close();
    bool is_open() const { return fp_ != nullptr; }
    bool has(const std::string& rel_path) const;

    // Thread-safe one-shot read into memory buffer (for JSON, PNG/JPG, SE, Voice)
    bool read_bytes(const std::string& rel_path, std::vector<uint8_t>& out);

    // Lock-free concurrent read using a caller-owned FILE* obtained from open_raw_fp().
    // Safe across background worker threads because entries_ is immutable after open().
    std::FILE* open_raw_fp() const;
    bool read_bytes_with_fp(std::FILE* f, const std::string& rel_path, std::vector<uint8_t>& out) const;

    // Returns a dedicated SDL_RWops sub-stream with its own FILE* handle (safe for SDL2_mixer audio thread!)
    // Falls back to SDL_RWFromFile(asset_path(rel_path), "rb") if not in pak.
    SDL_RWops* open_rw(const std::string& rel_path) const;

private:
    std::string pak_path_;
    std::FILE* fp_ = nullptr;
    SDL_mutex* io_mtx_ = nullptr;
    std::unordered_map<std::string, PakEntry> entries_;
};

// Global archive accessor (initialized once in main.cpp before AssetManager/AudioManager/VM)
PakArchive& global_pak();

// Helper: read UTF-8 text from pak or fallback filesystem
bool read_asset_text(const std::string& rel_path, std::string& out);

} // namespace ihanashi
