#pragma once
#include <cerrno>
#include <climits>
#include <ctime>
#include <sys/stat.h>
#include <unistd.h>
#include "ds.h"

namespace lab11 {

using lab::Vec;

inline void join_path(char* out, size_t cap, const char* dir, const char* name) {
    size_t n = strlen(dir);
    snprintf(out, cap, "%s%s%s", dir, n && dir[n - 1] == '/' ? "" : "/", name);
}

inline bool ensure_directory(const char* path) {
    struct stat st;
    if (stat(path, &st) == 0) return S_ISDIR(st.st_mode);
    return mkdir(path, 0755) == 0;
}

inline uint64_t file_size(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 ? static_cast<uint64_t>(st.st_size) : 0;
}

inline bool copy_file(const char* from, const char* to) {
    FILE* in = fopen(from, "rb");
    if (!in) return false;
    FILE* out = fopen(to, "wb");
    if (!out) { fclose(in); return false; }
    unsigned char buffer[1 << 16];
    bool ok = true;
    for (;;) {
        size_t n = fread(buffer, 1, sizeof buffer, in);
        if (n && fwrite(buffer, 1, n, out) != n) { ok = false; break; }
        if (n < sizeof buffer) { if (ferror(in)) ok = false; break; }
    }
    if (fclose(out) != 0) ok = false;
    fclose(in);
    return ok;
}

inline bool read_exact(FILE* f, void* p, size_t n) { return n == 0 || fread(p, 1, n, f) == n; }
inline bool write_exact(FILE* f, const void* p, size_t n) { return n == 0 || fwrite(p, 1, n, f) == n; }

inline bool pread_all(int fd, void* buf, size_t n, uint64_t off) {
    char* p = static_cast<char*>(buf);
    while (n) {
        ssize_t r = pread(fd, p, n, static_cast<off_t>(off));
        if (r <= 0) return false;
        p += r;
        n -= static_cast<size_t>(r);
        off += static_cast<uint64_t>(r);
    }
    return true;
}

inline double now_seconds() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
}

inline int byte_compare(const char* a, size_t an, const char* b, size_t bn) {
    return lab::bytes_cmp(a, an, b, bn);
}

struct IndexMeta {
    uint64_t ndocs = 0;
    uint64_t nterms = 0;
    uint64_t postings = 0;
    int stem = 0;
    char codec[16] = {0};
    uint32_t dict_block = 0;
};

inline bool read_original_meta(const char* dir, IndexMeta& m) {
    char path[PATH_MAX];
    join_path(path, sizeof path, dir, "meta.txt");
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    unsigned long long nd = 0, nt = 0, np = 0;
    int stem = 0;
    int got = fscanf(f, "ndocs %llu nterms %llu postings %llu stem %d", &nd, &nt, &np, &stem);
    fclose(f);
    if (got != 4) return false;
    m.ndocs = nd; m.nterms = nt; m.postings = np; m.stem = stem;
    return true;
}

inline bool read_compressed_meta(const char* dir, IndexMeta& m) {
    char path[PATH_MAX];
    join_path(path, sizeof path, dir, "meta.txt");
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    unsigned long long nd = 0, nt = 0, np = 0;
    unsigned block = 0;
    int stem = 0;
    char codec[16] = {0};
    int got = fscanf(f, "ndocs %llu nterms %llu postings %llu stem %d codec %15s dict_block %u",
                     &nd, &nt, &np, &stem, codec, &block);
    fclose(f);
    if (got != 6) return false;
    m.ndocs = nd; m.nterms = nt; m.postings = np; m.stem = stem;
    memcpy(m.codec, codec, strlen(codec) + 1); m.dict_block = block;
    return true;
}

}  // namespace lab11

