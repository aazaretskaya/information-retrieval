#pragma once
#include <fcntl.h>
#include "compression.h"

namespace lab11 {

static const char DICT_MAGIC[8] = {'L','R','1','1','D','C','T','1'};

struct CompressedEntry {
    uint32_t df = 0;
    uint64_t post_off = 0;
    uint64_t post_bytes = 0;
};

struct CompressionStats {
    uint64_t input_dict_bytes = 0;
    uint64_t input_post_bytes = 0;
    uint64_t output_dict_bytes = 0;
    uint64_t output_post_bytes = 0;
    uint64_t exact_post_bits = 0;
    double seconds = 0;
};

inline bool write_dictionary_header(FILE* dict, uint32_t block_size, uint64_t nterms, uint64_t nblocks) {
    uint32_t version = 1;
    return write_exact(dict, DICT_MAGIC, 8) && write_exact(dict, &version, 4) &&
           write_exact(dict, &block_size, 4) && write_exact(dict, &nterms, 8) &&
           write_exact(dict, &nblocks, 8);
}

inline bool write_term_record(FILE* dict, const char* term, uint16_t length,
                              const char* previous, uint16_t previous_length, bool first,
                              uint32_t df, uint64_t post_bytes) {
    if (post_bytes > 0xFFFFFFFFULL) return false;
    if (first) {
        if (!write_exact(dict, &length, 2) || !write_exact(dict, term, length)) return false;
    } else {
        uint16_t prefix = common_prefix(previous, previous_length, term, length);
        uint16_t suffix = static_cast<uint16_t>(length - prefix);
        if (!write_exact(dict, &prefix, 2) || !write_exact(dict, &suffix, 2) ||
            !write_exact(dict, term + prefix, suffix)) return false;
    }
    uint32_t stored_bytes = static_cast<uint32_t>(post_bytes);
    return write_exact(dict, &df, 4) && write_exact(dict, &stored_bytes, 4);
}

inline bool compress_index(const char* input_dir, const char* output_dir, Codec codec,
                           uint32_t block_size, CompressionStats& stats) {
    if (block_size == 0 || block_size > 65535) return false;
    OriginalIndexReader source;
    if (!source.open(input_dir) || !ensure_directory(output_dir)) return false;

    char dict_path[PATH_MAX], post_path[PATH_MAX], meta_path[PATH_MAX];
    join_path(dict_path, sizeof dict_path, output_dir, "dict.bin");
    join_path(post_path, sizeof post_path, output_dir, "post.bin");
    join_path(meta_path, sizeof meta_path, output_dir, "meta.txt");
    FILE* dict = fopen(dict_path, "wb+");
    FILE* post = fopen(post_path, "wb");
    if (!dict || !post) { if (dict) fclose(dict); if (post) fclose(post); return false; }

    uint64_t nblocks = (source.size() + block_size - 1) / block_size;
    bool ok = write_dictionary_header(dict, block_size, source.size(), nblocks);
    uint64_t zero = 0;
    for (uint64_t i = 0; ok && i < nblocks; i++) ok = write_exact(dict, &zero, 8);

    Vec<uint64_t> block_offsets;
    Vec<uint32_t> docs;
    Vec<unsigned char> encoded;
    uint64_t post_offset = 0;
    uint64_t exact_bits = 0;
    double started = now_seconds();

    for (size_t i = 0; ok && i < source.size();) {
        long pos = ftell(dict);
        if (pos < 0) { ok = false; break; }
        block_offsets.push(static_cast<uint64_t>(pos));
        size_t remain = source.size() - i;
        uint16_t count = static_cast<uint16_t>(remain < block_size ? remain : block_size);
        ok = write_exact(dict, &count, 2) && write_exact(dict, &post_offset, 8);
        const char* previous = nullptr;
        uint16_t previous_length = 0;
        for (uint16_t j = 0; ok && j < count; j++, i++) {
            if (!source.read_postings(i, docs)) { ok = false; break; }
            for (size_t d = 0; d < docs.size(); d++) {
                if (docs[d] >= source.meta().ndocs) { ok = false; break; }
            }
            uint64_t bits = 0;
            if (!ok || !encode_postings(docs, codec, encoded, &bits)) { ok = false; break; }
            if (!write_exact(post, encoded.data(), encoded.size())) { ok = false; break; }
            ok = write_term_record(dict, source.term(i), source.term_len(i), previous, previous_length,
                                   j == 0, source.df(i), encoded.size());
            exact_bits += bits;
            post_offset += encoded.size();
            previous = source.term(i);
            previous_length = source.term_len(i);
        }
    }

    if (ok && fseek(dict, 32, SEEK_SET) == 0) {
        for (size_t i = 0; ok && i < block_offsets.size(); i++) ok = write_exact(dict, &block_offsets[i], 8);
    } else ok = false;
    if (fclose(dict) != 0) ok = false;
    if (fclose(post) != 0) ok = false;
    if (!ok) return false;

    stats.seconds = now_seconds() - started;
    stats.input_post_bytes = source.post_bytes();
    char source_dict[PATH_MAX];
    join_path(source_dict, sizeof source_dict, input_dir, "dict.bin");
    stats.input_dict_bytes = file_size(source_dict);
    stats.output_dict_bytes = file_size(dict_path);
    stats.output_post_bytes = file_size(post_path);
    stats.exact_post_bits = exact_bits;

    FILE* meta = fopen(meta_path, "wb");
    if (!meta) return false;
    fprintf(meta, "ndocs %llu nterms %llu postings %llu stem %d codec %s dict_block %u\n",
            static_cast<unsigned long long>(source.meta().ndocs),
            static_cast<unsigned long long>(source.meta().nterms),
            static_cast<unsigned long long>(source.meta().postings), source.meta().stem,
            codec_name(codec), block_size);
    fprintf(meta, "source_dict_bytes %llu source_post_bytes %llu exact_post_bits %llu compress_sec %.6f\n",
            static_cast<unsigned long long>(stats.input_dict_bytes),
            static_cast<unsigned long long>(stats.input_post_bytes),
            static_cast<unsigned long long>(stats.exact_post_bits), stats.seconds);
    bool meta_ok = fclose(meta) == 0;

    const char* auxiliary[] = {
        "titles.bin", "titles.off", "urls.bin", "urls.off", "sources.bin", "sources.off"
    };
    for (size_t i = 0; meta_ok && i < 6; i++) {
        char from[PATH_MAX], to[PATH_MAX];
        join_path(from, sizeof from, input_dir, auxiliary[i]);
        join_path(to, sizeof to, output_dir, auxiliary[i]);
        struct stat st;
        if (stat(from, &st) == 0 && !copy_file(from, to)) meta_ok = false;
    }
    return meta_ok;
}

struct BlockInfo {
    uint64_t file_off = 0;
    uint64_t post_off = 0;
    uint64_t term_off = 0;
    uint16_t term_len = 0;
    uint16_t count = 0;
};

class CompressedIndexReader {
public:
    CompressedIndexReader()
        : dict_(nullptr), post_fd_(-1), titles_(nullptr), urls_(nullptr), sources_(nullptr) {}
    ~CompressedIndexReader() {
        if (dict_) fclose(dict_);
        if (post_fd_ >= 0) close(post_fd_);
        if (titles_) fclose(titles_);
        if (urls_) fclose(urls_);
        if (sources_) fclose(sources_);
    }

    bool open(const char* dir) {
        if (!read_compressed_meta(dir, meta_) || !parse_codec(meta_.codec, codec_)) return false;
        char path[PATH_MAX];
        join_path(path, sizeof path, dir, "dict.bin");
        dict_ = fopen(path, "rb");
        if (!dict_) return false;
        char magic[8]; uint32_t version = 0, block_size = 0; uint64_t nterms = 0, nblocks = 0;
        if (!read_exact(dict_, magic, 8) || memcmp(magic, DICT_MAGIC, 8) ||
            !read_exact(dict_, &version, 4) || !read_exact(dict_, &block_size, 4) ||
            !read_exact(dict_, &nterms, 8) || !read_exact(dict_, &nblocks, 8)) return false;
        if (version != 1 || block_size != meta_.dict_block || nterms != meta_.nterms ||
            nblocks != (nterms + block_size - 1) / block_size) return false;
        block_offsets_.resize(static_cast<size_t>(nblocks));
        if (!read_exact(dict_, block_offsets_.data(), block_offsets_.size() * 8)) return false;
        for (size_t i = 0; i < block_offsets_.size(); i++) {
            if (block_offsets_[i] > static_cast<uint64_t>(LONG_MAX) ||
                fseek(dict_, static_cast<long>(block_offsets_[i]), SEEK_SET) != 0) return false;
            BlockInfo b; b.file_off = block_offsets_[i];
            if (!read_exact(dict_, &b.count, 2)) return false;
            if (!read_exact(dict_, &b.post_off, 8)) return false;
            uint16_t length = 0;
            if (!b.count || b.count > block_size || !read_exact(dict_, &length, 2)) return false;
            b.term_len = length; b.term_off = first_terms_.size();
            first_terms_.resize(first_terms_.size() + length);
            if (!read_exact(dict_, first_terms_.data() + b.term_off, length)) return false;
            blocks_.push(b);
        }
        join_path(path, sizeof path, dir, "post.bin");
        post_fd_ = ::open(path, O_RDONLY);
        if (post_fd_ < 0) return false;
        post_bytes_ = file_size(path);

        if (!open_field(dir, "titles.off", "titles.bin", title_offsets_, titles_)) return false;
        if (!open_field(dir, "urls.off", "urls.bin", url_offsets_, urls_)) return false;
        if (!open_field(dir, "sources.off", "sources.bin", source_offsets_, sources_)) return false;
        return true;
    }

    const IndexMeta& meta() const { return meta_; }
    Codec codec() const { return codec_; }
    uint64_t post_bytes() const { return post_bytes_; }
    uint64_t ndocs() const { return meta_.ndocs; }
    uint64_t nterms() const { return meta_.nterms; }
    uint64_t npostings() const { return meta_.postings; }
    bool stemmed() const { return meta_.stem != 0; }

    bool read_entry(size_t ordinal, Vec<char>& term, CompressedEntry& entry) const {
        if (ordinal >= meta_.nterms) return false;
        size_t block = ordinal / meta_.dict_block;
        size_t in_block = ordinal % meta_.dict_block;
        return read_from_block(block, in_block, nullptr, 0, term, entry, nullptr);
    }

    long lookup(const char* value, size_t length, CompressedEntry& entry) const {
        if (blocks_.empty()) return -1;
        long lo = 0, hi = static_cast<long>(blocks_.size()) - 1, candidate = -1;
        while (lo <= hi) {
            long mid = lo + (hi - lo) / 2;
            const BlockInfo& b = blocks_[static_cast<size_t>(mid)];
            int c = byte_compare(first_terms_.data() + b.term_off, b.term_len, value, length);
            if (c <= 0) { candidate = mid; lo = mid + 1; } else hi = mid - 1;
        }
        if (candidate < 0) return -1;
        Vec<char> decoded;
        size_t found = 0;
        bool exact = false;
        if (!read_from_block(static_cast<size_t>(candidate), static_cast<size_t>(-1), value, length,
                             decoded, entry, &found, &exact) || !exact) return -1;
        return static_cast<long>(candidate) * meta_.dict_block + static_cast<long>(found);
    }

    long lookup(const char* value, size_t length) const {
        CompressedEntry entry;
        return lookup(value, length, entry);
    }

    bool read_postings(size_t ordinal, Vec<uint32_t>& docs) const {
        Vec<char> term;
        CompressedEntry entry;
        return read_entry(ordinal, term, entry) && read_postings(entry, docs);
    }

    uint32_t df(size_t ordinal) const {
        Vec<char> term;
        CompressedEntry entry;
        return read_entry(ordinal, term, entry) ? entry.df : 0;
    }

    bool read_postings(const CompressedEntry& entry, Vec<uint32_t>& docs) const {
        if (entry.post_off > post_bytes_ || entry.post_bytes > post_bytes_ - entry.post_off ||
            entry.post_bytes > static_cast<uint64_t>(SIZE_MAX)) return false;
        Vec<unsigned char> encoded;
        encoded.resize(static_cast<size_t>(entry.post_bytes));
        if (!pread_all(post_fd_, encoded.data(), encoded.size(), entry.post_off)) return false;
        return decode_postings(encoded.data(), encoded.size(), entry.df, codec_, docs);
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
        size_t full = static_cast<size_t>(end - begin);
        size_t length = full < capacity - 1 ? full : capacity - 1;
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

    bool read_from_block(size_t block_index, size_t wanted_index, const char* wanted_term, size_t wanted_length,
                         Vec<char>& term, CompressedEntry& entry, size_t* found_index,
                         bool* exact = nullptr) const {
        if (block_index >= blocks_.size() || blocks_[block_index].file_off > static_cast<uint64_t>(LONG_MAX) ||
            fseek(dict_, static_cast<long>(blocks_[block_index].file_off), SEEK_SET) != 0) return false;
        uint16_t count = 0;
        if (!read_exact(dict_, &count, 2) || count != blocks_[block_index].count) return false;
        uint64_t current_post_off = 0;
        if (!read_exact(dict_, &current_post_off, 8) || current_post_off != blocks_[block_index].post_off) return false;
        term.clear();
        for (uint16_t i = 0; i < count; i++) {
            if (i == 0) {
                uint16_t length = 0;
                if (!read_exact(dict_, &length, 2)) return false;
                term.resize(length);
                if (!read_exact(dict_, term.data(), length)) return false;
            } else {
                uint16_t prefix = 0, suffix = 0;
                if (!read_exact(dict_, &prefix, 2) || !read_exact(dict_, &suffix, 2) || prefix > term.size()) return false;
                term.resize(static_cast<size_t>(prefix) + suffix);
                if (!read_exact(dict_, term.data() + prefix, suffix)) return false;
            }
            uint32_t stored_bytes = 0;
            if (!read_exact(dict_, &entry.df, 4) || !read_exact(dict_, &stored_bytes, 4)) return false;
            entry.post_off = current_post_off;
            entry.post_bytes = stored_bytes;
            if (entry.df == 0 || entry.post_off > post_bytes_ || entry.post_bytes > post_bytes_ - entry.post_off) return false;
            if (wanted_index != static_cast<size_t>(-1) && i == wanted_index) {
                if (found_index) *found_index = i;
                if (exact) *exact = true;
                return true;
            }
            if (wanted_term) {
                int c = byte_compare(term.data(), term.size(), wanted_term, wanted_length);
                if (c == 0) { if (found_index) *found_index = i; if (exact) *exact = true; return true; }
                if (c > 0) { if (exact) *exact = false; return true; }
            }
            current_post_off += stored_bytes;
        }
        if (exact) *exact = false;
        return wanted_index == static_cast<size_t>(-1);
    }

    mutable FILE* dict_;
    int post_fd_;
    mutable FILE *titles_, *urls_, *sources_;
    uint64_t post_bytes_ = 0;
    IndexMeta meta_;
    Codec codec_ = CODEC_VB;
    Vec<uint64_t> block_offsets_;
    Vec<BlockInfo> blocks_;
    Vec<char> first_terms_;
    Vec<uint64_t> title_offsets_, url_offsets_, source_offsets_;
};

}  // namespace lab11

