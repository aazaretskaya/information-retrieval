// Поиск по дисковому индексу. Словарь термов хранится в памяти,
// постинги читаются с диска. Ранжирование — BM25 (ранжированный OR).
// RAW ищет точные словоформы, LEMMA нормализует запрос словарём.
#pragma once
#include <cmath>
#include "index.h"

namespace lab {
struct Hit { uint32_t doc; float score; };

class Searcher {
public:
    Searcher() : post_(nullptr), titles_(nullptr), urls_(nullptr), sources_(nullptr), ndocs_(0), ntokens_(0),
                 mode_(MODE_RAW), lemmatizer_(nullptr), avgdl_(1.0) {}
    ~Searcher() {
        if (post_) fclose(post_);
        if (titles_) fclose(titles_);
        if (urls_) fclose(urls_);
        if (sources_) fclose(sources_);
    }

    bool open(const char* dir, const Lemmatizer* lemmatizer) {
        char p[1100];
        join_path(p, sizeof p, dir, "meta.txt");
        FILE* f = fopen(p, "rb"); if (!f) return false;
        unsigned long long nd = 0, nt = 0, nterms = 0;
        char field[16] = {0}, value[16] = {0};
        if (fscanf(f, "ndocs %llu ntokens %llu nterms %llu %15s %15s",
                   &nd, &nt, &nterms, field, value) != 5) {
            fclose(f); return false;
        }
        fclose(f);
        if (!strcmp(field, "mode")) {
            if (!parse_mode(value, mode_)) return false;
        } else if (!strcmp(field, "stem") && (!strcmp(value, "0") || !strcmp(value, "1"))) {
            mode_ = !strcmp(value, "1") ? MODE_STEM : MODE_RAW;
        } else return false;
        if (mode_ == MODE_LEMMA && (!lemmatizer || !lemmatizer->loaded())) return false;
        lemmatizer_ = lemmatizer; ndocs_ = nd; ntokens_ = nt;
        avgdl_ = nd ? static_cast<double>(nt) / static_cast<double>(nd) : 1.0;
        if (avgdl_ <= 0) avgdl_ = 1.0;

        join_path(p, sizeof p, dir, "doclen.bin");
        f = fopen(p, "rb"); if (!f) return false;
        doclen_.resize(nd); read_all(f, doclen_.data(), nd * 4); fclose(f);
        if (!open_document_field(dir, "titles", titles_, toff_) ||
            !open_document_field(dir, "urls", urls_, uoff_) ||
            !open_document_field(dir, "sources", sources_, soff_)) return false;

        join_path(p, sizeof p, dir, "dict.bin");
        f = fopen(p, "rb"); if (!f) return false;
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        if (sz < 0) { fclose(f); return false; }
        blob_.resize(static_cast<size_t>(sz)); read_all(f, blob_.data(), blob_.size()); fclose(f);
        size_t pos = 0;
        while (pos < blob_.size()) {
            if (blob_.size() - pos < 2) return false;
            DictEnt e; uint16_t tl; memcpy(&tl, blob_.data() + pos, 2);
            if (blob_.size() - pos < static_cast<size_t>(18 + tl)) return false;
            e.toff = pos + 2; e.tl = tl; pos += 2 + tl;
            memcpy(&e.df, blob_.data() + pos, 4); memcpy(&e.off, blob_.data() + pos + 4, 8);
            memcpy(&e.nbytes, blob_.data() + pos + 12, 4); pos += 16; dict_.push(e);
        }
        if (dict_.size() != static_cast<size_t>(nterms)) return false;
        join_path(p, sizeof p, dir, "post.bin"); post_ = fopen(p, "rb");
        return post_ && titles_ && urls_ && sources_;
    }

    uint64_t ndocs() const { return ndocs_; }
    uint64_t ntokens() const { return ntokens_; }
    uint64_t nterms() const { return dict_.size(); }
    Mode normalized_mode() const { return mode_; }

    size_t title(uint32_t doc, char* buf, size_t cap) {
        return read_document_field(titles_, toff_, doc, buf, cap);
    }
    size_t url(uint32_t doc, char* buf, size_t cap) {
        return read_document_field(urls_, uoff_, doc, buf, cap);
    }
    size_t source(uint32_t doc, char* buf, size_t cap) {
        return read_document_field(sources_, soff_, doc, buf, cap);
    }
    long lookup(const char* t, size_t tl) const {
        long lo = 0, hi = static_cast<long>(dict_.size()) - 1;
        while (lo <= hi) {
            long mid = (lo + hi) / 2;
            int c = bytes_cmp(blob_.data() + dict_[mid].toff, dict_[mid].tl, t, tl);
            if (c == 0) return mid; if (c < 0) lo = mid + 1; else hi = mid - 1;
        }
        return -1;
    }
    uint32_t df(long entry) const { return dict_[entry].df; }
    void read_postings(long entry, Vec<uint32_t>& out) {
        out.clear(); const DictEnt& e = dict_[entry]; buf_.resize(e.nbytes + 16);
        fseek(post_, static_cast<long>(e.off), SEEK_SET); read_all(post_, buf_.data(), e.nbytes);
        const unsigned char* p = buf_.data(); uint64_t doc = 0;
        for (uint32_t i = 0; i < e.df; i++) {
            doc += varint_get(p); uint64_t tf = varint_get(p);
            out.push(static_cast<uint32_t>(doc)); out.push(static_cast<uint32_t>(tf));
        }
    }
    void accumulate(const char* q, size_t qn, float* score, Vec<uint32_t>& touched) {
        StrMap seen;
        struct Ctx { Searcher* self; StrMap* seen; float* score; Vec<uint32_t>* touched; }
            ctx{this, &seen, score, &touched};
        struct Em {
            Ctx* c;
            void operator()(const char* tok, size_t n, size_t) {
                char term[MAX_TOKEN_BYTES + 16];
                size_t tl = make_term(tok, n, c->self->mode_, c->self->lemmatizer_, term);
                bool added; c->seen->get_or_add(term, tl, &added);
                if (added) c->self->add_term(term, tl, c->score, *c->touched);
            }
        } em{&ctx};
        tokenize(q, qn, em);
    }

private:
    struct DictEnt { uint64_t toff; uint16_t tl; uint32_t df; uint64_t off; uint32_t nbytes; };
    bool open_document_field(const char* dir, const char* name, FILE*& data, Vec<uint64_t>& offsets) {
        char filename[64], path[1100];
        snprintf(filename, sizeof filename, "%s.off", name);
        join_path(path, sizeof path, dir, filename);
        FILE* file = fopen(path, "rb"); if (!file) return false;
        offsets.resize(static_cast<size_t>(ndocs_) + 1);
        read_all(file, offsets.data(), offsets.size() * sizeof(uint64_t));
        fclose(file);
        for (size_t i = 1; i < offsets.size(); i++) if (offsets[i] < offsets[i - 1]) return false;
        snprintf(filename, sizeof filename, "%s.bin", name);
        join_path(path, sizeof path, dir, filename);
        data = fopen(path, "rb");
        return data != nullptr;
    }
    size_t read_document_field(FILE* file, const Vec<uint64_t>& offsets, uint32_t doc,
                               char* buf, size_t cap) {
        if (cap == 0) return 0;
        buf[0] = 0;
        if (!file || doc >= ndocs_ || offsets.size() != static_cast<size_t>(ndocs_) + 1) return 0;
        uint64_t a = offsets[doc], b = offsets[doc + 1];
        size_t length = static_cast<size_t>(b - a);
        if (length >= cap) length = cap - 1;
        if (fseek(file, static_cast<long>(a), SEEK_SET) != 0) return 0;
        read_all(file, buf, length); buf[length] = 0; return length;
    }
    void add_term(const char* term, size_t tl, float* score, Vec<uint32_t>& touched) {
        long e = lookup(term, tl); if (e < 0) return;
        const double k1 = 1.2, b = 0.75;
        double n = static_cast<double>(ndocs_), d = static_cast<double>(dict_[e].df);
        double idf = log(1.0 + (n - d + 0.5) / (d + 0.5)); read_postings(e, tmp_);
        for (size_t i = 0; i < tmp_.size(); i += 2) {
            uint32_t doc = tmp_[i]; double tf = tmp_[i + 1], dl = doclen_[doc];
            double s = idf * tf * (k1 + 1.0) / (tf + k1 * (1.0 - b + b * dl / avgdl_));
            if (score[doc] == 0.0f) touched.push(doc); score[doc] += static_cast<float>(s);
        }
    }
    FILE *post_, *titles_, *urls_, *sources_; uint64_t ndocs_, ntokens_; Mode mode_;
    const Lemmatizer* lemmatizer_; double avgdl_;
    Vec<uint32_t> doclen_, tmp_; Vec<uint64_t> toff_, uoff_, soff_; Vec<char> blob_;
    Vec<DictEnt> dict_; Vec<unsigned char> buf_;
};

class Engine {
public:
    Engine() : raw_(nullptr), stem_(nullptr), lemma_(nullptr) {}
    ~Engine() { delete raw_; delete stem_; delete lemma_; }
    bool open(const char* raw_dir, const char* stem_dir, const char* lemma_dir,
              const Lemmatizer* lemmatizer) {
        delete raw_; delete stem_; delete lemma_; raw_ = stem_ = lemma_ = nullptr;
        if (raw_dir) {
            raw_ = new Searcher();
            if (!raw_->open(raw_dir, lemmatizer) || raw_->normalized_mode() != MODE_RAW) return false;
        }
        if (stem_dir) {
            stem_ = new Searcher();
            if (!stem_->open(stem_dir, lemmatizer) || stem_->normalized_mode() != MODE_STEM) return false;
        }
        if (lemma_dir) {
            lemma_ = new Searcher();
            if (!lemma_->open(lemma_dir, lemmatizer) || lemma_->normalized_mode() != MODE_LEMMA) return false;
        }
        Searcher* any = raw_ ? raw_ : (stem_ ? stem_ : lemma_); if (!any) return false;
        if ((raw_ && raw_->ndocs() != any->ndocs()) || (stem_ && stem_->ndocs() != any->ndocs()) ||
            (lemma_ && lemma_->ndocs() != any->ndocs())) return false;
        score_.resize(any->ndocs()); return true;
    }
    bool has(Mode m) const {
        return m == MODE_RAW ? raw_ != nullptr : (m == MODE_STEM ? stem_ != nullptr : lemma_ != nullptr);
    }
    Searcher* selected(Mode m) { return m == MODE_RAW ? raw_ : (m == MODE_STEM ? stem_ : lemma_); }
    Searcher* any() { return raw_ ? raw_ : (stem_ ? stem_ : lemma_); }
    uint64_t ndocs() { return any()->ndocs(); }
    size_t title(uint32_t d, char* b, size_t c) { return any()->title(d, b, c); }
    size_t url(uint32_t d, char* b, size_t c) { return any()->url(d, b, c); }
    size_t source(uint32_t d, char* b, size_t c) { return any()->source(d, b, c); }
    Searcher* raw() { return raw_; } Searcher* stem() { return stem_; } Searcher* lemma() { return lemma_; }
    size_t search(const char* q, size_t qn, Mode m, size_t k, Hit* out) {
        if (!has(m) || k == 0) return 0;
        touched_.clear(); selected(m)->accumulate(q, qn, score_.data(), touched_);
        size_t cnt = 0;
        for (size_t i = 0; i < touched_.size(); i++) {
            uint32_t d = touched_[i]; float s = score_[d]; score_[d] = 0.0f;
            if (cnt == k && !better(s, d, out[k - 1])) continue;
            size_t pos = cnt < k ? cnt : k - 1;
            while (pos > 0 && better(s, d, out[pos - 1])) { out[pos] = out[pos - 1]; pos--; }
            out[pos] = Hit{d, s}; if (cnt < k) cnt++;
        }
        return cnt;
    }
private:
    static bool better(float s, uint32_t d, const Hit& h) { return s > h.score || (s == h.score && d < h.doc); }
    Searcher *raw_, *stem_, *lemma_; Vec<float> score_; Vec<uint32_t> touched_;
};
}  // namespace lab
