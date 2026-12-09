// Поиск по индексу на диске: словарь в памяти, постинги читаются с диска по запросу.
// Ранжирование — BM25 (ранжированный OR). Режимы Engine:
//   RAW   — индекс без стемминга (точные словоформы);
//   STEM  — индекс со стеммингом (все словоформы равноправны);
//   MIXED — стемминг + бонус за точное совпадение формы:  score = BM25_stem + bonus * BM25_raw.
#pragma once
#include <cmath>
#include "index.h"

namespace lab {

struct Hit {
    uint32_t doc;
    float score;
};

class Searcher {
public:
    Searcher() : post_(nullptr), titles_(nullptr), urls_(nullptr), sources_(nullptr),
                 ndocs_(0), ntokens_(0), stem_(false), avgdl_(1.0) {}
    ~Searcher() {
        if (post_) fclose(post_);
        if (titles_) fclose(titles_);
        if (urls_) fclose(urls_);
        if (sources_) fclose(sources_);
    }

    bool open(const char* dir) {
        char p[1100];
        join_path(p, sizeof p, dir, "meta.txt");
        FILE* f = fopen(p, "rb");
        if (!f) return false;
        unsigned long long nd = 0, nt = 0, nterms = 0;
        int st = 0;
        if (fscanf(f, "ndocs %llu ntokens %llu nterms %llu stem %d", &nd, &nt, &nterms, &st) != 4) {
            fclose(f);
            return false;
        }
        fclose(f);
        ndocs_ = nd; ntokens_ = nt; stem_ = st != 0;
        avgdl_ = nd ? static_cast<double>(nt) / static_cast<double>(nd) : 1.0;
        if (avgdl_ <= 0) avgdl_ = 1.0;

        join_path(p, sizeof p, dir, "doclen.bin");
        f = fopen(p, "rb");
        if (!f) return false;
        doclen_.resize(nd);
        read_all(f, doclen_.data(), nd * 4);
        fclose(f);

        join_path(p, sizeof p, dir, "titles.off");
        f = fopen(p, "rb");
        if (!f) return false;
        toff_.resize(nd + 1);
        read_all(f, toff_.data(), (nd + 1) * 8);
        fclose(f);
        join_path(p, sizeof p, dir, "titles.bin");
        titles_ = fopen(p, "rb");
        if (!open_field(dir, "urls.off", "urls.bin", uoff_, urls_)) return false;
        if (!open_field(dir, "sources.off", "sources.bin", soff_, sources_)) return false;

        join_path(p, sizeof p, dir, "dict.bin");
        f = fopen(p, "rb");
        if (!f) return false;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        blob_.resize(static_cast<size_t>(sz));
        read_all(f, blob_.data(), static_cast<size_t>(sz));
        fclose(f);
        size_t pos = 0;
        while (pos < blob_.size()) {
            DictEnt e;
            uint16_t tl;
            memcpy(&tl, blob_.data() + pos, 2);
            e.toff = pos + 2;
            e.tl = tl;
            pos += 2 + tl;
            memcpy(&e.df, blob_.data() + pos, 4);
            memcpy(&e.off, blob_.data() + pos + 4, 8);
            memcpy(&e.nbytes, blob_.data() + pos + 12, 4);
            pos += 16;
            dict_.push(e);
        }
        join_path(p, sizeof p, dir, "post.bin");
        post_ = fopen(p, "rb");
        return post_ && titles_ && urls_ && sources_;
    }

    uint64_t ndocs() const { return ndocs_; }
    uint64_t ntokens() const { return ntokens_; }
    uint64_t nterms() const { return dict_.size(); }
    bool stemmed() const { return stem_; }

    // Заголовок документа (обрезается до cap-1 байт), завершается нулём.
    size_t title(uint32_t doc, char* buf, size_t cap) {
        return read_field(titles_, toff_, doc, buf, cap);
    }
    size_t url(uint32_t doc, char* buf, size_t cap) { return read_field(urls_, uoff_, doc, buf, cap); }
    size_t source(uint32_t doc, char* buf, size_t cap) { return read_field(sources_, soff_, doc, buf, cap); }

    // Находит терм; возвращает индекс записи словаря или -1.
    long lookup(const char* t, size_t tl) const {
        long lo = 0, hi = static_cast<long>(dict_.size()) - 1;
        while (lo <= hi) {
            long mid = (lo + hi) / 2;
            int c = bytes_cmp(blob_.data() + dict_[mid].toff, dict_[mid].tl, t, tl);
            if (c == 0) return mid;
            if (c < 0) lo = mid + 1; else hi = mid - 1;
        }
        return -1;
    }
    uint32_t df(long entry) const { return dict_[entry].df; }

    // Читает и раскодирует постинги терма: пары (doc, tf).
    void read_postings(long entry, Vec<uint32_t>& out) {
        out.clear();
        const DictEnt& e = dict_[entry];
        buf_.resize(e.nbytes + 16);
        fseek(post_, static_cast<long>(e.off), SEEK_SET);
        read_all(post_, buf_.data(), e.nbytes);
        const unsigned char* p = buf_.data();
        uint64_t doc = 0;
        for (uint32_t i = 0; i < e.df; i++) {
            doc += varint_get(p);
            uint64_t tf = varint_get(p);
            out.push(static_cast<uint32_t>(doc));
            out.push(static_cast<uint32_t>(tf));
        }
    }

    // Добавляет вклад BM25 всех термов запроса в score[]; новые документы заносит в touched.
    void accumulate(const char* q, size_t qn, float weight, float* score, Vec<uint32_t>& touched) {
        StrMap seen;
        struct Ctx {
            Searcher* self; StrMap* seen; float w; float* score; Vec<uint32_t>* touched;
        } ctx{this, &seen, weight, score, &touched};
        struct Em {
            Ctx* c;
            void operator()(const char* tok, size_t n, size_t) {
                char term[MAX_TOKEN_BYTES + 16];
                size_t tl = make_term(tok, n, c->self->stem_, term);
                bool added;
                c->seen->get_or_add(term, tl, &added);
                if (!added) return;  // повтор слова в запросе не усиливает вес
                c->self->add_term(term, tl, c->w, c->score, *c->touched);
            }
        } em{&ctx};
        tokenize(q, qn, em);
    }

private:
    struct DictEnt { uint64_t toff; uint16_t tl; uint32_t df; uint64_t off; uint32_t nbytes; };

    bool open_field(const char* dir, const char* off_name, const char* bin_name,
                    Vec<uint64_t>& offsets, FILE*& data) {
        char p[1100];
        join_path(p, sizeof p, dir, off_name);
        FILE* f = fopen(p, "rb");
        if (!f) return false;
        offsets.resize(ndocs_ + 1);
        read_all(f, offsets.data(), (ndocs_ + 1) * 8);
        fclose(f);
        join_path(p, sizeof p, dir, bin_name);
        data = fopen(p, "rb");
        return data != nullptr;
    }

    size_t read_field(FILE* data, const Vec<uint64_t>& offsets, uint32_t doc,
                      char* buf, size_t cap) {
        if (doc >= ndocs_ || cap == 0) { if (cap) buf[0] = 0; return 0; }
        uint64_t a = offsets[doc], b = offsets[doc + 1];
        size_t l = static_cast<size_t>(b - a);
        if (l > cap - 1) l = cap - 1;
        fseek(data, static_cast<long>(a), SEEK_SET);
        read_all(data, buf, l);
        buf[l] = 0;
        return l;
    }

    void add_term(const char* term, size_t tl, float w, float* score, Vec<uint32_t>& touched) {
        long e = lookup(term, tl);
        if (e < 0) return;
        const double k1 = 1.2, b = 0.75;
        double n = static_cast<double>(ndocs_), d = static_cast<double>(dict_[e].df);
        double idf = log(1.0 + (n - d + 0.5) / (d + 0.5));
        read_postings(e, tmp_);
        for (size_t i = 0; i < tmp_.size(); i += 2) {
            uint32_t doc = tmp_[i];
            double tf = tmp_[i + 1];
            double dl = doclen_[doc];
            double s = idf * tf * (k1 + 1.0) / (tf + k1 * (1.0 - b + b * dl / avgdl_));
            if (score[doc] == 0.0f) touched.push(doc);
            score[doc] += static_cast<float>(w * s);
        }
    }

    FILE *post_, *titles_, *urls_, *sources_;
    uint64_t ndocs_, ntokens_;
    bool stem_;
    double avgdl_;
    Vec<uint32_t> doclen_, tmp_;
    Vec<uint64_t> toff_, uoff_, soff_;
    Vec<char> blob_;
    Vec<DictEnt> dict_;
    Vec<unsigned char> buf_;
};

enum Mode { MODE_RAW = 0, MODE_STEM = 1, MODE_MIXED = 2 };

inline bool parse_mode(const char* s, Mode& m) {
    if (!strcmp(s, "raw")) { m = MODE_RAW; return true; }
    if (!strcmp(s, "stem")) { m = MODE_STEM; return true; }
    if (!strcmp(s, "mixed")) { m = MODE_MIXED; return true; }
    return false;
}
inline const char* mode_name(Mode m) { return m == MODE_RAW ? "raw" : (m == MODE_STEM ? "stem" : "mixed"); }

class Engine {
public:
    Engine() : raw_(nullptr), stem_(nullptr), bonus_(0.5f) {}
    ~Engine() { delete raw_; delete stem_; }

    // Любой из путей может быть nullptr (но не оба).
    bool open(const char* raw_dir, const char* stem_dir) {
        delete raw_; delete stem_;
        raw_ = stem_ = nullptr;
        if (raw_dir) { raw_ = new Searcher(); if (!raw_->open(raw_dir)) return false; }
        if (stem_dir) { stem_ = new Searcher(); if (!stem_->open(stem_dir)) return false; }
        Searcher* any = raw_ ? raw_ : stem_;
        if (!any) return false;
        if (raw_ && stem_ && raw_->ndocs() != stem_->ndocs()) return false;
        score_.resize(any->ndocs());
        return true;
    }
    void set_bonus(float b) { bonus_ = b; }
    bool has(Mode m) const {
        return m == MODE_RAW ? raw_ != nullptr : (m == MODE_STEM ? stem_ != nullptr : (raw_ && stem_));
    }
    uint64_t ndocs() const { return (raw_ ? raw_ : stem_)->ndocs(); }
    size_t title(uint32_t doc, char* buf, size_t cap) { return (raw_ ? raw_ : stem_)->title(doc, buf, cap); }
    size_t url(uint32_t doc, char* buf, size_t cap) { return (raw_ ? raw_ : stem_)->url(doc, buf, cap); }
    size_t source(uint32_t doc, char* buf, size_t cap) { return (raw_ ? raw_ : stem_)->source(doc, buf, cap); }
    Searcher* raw() { return raw_; }
    Searcher* stem() { return stem_; }

    // Возвращает число найденных (<= k). out — массив на k элементов.
    size_t search(const char* q, size_t qn, Mode m, size_t k, Hit* out) {
        if (!has(m) || k == 0) return 0;
        touched_.clear();
        if (m == MODE_RAW) raw_->accumulate(q, qn, 1.0f, score_.data(), touched_);
        else if (m == MODE_STEM) stem_->accumulate(q, qn, 1.0f, score_.data(), touched_);
        else {
            stem_->accumulate(q, qn, 1.0f, score_.data(), touched_);
            if (bonus_ > 0.0f) raw_->accumulate(q, qn, bonus_, score_.data(), touched_);
        }
        size_t cnt = 0;
        for (size_t i = 0; i < touched_.size(); i++) {
            uint32_t d = touched_[i];
            float s = score_[d];
            score_[d] = 0.0f;
            if (cnt == k && !better(s, d, out[k - 1])) continue;
            size_t pos = cnt < k ? cnt : k - 1;
            while (pos > 0 && better(s, d, out[pos - 1])) { out[pos] = out[pos - 1]; pos--; }
            out[pos].doc = d;
            out[pos].score = s;
            if (cnt < k) cnt++;
        }
        return cnt;
    }

private:
    static bool better(float s, uint32_t d, const Hit& h) {
        return s > h.score || (s == h.score && d < h.doc);
    }
    Searcher *raw_, *stem_;
    float bonus_;
    Vec<float> score_;
    Vec<uint32_t> touched_;
};

}  // namespace lab
