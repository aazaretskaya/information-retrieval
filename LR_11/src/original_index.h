#pragma once
#include <fcntl.h>
#include "io.h"

namespace lab11 {

struct OriginalEntry {
    uint64_t term_off;
    uint16_t term_len;
    uint32_t df;
    uint64_t post_off;
};

class OriginalIndexReader {
public:
    OriginalIndexReader() : post_fd_(-1), titles_(nullptr), urls_(nullptr), sources_(nullptr) {}
    ~OriginalIndexReader() {
        if (post_fd_ >= 0) close(post_fd_);
        if (titles_) fclose(titles_);
        if (urls_) fclose(urls_);
        if (sources_) fclose(sources_);
    }

    bool open(const char* dir) {
        if (!read_original_meta(dir, meta_)) return false;
        char path[PATH_MAX];
        join_path(path, sizeof path, dir, "dict.bin");
        FILE* f = fopen(path, "rb");
        if (!f) return false;
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        if (size < 0) { fclose(f); return false; }
        fseek(f, 0, SEEK_SET);
        blob_.resize(static_cast<size_t>(size));
        bool ok = read_exact(f, blob_.data(), blob_.size());
        fclose(f);
        if (!ok) return false;
        size_t p = 0;
        while (p < blob_.size()) {
            if (p + 2 > blob_.size()) return false;
            uint16_t len = 0;
            memcpy(&len, blob_.data() + p, 2);
            p += 2;
            if (p + len + 12 > blob_.size()) return false;
            OriginalEntry e;
            e.term_off = p; e.term_len = len;
            p += len;
            memcpy(&e.df, blob_.data() + p, 4);
            memcpy(&e.post_off, blob_.data() + p + 4, 8);
            p += 12;
            entries_.push(e);
        }
        if (entries_.size() != meta_.nterms) return false;
        join_path(path, sizeof path, dir, "post.bin");
        post_fd_ = ::open(path, O_RDONLY);
        if (post_fd_ < 0) return false;
        post_bytes_ = file_size(path);
        if (post_bytes_ != meta_.postings * 4) return false;
        if (!open_field(dir, "titles.off", "titles.bin", title_offsets_, titles_)) return false;
        if (!open_field(dir, "urls.off", "urls.bin", url_offsets_, urls_)) return false;
        if (!open_field(dir, "sources.off", "sources.bin", source_offsets_, sources_)) return false;
        return true;
    }

    const IndexMeta& meta() const { return meta_; }
    size_t size() const { return entries_.size(); }
    const char* term(size_t i) const { return blob_.data() + entries_[i].term_off; }
    uint16_t term_len(size_t i) const { return entries_[i].term_len; }
    uint32_t df(size_t i) const { return entries_[i].df; }
    uint64_t post_bytes() const { return post_bytes_; }
    uint64_t ndocs() const { return meta_.ndocs; }
    uint64_t nterms() const { return meta_.nterms; }
    uint64_t npostings() const { return meta_.postings; }
    bool stemmed() const { return meta_.stem != 0; }

    bool read_postings(size_t i, Vec<uint32_t>& out) const {
        out.resize(entries_[i].df);
        return pread_all(post_fd_, out.data(), static_cast<size_t>(entries_[i].df) * 4, entries_[i].post_off);
    }

    long lookup(const char* term_value, size_t length) const {
        long lo = 0, hi = static_cast<long>(entries_.size()) - 1;
        while (lo <= hi) {
            long mid = lo + (hi - lo) / 2;
            int c = byte_compare(term(static_cast<size_t>(mid)), term_len(static_cast<size_t>(mid)), term_value, length);
            if (!c) return mid;
            if (c < 0) lo = mid + 1; else hi = mid - 1;
        }
        return -1;
    }

    size_t title(uint32_t doc, char* buffer, size_t capacity) const {
        return read_field(titles_, title_offsets_, doc, buffer, capacity);
    }

    size_t url(uint32_t doc, char* buffer, size_t capacity) const {
        return read_field(urls_, url_offsets_, doc, buffer, capacity);
    }

    size_t source(uint32_t doc, char* buffer, size_t capacity) const {
        return read_field(sources_, source_offsets_, doc, buffer, capacity);
    }

private:
    bool open_field(const char* dir, const char* offsets_name, const char* data_name,
                    Vec<uint64_t>& offsets, FILE*& data) {
        char path[PATH_MAX];
        join_path(path, sizeof path, dir, offsets_name);
        FILE* file = fopen(path, "rb");
        if (!file) return false;
        offsets.resize(static_cast<size_t>(meta_.ndocs + 1));
        bool ok = read_exact(file, offsets.data(), offsets.size() * 8);
        fclose(file);
        if (!ok) return false;
        join_path(path, sizeof path, dir, data_name);
        data = fopen(path, "rb");
        return data != nullptr;
    }

    size_t read_field(FILE* data, const Vec<uint64_t>& offsets, uint32_t doc,
                      char* buffer, size_t capacity) const {
        if (!capacity) return 0;
        if (!data || doc >= meta_.ndocs) { buffer[0] = 0; return 0; }
        uint64_t begin = offsets[doc], end = offsets[doc + 1];
        size_t full = static_cast<size_t>(end - begin), length = full < capacity - 1 ? full : capacity - 1;
        if (begin > static_cast<uint64_t>(LONG_MAX) || fseek(data, static_cast<long>(begin), SEEK_SET) != 0 ||
            fread(buffer, 1, length, data) != length) { buffer[0] = 0; return 0; }
        if (length < full && length) {
            size_t start = length - 1;
            while (start && (static_cast<unsigned char>(buffer[start]) & 0xC0) == 0x80) start--;
            unsigned char lead = static_cast<unsigned char>(buffer[start]);
            size_t need = lead < 0x80 ? 1 : ((lead & 0xE0) == 0xC0 ? 2 : ((lead & 0xF0) == 0xE0 ? 3 : 4));
            if (start + need > length) length = start;
        }
        buffer[length] = 0;
        return length;
    }

    int post_fd_;
    mutable FILE *titles_, *urls_, *sources_;
    uint64_t post_bytes_ = 0;
    IndexMeta meta_;
    Vec<char> blob_;
    Vec<OriginalEntry> entries_;
    Vec<uint64_t> title_offsets_, url_offsets_, source_offsets_;
};

}  // namespace lab11

