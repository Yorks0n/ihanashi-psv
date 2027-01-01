#include "pak.hpp"
#include "common.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>

namespace ihanashi {

namespace {

struct SubStreamCtx {
    std::FILE* fp = nullptr;
    int64_t base = 0;
    int64_t size = 0;
    int64_t pos = 0;
};

Sint64 SDLCALL sub_size(SDL_RWops* rw) {
    auto* ctx = static_cast<SubStreamCtx*>(rw->hidden.unknown.data1);
    return ctx ? ctx->size : -1;
}

Sint64 SDLCALL sub_seek(SDL_RWops* rw, Sint64 offset, int whence) {
    auto* ctx = static_cast<SubStreamCtx*>(rw->hidden.unknown.data1);
    if (!ctx || !ctx->fp) return -1;
    int64_t target = ctx->pos;
    if (whence == RW_SEEK_SET) target = offset;
    else if (whence == RW_SEEK_CUR) target = ctx->pos + offset;
    else if (whence == RW_SEEK_END) target = ctx->size + offset;
    else return -1;

    if (target < 0) target = 0;
    if (target > ctx->size) target = ctx->size;
    if (std::fseek(ctx->fp, static_cast<long>(ctx->base + target), SEEK_SET) != 0) {
        return -1;
    }
    ctx->pos = target;
    return ctx->pos;
}

size_t SDLCALL sub_read(SDL_RWops* rw, void* ptr, size_t size, size_t maxnum) {
    auto* ctx = static_cast<SubStreamCtx*>(rw->hidden.unknown.data1);
    if (!ctx || !ctx->fp || size == 0 || maxnum == 0) return 0;
    int64_t avail = ctx->size - ctx->pos;
    if (avail <= 0) return 0;
    size_t max_objs = static_cast<size_t>(avail / static_cast<int64_t>(size));
    size_t to_read = std::min(maxnum, max_objs);
    if (to_read == 0) return 0;
    size_t got = std::fread(ptr, size, to_read, ctx->fp);
    ctx->pos += static_cast<int64_t>(got * size);
    return got;
}

size_t SDLCALL sub_write(SDL_RWops* /*rw*/, const void* /*ptr*/, size_t /*size*/, size_t /*num*/) {
    return 0;
}

int SDLCALL sub_close(SDL_RWops* rw) {
    if (rw) {
        auto* ctx = static_cast<SubStreamCtx*>(rw->hidden.unknown.data1);
        if (ctx) {
            if (ctx->fp) std::fclose(ctx->fp);
            delete ctx;
            rw->hidden.unknown.data1 = nullptr;
        }
        SDL_FreeRW(rw);
    }
    return 0;
}

} // namespace

PakArchive& global_pak() {
    static PakArchive instance;
    return instance;
}

PakArchive::~PakArchive() {
    close();
}

bool PakArchive::open(const std::string& pak_path) {
    close();
    std::FILE* f = std::fopen(pak_path.c_str(), "rb");
    if (!f) return false;

    uint8_t hdr[16];
    if (std::fread(hdr, 1, 16, f) != 16 || std::memcmp(hdr, "IHPK", 4) != 0) {
        std::fclose(f);
        return false;
    }

    uint32_t version = 0, count = 0, index_size = 0;
    std::memcpy(&version, hdr + 4, 4);
    std::memcpy(&count, hdr + 8, 4);
    std::memcpy(&index_size, hdr + 12, 4);
    if (version != 1 || index_size > 64 * 1024 * 1024) {
        std::fclose(f);
        return false;
    }

    std::vector<uint8_t> idx(index_size);
    if (std::fread(idx.data(), 1, index_size, f) != index_size) {
        std::fclose(f);
        return false;
    }

    entries_.reserve(count);
    size_t p = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (p + 2 > idx.size()) break;
        uint16_t plen = 0;
        std::memcpy(&plen, idx.data() + p, 2);
        p += 2;
        if (p + plen + 16 > idx.size()) break;
        std::string path(reinterpret_cast<const char*>(idx.data() + p), plen);
        p += plen;
        uint64_t off = 0, sz = 0;
        std::memcpy(&off, idx.data() + p, 8);
        std::memcpy(&sz, idx.data() + p + 8, 8);
        p += 16;
        entries_.emplace(std::move(path), PakEntry{off, sz});
    }

    pak_path_ = pak_path;
    std::setvbuf(f, nullptr, _IOFBF, 64 * 1024);
    if (!io_mtx_) io_mtx_ = SDL_CreateMutex();
    fp_ = f;
    std::printf("[Pak] Opened %s (%u entries)\n", pak_path.c_str(), static_cast<unsigned>(entries_.size()));
    return true;
}

void PakArchive::close() {
    if (io_mtx_) SDL_LockMutex(io_mtx_);
    if (fp_) {
        std::fclose(fp_);
        fp_ = nullptr;
    }
    entries_.clear();
    pak_path_.clear();
    if (io_mtx_) {
        SDL_UnlockMutex(io_mtx_);
        SDL_DestroyMutex(io_mtx_);
        io_mtx_ = nullptr;
    }
}

bool PakArchive::has(const std::string& rel_path) const {
    return entries_.find(rel_path) != entries_.end();
}

bool PakArchive::read_bytes(const std::string& rel_path, std::vector<uint8_t>& out) {
    auto it = entries_.find(rel_path);
    if (it == entries_.end() || !fp_) return false;
    if (io_mtx_) SDL_LockMutex(io_mtx_);
    bool ok = false;
    if (fp_) {
        out.resize(static_cast<size_t>(it->second.size));
        if (it->second.size == 0) {
            ok = true;
        } else if (std::fseek(fp_, static_cast<long>(it->second.offset), SEEK_SET) == 0) {
            size_t got = std::fread(out.data(), 1, out.size(), fp_);
            ok = (got == out.size());
        }
    }
    if (io_mtx_) SDL_UnlockMutex(io_mtx_);
    return ok;
}

std::FILE* PakArchive::open_raw_fp() const {
    if (pak_path_.empty()) return nullptr;
    std::FILE* f = std::fopen(pak_path_.c_str(), "rb");
    if (f) {
        std::setvbuf(f, nullptr, _IOFBF, 64 * 1024);
    }
    return f;
}

bool PakArchive::read_bytes_with_fp(std::FILE* f, const std::string& rel_path, std::vector<uint8_t>& out) const {
    if (!f) return false;
    auto it = entries_.find(rel_path);
    if (it == entries_.end()) return false;
    out.resize(static_cast<size_t>(it->second.size));
    if (it->second.size == 0) return true;
    if (std::fseek(f, static_cast<long>(it->second.offset), SEEK_SET) != 0) return false;
    size_t got = std::fread(out.data(), 1, out.size(), f);
    return got == out.size();
}

SDL_RWops* PakArchive::open_rw(const std::string& rel_path) const {
    auto it = entries_.find(rel_path);
    if (it != entries_.end() && !pak_path_.empty()) {
        std::FILE* f = std::fopen(pak_path_.c_str(), "rb");
        if (!f) return nullptr;
        std::setvbuf(f, nullptr, _IOFBF, 64 * 1024);
        if (std::fseek(f, static_cast<long>(it->second.offset), SEEK_SET) != 0) {
            std::fclose(f);
            return nullptr;
        }
        SDL_RWops* rw = SDL_AllocRW();
        if (!rw) {
            std::fclose(f);
            return nullptr;
        }
        auto* ctx = new SubStreamCtx{f, static_cast<int64_t>(it->second.offset), static_cast<int64_t>(it->second.size), 0};
        rw->size = sub_size;
        rw->seek = sub_seek;
        rw->read = sub_read;
        rw->write = sub_write;
        rw->close = sub_close;
        rw->type = SDL_RWOPS_UNKNOWN;
        rw->hidden.unknown.data1 = ctx;
        return rw;
    }
    return SDL_RWFromFile(asset_path(rel_path).c_str(), "rb");
}

bool read_asset_text(const std::string& rel_path, std::string& out) {
    if (global_pak().is_open()) {
        std::vector<uint8_t> buf;
        if (global_pak().read_bytes(rel_path, buf)) {
            out.assign(reinterpret_cast<const char*>(buf.data()), buf.size());
            return true;
        }
    }
    std::ifstream ifs(asset_path(rel_path), std::ios::binary);
    if (!ifs) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    out = oss.str();
    return true;
}

} // namespace ihanashi
