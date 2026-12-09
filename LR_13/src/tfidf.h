// TF-IDF ranking over the term-frequency index produced by index.h.
// Core data structures are project-owned (Vec, StrMap, sort); STL is not used.
#pragma once

#include <cmath>
#include <cerrno>
#include <sys/time.h>
#include "index.h"

namespace lab13 {

using lab::Vec;
using lab::StrMap;

inline double now_seconds() {
    timeval value;
    gettimeofday(&value, nullptr);
    return static_cast<double>(value.tv_sec) + static_cast<double>(value.tv_usec) / 1000000.0;
}

struct Hit {
    uint32_t doc = 0;
    double score = 0.0;
};

struct SearchStats {
    uint64_t query_tokens = 0;
    uint64_t unique_terms = 0;
    uint64_t dictionary_lookups = 0;
    uint64_t lists_read = 0;
    uint64_t postings_read = 0;
    uint64_t candidates = 0;
};

struct NormStats {
    uint64_t docs = 0;
    uint64_t terms = 0;
    uint64_t postings = 0;
    double seconds = 0.0;
};

class Index {
public:
    Index()
        : post_(nullptr), titles_(nullptr), urls_(nullptr), sources_(nullptr),
          ndocs_(0), ntokens_(0), stem_(false),
          norms_loaded_(false) {}

    ~Index() { close(); }

    void close() {
        if (post_) fclose(post_);
        if (titles_) fclose(titles_);
        if (urls_) fclose(urls_);
        if (sources_) fclose(sources_);
        post_ = titles_ = urls_ = sources_ = nullptr;
        blob_.release();
        dict_.release();
        title_offsets_.release();
        url_offsets_.release();
        source_offsets_.release();
        norms_.release();
        dot_.release();
        touched_.release();
        ndocs_ = ntokens_ = 0;
        stem_ = false;
        norms_loaded_ = false;
    }

    bool open(const char* directory, bool require_norms = true, const char* norms_path = nullptr) {
        close();
        char path[1100];
        lab::join_path(path, sizeof path, directory, "meta.txt");
        FILE* file = fopen(path, "rb");
        if (!file) return false;
        unsigned long long docs = 0, tokens = 0, terms = 0;
        int stem = 0;
        int parsed = fscanf(file, "ndocs %llu ntokens %llu nterms %llu stem %d",
                            &docs, &tokens, &terms, &stem);
        fclose(file);
        if (parsed != 4 || docs > 0xFFFFFFFFULL) return false;
        ndocs_ = static_cast<uint64_t>(docs);
        ntokens_ = static_cast<uint64_t>(tokens);
        stem_ = stem != 0;

        lab::join_path(path, sizeof path, directory, "dict.bin");
        file = fopen(path, "rb");
        if (!file) return false;
        if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return false; }
        long dict_size = ftell(file);
        if (dict_size < 0 || fseek(file, 0, SEEK_SET) != 0) { fclose(file); return false; }
        blob_.resize(static_cast<size_t>(dict_size));
        if (!read_exact(file, blob_.data(), blob_.size())) { fclose(file); return false; }
        fclose(file);
        if (!parse_dictionary(static_cast<uint64_t>(terms))) return false;

        lab::join_path(path, sizeof path, directory, "post.bin");
        post_ = fopen(path, "rb");
        if (!post_) return false;
        setvbuf(post_, nullptr, _IOFBF, 1 << 20);

        if (!open_document_field(directory, "titles", titles_, title_offsets_) ||
            !open_document_field(directory, "urls", urls_, url_offsets_) ||
            !open_document_field(directory, "sources", sources_, source_offsets_)) return false;

        if (!norms_path) {
            lab::join_path(path, sizeof path, directory, "norms.bin");
            norms_path = path;
        }
        file = fopen(norms_path, "rb");
        if (file) {
            norms_.resize(static_cast<size_t>(ndocs_));
            norms_loaded_ = read_exact(file, norms_.data(), norms_.size() * sizeof(double));
            int trailing = fgetc(file);
            fclose(file);
            if (!norms_loaded_ || trailing != EOF) return false;
        } else if (require_norms) {
            return false;
        }

        if (require_norms) {
            dot_.resize(static_cast<size_t>(ndocs_));
        }
        return true;
    }

    uint64_t ndocs() const { return ndocs_; }
    uint64_t ntokens() const { return ntokens_; }
    size_t nterms() const { return dict_.size(); }
    bool stemmed() const { return stem_; }
    bool has_norms() const { return norms_loaded_; }

    long lookup(const char* term, size_t length) const {
        long low = 0, high = static_cast<long>(dict_.size()) - 1;
        while (low <= high) {
            long middle = low + (high - low) / 2;
            const Entry& entry = dict_[static_cast<size_t>(middle)];
            int cmp = lab::bytes_cmp(blob_.data() + entry.term_offset, entry.term_length,
                                     term, length);
            if (cmp == 0) return middle;
            if (cmp < 0) low = middle + 1;
            else high = middle - 1;
        }
        return -1;
    }

    uint32_t df(size_t entry) const { return dict_[entry].df; }

    bool read_postings(size_t entry, Vec<uint32_t>& pairs) {
        return read_postings_impl(entry, pairs, true);
    }

    bool begin_sequential_postings() {
        return post_ && fseek(post_, 0, SEEK_SET) == 0;
    }

    bool read_next_postings(size_t entry, Vec<uint32_t>& pairs) {
        return read_postings_impl(entry, pairs, false);
    }

private:
    bool read_postings_impl(size_t entry, Vec<uint32_t>& pairs, bool seek) {
        pairs.clear();
        if (entry >= dict_.size() || !post_) return false;
        const Entry& e = dict_[entry];
        encoded_.resize(e.bytes);
        if (seek && fseek(post_, static_cast<long>(e.post_offset), SEEK_SET) != 0) return false;
        if (!read_exact(post_, encoded_.data(), encoded_.size())) return false;
        pairs.reserve(static_cast<size_t>(e.df) * 2);
        const unsigned char* cursor = encoded_.data();
        const unsigned char* end = cursor + encoded_.size();
        uint64_t doc = 0;
        for (uint32_t i = 0; i < e.df; i++) {
            uint64_t gap = 0, tf = 0;
            if (!safe_varint(cursor, end, gap) || !safe_varint(cursor, end, tf)) return false;
            if (gap > 0xFFFFFFFFULL || doc + gap > 0xFFFFFFFFULL || tf == 0 || tf > 0xFFFFFFFFULL)
                return false;
            doc += gap;
            if (doc >= ndocs_) return false;
            pairs.push(static_cast<uint32_t>(doc));
            pairs.push(static_cast<uint32_t>(tf));
        }
        return cursor == end;
    }

public:

    size_t title(uint32_t doc, char* output, size_t capacity) {
        return read_document_field(titles_, title_offsets_, doc, output, capacity);
    }

    size_t url(uint32_t doc, char* output, size_t capacity) {
        return read_document_field(urls_, url_offsets_, doc, output, capacity);
    }

    size_t source(uint32_t doc, char* output, size_t capacity) {
        return read_document_field(sources_, source_offsets_, doc, output, capacity);
    }

    // ltc.ltc: both document and query use 1+log10(tf), log10(N/df), cosine normalization.
    size_t search(const char* query, size_t query_length, size_t k, Hit* output,
                  SearchStats* stats = nullptr) {
        SearchStats local;
        if (!stats) stats = &local;
        *stats = SearchStats();
        if (!norms_loaded_ || k == 0 || !output) return 0;

        QueryTerms terms(stem_);
        lab::tokenize(query, query_length, terms);
        stats->query_tokens = terms.tokens;
        stats->unique_terms = terms.map.size();
        if (terms.map.size() == 0) return 0;

        Vec<QueryWeight> weights;
        double query_norm_sq = 0.0;
        for (size_t id = 0; id < terms.map.size(); id++) {
            stats->dictionary_lookups++;
            long found = lookup(terms.map.key(static_cast<uint32_t>(id)), terms.map.keylen(static_cast<uint32_t>(id)));
            if (found < 0) continue;
            size_t entry = static_cast<size_t>(found);
            double idf_value = inverse_document_frequency(ndocs_, dict_[entry].df);
            double qtf = 1.0 + log10(static_cast<double>(terms.frequencies[id]));
            double qweight = qtf * idf_value;
            if (qweight <= 0.0) continue;
            QueryWeight qw{entry, qweight, idf_value};
            weights.push(qw);
            query_norm_sq += qweight * qweight;
        }
        if (query_norm_sq <= 0.0) return 0;
        double query_norm = sqrt(query_norm_sq);

        touched_.clear();
        for (size_t i = 0; i < weights.size(); i++) {
            if (!read_postings(weights[i].entry, pairs_)) {
                clear_touched();
                return 0;
            }
            stats->lists_read++;
            stats->postings_read += pairs_.size() / 2;
            for (size_t p = 0; p < pairs_.size(); p += 2) {
                uint32_t doc = pairs_[p];
                uint32_t tf = pairs_[p + 1];
                double document_weight = (1.0 + log10(static_cast<double>(tf))) * weights[i].idf;
                if (dot_[doc] == 0.0) touched_.push(doc);
                dot_[doc] += document_weight * weights[i].query_weight;
            }
        }

        size_t count = 0;
        for (size_t i = 0; i < touched_.size(); i++) {
            uint32_t doc = touched_[i];
            double denominator = norms_[doc] * query_norm;
            double score = denominator > 0.0 ? dot_[doc] / denominator : 0.0;
            dot_[doc] = 0.0;
            if (score <= 0.0) continue;
            stats->candidates++;
            insert_top_k(output, count, k, doc, score);
        }
        touched_.clear();
        return count;
    }

    static double inverse_document_frequency(uint64_t documents, uint32_t document_frequency) {
        if (documents == 0 || document_frequency == 0 || document_frequency > documents) return 0.0;
        return log10(static_cast<double>(documents) / static_cast<double>(document_frequency));
    }

private:
    struct Entry {
        uint64_t term_offset;
        uint16_t term_length;
        uint32_t df;
        uint64_t post_offset;
        uint32_t bytes;
    };

    struct QueryWeight { size_t entry; double query_weight; double idf; };

    struct QueryTerms {
        explicit QueryTerms(bool use_stem) : stem(use_stem), tokens(0) {}
        void operator()(const char* token, size_t length, size_t) {
            char normalized[lab::MAX_TOKEN_BYTES + 16];
            size_t n = lab::make_term(token, length, stem, normalized);
            if (n == 0) return;
            bool added = false;
            uint32_t id = map.get_or_add(normalized, n, &added);
            if (added) frequencies.push(1);
            else frequencies[id]++;
            tokens++;
        }
        bool stem;
        uint64_t tokens;
        StrMap map;
        Vec<uint32_t> frequencies;
    };

    static bool read_exact(FILE* file, void* data, size_t bytes) {
        return bytes == 0 || fread(data, 1, bytes, file) == bytes;
    }

    bool open_document_field(const char* directory, const char* name, FILE*& data,
                             Vec<uint64_t>& offsets) {
        char filename[64], path[1100];
        snprintf(filename, sizeof filename, "%s.off", name);
        lab::join_path(path, sizeof path, directory, filename);
        FILE* file = fopen(path, "rb");
        if (!file) return false;
        offsets.resize(static_cast<size_t>(ndocs_) + 1);
        bool ok = read_exact(file, offsets.data(), offsets.size() * sizeof(uint64_t));
        int trailing = fgetc(file);
        fclose(file);
        if (!ok || trailing != EOF) return false;
        for (size_t i = 1; i < offsets.size(); i++)
            if (offsets[i] < offsets[i - 1]) return false;
        snprintf(filename, sizeof filename, "%s.bin", name);
        lab::join_path(path, sizeof path, directory, filename);
        data = fopen(path, "rb");
        return data != nullptr;
    }

    size_t read_document_field(FILE* file, const Vec<uint64_t>& offsets, uint32_t doc,
                               char* output, size_t capacity) {
        if (capacity == 0) return 0;
        output[0] = 0;
        if (!file || doc >= ndocs_ || offsets.size() != static_cast<size_t>(ndocs_) + 1) return 0;
        uint64_t begin = offsets[doc], end = offsets[doc + 1];
        if (end < begin) return 0;
        size_t length = static_cast<size_t>(end - begin);
        if (length >= capacity) length = capacity - 1;
        if (fseek(file, static_cast<long>(begin), SEEK_SET) != 0 ||
            !read_exact(file, output, length)) return 0;
        output[length] = 0;
        return length;
    }

    static bool safe_varint(const unsigned char*& cursor, const unsigned char* end, uint64_t& value) {
        value = 0;
        unsigned shift = 0;
        while (cursor < end && shift <= 63) {
            unsigned char byte = *cursor++;
            value |= static_cast<uint64_t>(byte & 0x7F) << shift;
            if ((byte & 0x80) == 0) return true;
            shift += 7;
        }
        return false;
    }

    bool parse_dictionary(uint64_t expected_terms) {
        size_t position = 0;
        while (position < blob_.size()) {
            if (blob_.size() - position < 2) return false;
            uint16_t length = 0;
            memcpy(&length, blob_.data() + position, 2);
            position += 2;
            if (length == 0 || blob_.size() - position < static_cast<size_t>(length) + 16) return false;
            Entry entry;
            entry.term_offset = position;
            entry.term_length = length;
            position += length;
            memcpy(&entry.df, blob_.data() + position, 4);
            memcpy(&entry.post_offset, blob_.data() + position + 4, 8);
            memcpy(&entry.bytes, blob_.data() + position + 12, 4);
            position += 16;
            if (entry.df == 0 || entry.df > ndocs_) return false;
            dict_.push(entry);
        }
        return position == blob_.size() && dict_.size() == expected_terms;
    }

    static bool better(double score, uint32_t doc, const Hit& hit) {
        return score > hit.score || (score == hit.score && doc < hit.doc);
    }

    static void insert_top_k(Hit* output, size_t& count, size_t k, uint32_t doc, double score) {
        if (count == k && !better(score, doc, output[k - 1])) return;
        size_t position = count < k ? count : k - 1;
        while (position > 0 && better(score, doc, output[position - 1])) {
            output[position] = output[position - 1];
            position--;
        }
        output[position].doc = doc;
        output[position].score = score;
        if (count < k) count++;
    }

    void clear_touched() {
        for (size_t i = 0; i < touched_.size(); i++) dot_[touched_[i]] = 0.0;
        touched_.clear();
    }

    FILE* post_;
    FILE* titles_;
    FILE* urls_;
    FILE* sources_;
    uint64_t ndocs_;
    uint64_t ntokens_;
    bool stem_;
    bool norms_loaded_;
    Vec<char> blob_;
    Vec<Entry> dict_;
    Vec<uint64_t> title_offsets_;
    Vec<uint64_t> url_offsets_;
    Vec<uint64_t> source_offsets_;
    Vec<double> norms_;
    Vec<double> dot_;
    Vec<uint32_t> touched_;
    Vec<uint32_t> pairs_;
    Vec<unsigned char> encoded_;
};

inline bool build_norms(const char* directory, NormStats& stats, const char* output_path = nullptr) {
    stats = NormStats();
    double started = now_seconds();
    Index index;
    if (!index.open(directory, false)) return false;
    Vec<double> squares;
    squares.resize(static_cast<size_t>(index.ndocs()));
    Vec<uint32_t> pairs;
    if (!index.begin_sequential_postings()) return false;
    for (size_t entry = 0; entry < index.nterms(); entry++) {
        double idf = Index::inverse_document_frequency(index.ndocs(), index.df(entry));
        if (!index.read_next_postings(entry, pairs)) return false;
        for (size_t p = 0; p < pairs.size(); p += 2) {
            double weight = (1.0 + log10(static_cast<double>(pairs[p + 1]))) * idf;
            squares[pairs[p]] += weight * weight;
        }
        stats.postings += pairs.size() / 2;
    }
    for (size_t i = 0; i < squares.size(); i++) squares[i] = sqrt(squares[i]);
    char path[1100];
    if (!output_path) {
        lab::join_path(path, sizeof path, directory, "norms.bin");
        output_path = path;
    }
    FILE* file = fopen(output_path, "wb");
    if (!file) return false;
    bool ok = fwrite(squares.data(), sizeof(double), squares.size(), file) == squares.size();
    ok = fclose(file) == 0 && ok;
    stats.docs = index.ndocs();
    stats.terms = index.nterms();
    stats.seconds = now_seconds() - started;
    return ok;
}

}  // namespace lab13
