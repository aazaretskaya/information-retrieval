// Построение булева индекса, не помещающегося в память. Два алгоритма из лекции:
//
// SPIMI (Single-Pass In-Memory Indexing) — по умолчанию:
//   для каждого блока свой словарь терм -> список docID (хеш-таблица); постинги накапливаются по
//   мере появления, без сортировки; при заполнении блока терминов сортируются, блок сбрасывается
//   на диск; затем блоки сливаются k-путевым слиянием (бинарная куча). Словарь целиком в памяти
//   держать не нужно. Блоки охватывают непересекающиеся диапазоны docID, поэтому для терма
//   списки из блоков просто конкатенируются в порядке номеров блоков.
//
// BSBI (Blocked Sort-Based Indexing) — для сравнения:
//   глобальный словарь терм -> termID (в памяти); в блок попадают пары (termID, docID), блок
//   сортируется в памяти и пишется на диск; блоки сливаются по паре (termID, docID);
//   в конце словарь сортируется лексикографически и записывается вместе со смещениями.
#pragma once
#include "corpus.h"

namespace lab {

enum Algo { ALGO_SPIMI = 0, ALGO_BSBI = 1 };

inline const char* algo_name(Algo a) { return a == ALGO_SPIMI ? "spimi" : "bsbi"; }
inline bool parse_algo(const char* s, Algo& a) {
    if (!strcmp(s, "spimi")) { a = ALGO_SPIMI; return true; }
    if (!strcmp(s, "bsbi")) { a = ALGO_BSBI; return true; }
    return false;
}

struct BuildStats {
    uint64_t docs = 0, tokens = 0, terms = 0, postings = 0, blocks = 0;
    double merge_sec = 0;
};

class BuilderBase {
public:
    BuilderBase(const char* dir, bool stem, size_t limit)
        : dir_(dir), stem_(stem), limit_(limit ? limit : 1), doc_(0), tokens_(0), titles_(nullptr),
          urls_(nullptr), sources_(nullptr) {
        char p[1100];
        join_path(p, sizeof p, dir, "titles.bin");
        titles_ = fopen(p, "wb");
        join_path(p, sizeof p, dir, "urls.bin");
        urls_ = fopen(p, "wb");
        join_path(p, sizeof p, dir, "sources.bin");
        sources_ = fopen(p, "wb");
        titles_off_.push(0);
        urls_off_.push(0);
        sources_off_.push(0);
    }
    virtual ~BuilderBase() {
        if (titles_) fclose(titles_);
        if (urls_) fclose(urls_);
        if (sources_) fclose(sources_);
    }
    bool ok() const { return titles_ != nullptr && urls_ != nullptr && sources_ != nullptr; }

    void add_document(const char* title, size_t tlen,
                      const char* url, size_t ulen,
                      const char* source, size_t slen,
                      const char* text, size_t xlen) {
        write_all(titles_, title, tlen);
        titles_off_.push(titles_off_.back() + tlen);
        write_all(urls_, url, ulen);
        urls_off_.push(urls_off_.back() + ulen);
        write_all(sources_, source, slen);
        sources_off_.push(sources_off_.back() + slen);
        struct Em {
            BuilderBase* self;
            void operator()(const char* t, size_t n, size_t) {
                char term[MAX_TOKEN_BYTES + 16];
                size_t tl = make_term(t, n, self->stem_, term);
                if (tl == 0) return;
                self->tokens_++;
                self->on_term(term, tl);
            }
        } em{this};
        tokenize(text, xlen, em);
        end_doc();
        doc_++;
    }

    BuildStats finish() {
        fclose(titles_);
        titles_ = nullptr;
        fclose(urls_);
        urls_ = nullptr;
        fclose(sources_);
        sources_ = nullptr;
        char p[1100];
        join_path(p, sizeof p, dir_, "titles.off");
        FILE* f = fopen(p, "wb");
        if (!f) die("cannot write titles.off");
        write_all(f, titles_off_.data(), titles_off_.size() * 8);
        fclose(f);

        join_path(p, sizeof p, dir_, "urls.off");
        f = fopen(p, "wb");
        if (!f) die("cannot write urls.off");
        write_all(f, urls_off_.data(), urls_off_.size() * 8);
        fclose(f);

        join_path(p, sizeof p, dir_, "sources.off");
        f = fopen(p, "wb");
        if (!f) die("cannot write sources.off");
        write_all(f, sources_off_.data(), sources_off_.size() * 8);
        fclose(f);

        BuildStats st;
        double t0 = now_seconds();
        merge(st);
        st.merge_sec = now_seconds() - t0;
        st.docs = doc_;
        st.tokens = tokens_;

        join_path(p, sizeof p, dir_, "meta.txt");
        f = fopen(p, "wb");
        if (!f) die("cannot write meta.txt");
        fprintf(f, "ndocs %llu\nnterms %llu\npostings %llu\nstem %d\nalgo %s\n",
                static_cast<unsigned long long>(st.docs), static_cast<unsigned long long>(st.terms),
                static_cast<unsigned long long>(st.postings), stem_ ? 1 : 0, algo());
        fclose(f);
        return st;
    }

protected:
    virtual void on_term(const char* t, size_t tl) = 0;  // вызывается для каждого токена
    virtual void end_doc() = 0;                          // конец документа (docID = doc_)
    virtual void merge(BuildStats& st) = 0;              // слияние блоков и запись dict.bin/post.bin
    virtual const char* algo() const = 0;

    void block_path(char* out, size_t cap, uint64_t i) const {
        snprintf(out, cap, "%s/block_%06llu.tmp", dir_, static_cast<unsigned long long>(i));
    }

    const char* dir_;
    bool stem_;
    size_t limit_;
    uint64_t doc_, tokens_;
    FILE* titles_;
    FILE* urls_;
    FILE* sources_;
    Vec<uint64_t> titles_off_;
    Vec<uint64_t> urls_off_;
    Vec<uint64_t> sources_off_;
};

// =====================================================================================
// SPIMI
// =====================================================================================
class SpimiBuilder : public BuilderBase {
public:
    SpimiBuilder(const char* dir, bool stem, size_t limit)
        : BuilderBase(dir, stem, limit), postings_in_block_(0), blocks_(0) {}
    ~SpimiBuilder() override {
        for (size_t i = 0; i < lists_.size(); i++) free(lists_[i].d);
    }

protected:
    const char* algo() const override { return "spimi"; }

    void on_term(const char* t, size_t tl) override {
        bool added;
        uint32_t id = map_.get_or_add(t, tl, &added);
        if (added) { PostList pl = {nullptr, 0, 0}; lists_.push(pl); }
        PostList& pl = lists_[id];
        if (pl.n > 0 && pl.d[pl.n - 1] == doc_) return;  // терм уже встречался в этом документе
        if (pl.n == pl.cap) {                            // «DoublePostingsList»: удвоение списка
            uint32_t nc = pl.cap ? pl.cap * 2 : 2;
            uint32_t* nd = static_cast<uint32_t*>(realloc(pl.d, static_cast<size_t>(nc) * 4));
            if (!nd) die("out of memory");
            pl.d = nd;
            pl.cap = nc;
        }
        pl.d[pl.n++] = static_cast<uint32_t>(doc_);
        postings_in_block_++;
    }

    void end_doc() override {
        if (postings_in_block_ >= limit_) flush_block();
    }

    void merge(BuildStats& st) override {
        if (map_.size() > 0) flush_block();
        st.blocks = blocks_;
        merge_blocks(st);
    }

private:
    struct PostList { uint32_t* d; uint32_t n, cap; };

    struct TermLess {
        const StrMap* m;
        bool operator()(uint32_t a, uint32_t b) const {
            return bytes_cmp(m->key(a), m->keylen(a), m->key(b), m->keylen(b)) < 0;
        }
    };

    // Блок на диске: [u16 длина][терм][u32 n][n x u32 docID], записи отсортированы по терму.
    void flush_block() {
        Vec<uint32_t> order;
        order.resize(map_.size());
        for (size_t i = 0; i < order.size(); i++) order[i] = static_cast<uint32_t>(i);
        sort(order.data(), order.size(), TermLess{&map_});
        char p[1100];
        block_path(p, sizeof p, blocks_);
        FILE* f = fopen(p, "wb");
        if (!f) die("cannot create block file");
        static char iobuf[1 << 16];
        setvbuf(f, iobuf, _IOFBF, sizeof iobuf);
        for (size_t k = 0; k < order.size(); k++) {
            uint32_t id = order[k];
            uint16_t tl = static_cast<uint16_t>(map_.keylen(id));
            write_all(f, &tl, 2);
            write_all(f, map_.key(id), tl);
            write_all(f, &lists_[id].n, 4);
            write_all(f, lists_[id].d, static_cast<size_t>(lists_[id].n) * 4);
        }
        fclose(f);
        blocks_++;
        for (size_t i = 0; i < lists_.size(); i++) free(lists_[i].d);
        lists_.clear();
        map_.clear();
        postings_in_block_ = 0;
    }

    struct BlockIn {
        FILE* f;
        char term[MAX_TOKEN_BYTES + 16];
        uint16_t tl;
        uint32_t n;
        bool alive;
    };
    static bool block_next(BlockIn& b) {
        uint16_t tl;
        if (fread(&tl, 1, 2, b.f) != 2) { b.alive = false; return false; }
        b.tl = tl;
        read_all(b.f, b.term, tl);
        read_all(b.f, &b.n, 4);
        return true;
    }

    void merge_blocks(BuildStats& st) {
        size_t nb = static_cast<size_t>(blocks_);
        Vec<BlockIn> in;
        in.resize(nb);
        char p[1100];
        for (size_t i = 0; i < nb; i++) {
            block_path(p, sizeof p, i);
            in[i].f = fopen(p, "rb");
            if (!in[i].f) die("cannot open block file");
            in[i].alive = true;
            block_next(in[i]);
        }
        // бинарная куча номеров блоков; ключ: (терм, номер блока)
        Vec<uint32_t> heap;
        struct HLess {
            BlockIn* b;
            bool operator()(uint32_t x, uint32_t y) const {
                int c = bytes_cmp(b[x].term, b[x].tl, b[y].term, b[y].tl);
                return c < 0 || (c == 0 && x < y);
            }
        } hl{in.data()};
        auto sift_up = [&](size_t i) {
            while (i > 0) {
                size_t par = (i - 1) / 2;
                if (hl(heap[i], heap[par])) { uint32_t t = heap[i]; heap[i] = heap[par]; heap[par] = t; i = par; }
                else break;
            }
        };
        auto sift_dn = [&](size_t i) {
            for (;;) {
                size_t l = 2 * i + 1, r = l + 1, m = i;
                if (l < heap.size() && hl(heap[l], heap[m])) m = l;
                if (r < heap.size() && hl(heap[r], heap[m])) m = r;
                if (m == i) break;
                uint32_t t = heap[i]; heap[i] = heap[m]; heap[m] = t;
                i = m;
            }
        };
        for (size_t i = 0; i < nb; i++)
            if (in[i].alive) { heap.push(static_cast<uint32_t>(i)); sift_up(heap.size() - 1); }

        join_path(p, sizeof p, dir_, "post.bin");
        FILE* post = fopen(p, "wb");
        join_path(p, sizeof p, dir_, "dict.bin");
        FILE* dict = fopen(p, "wb");
        if (!post || !dict) die("cannot create post.bin/dict.bin");
        static char b1[1 << 20], b2[1 << 20];
        setvbuf(post, b1, _IOFBF, sizeof b1);
        setvbuf(dict, b2, _IOFBF, sizeof b2);

        Vec<uint32_t> raw;
        uint64_t off = 0, nterms = 0;
        char cur[MAX_TOKEN_BYTES + 16];
        while (!heap.empty()) {
            uint16_t cl = in[heap[0]].tl;
            memcpy(cur, in[heap[0]].term, cl);
            uint64_t df = 0;
            while (!heap.empty()) {
                uint32_t b = heap[0];
                if (in[b].tl != cl || memcmp(in[b].term, cur, cl) != 0) break;
                raw.resize(in[b].n);
                read_all(in[b].f, raw.data(), static_cast<size_t>(in[b].n) * 4);
                write_all(post, raw.data(), static_cast<size_t>(in[b].n) * 4);
                df += in[b].n;
                if (block_next(in[b])) sift_dn(0);
                else {
                    heap[0] = heap.back();
                    heap.resize(heap.size() - 1);
                    if (!heap.empty()) sift_dn(0);
                }
            }
            uint32_t df32 = static_cast<uint32_t>(df);
            write_all(dict, &cl, 2);
            write_all(dict, cur, cl);
            write_all(dict, &df32, 4);
            write_all(dict, &off, 8);
            off += df * 4;
            st.postings += df;
            nterms++;
        }
        fclose(post);
        fclose(dict);
        st.terms = nterms;
        for (size_t i = 0; i < nb; i++) {
            fclose(in[i].f);
            block_path(p, sizeof p, i);
            remove(p);
        }
    }

    size_t postings_in_block_;
    uint64_t blocks_;
    StrMap map_;
    Vec<PostList> lists_;
};

// =====================================================================================
// BSBI
// =====================================================================================
class BsbiBuilder : public BuilderBase {
public:
    BsbiBuilder(const char* dir, bool stem, size_t limit) : BuilderBase(dir, stem, limit), blocks_(0) {}

protected:
    const char* algo() const override { return "bsbi"; }

    void on_term(const char* t, size_t tl) override {
        doc_terms_.push(terms_.get_or_add(t, tl));  // глобальный словарь терм -> termID
    }

    void end_doc() override {
        sort(doc_terms_.data(), doc_terms_.size(), [](uint32_t a, uint32_t b) { return a < b; });
        for (size_t i = 0; i < doc_terms_.size(); i++) {
            if (i > 0 && doc_terms_[i] == doc_terms_[i - 1]) continue;  // повтор терма в документе
            block_.push((static_cast<uint64_t>(doc_terms_[i]) << 32) | static_cast<uint32_t>(doc_));
        }
        doc_terms_.clear();
        if (block_.size() >= limit_) flush_block();
    }

    void merge(BuildStats& st) override {
        if (block_.size() > 0) flush_block();
        st.blocks = blocks_;
        merge_blocks(st);
    }

private:
    // Блок на диске: отсортированный массив uint64 = (termID << 32) | docID.
    void flush_block() {
        sort(block_.data(), block_.size(), [](uint64_t a, uint64_t b) { return a < b; });
        char p[1100];
        block_path(p, sizeof p, blocks_);
        FILE* f = fopen(p, "wb");
        if (!f) die("cannot create block file");
        write_all(f, block_.data(), block_.size() * 8);
        fclose(f);
        blocks_++;
        block_.clear();
    }

    static const size_t BUFN = 4096;
    struct BlockIn {
        FILE* f;
        size_t pos, len;
        bool alive;
        uint64_t buf[BUFN];
        uint64_t head() const { return buf[pos]; }
    };
    static bool refill(BlockIn& b) {
        b.len = fread(b.buf, 8, BUFN, b.f);
        b.pos = 0;
        b.alive = b.len > 0;
        return b.alive;
    }
    static bool advance(BlockIn& b) {
        if (++b.pos < b.len) return true;
        return refill(b);
    }

    struct TermLess {
        const StrMap* m;
        bool operator()(uint32_t a, uint32_t b) const {
            return bytes_cmp(m->key(a), m->keylen(a), m->key(b), m->keylen(b)) < 0;
        }
    };

    void merge_blocks(BuildStats& st) {
        size_t nb = static_cast<size_t>(blocks_);
        Vec<BlockIn> in;
        in.resize(nb);
        char p[1100];
        for (size_t i = 0; i < nb; i++) {
            block_path(p, sizeof p, i);
            in[i].f = fopen(p, "rb");
            if (!in[i].f) die("cannot open block file");
            refill(in[i]);
        }
        Vec<uint32_t> heap;
        struct HLess {
            BlockIn* b;
            bool operator()(uint32_t x, uint32_t y) const { return b[x].head() < b[y].head(); }
        } hl{in.data()};
        auto sift_up = [&](size_t i) {
            while (i > 0) {
                size_t par = (i - 1) / 2;
                if (hl(heap[i], heap[par])) { uint32_t t = heap[i]; heap[i] = heap[par]; heap[par] = t; i = par; }
                else break;
            }
        };
        auto sift_dn = [&](size_t i) {
            for (;;) {
                size_t l = 2 * i + 1, r = l + 1, m = i;
                if (l < heap.size() && hl(heap[l], heap[m])) m = l;
                if (r < heap.size() && hl(heap[r], heap[m])) m = r;
                if (m == i) break;
                uint32_t t = heap[i]; heap[i] = heap[m]; heap[m] = t;
                i = m;
            }
        };
        for (size_t i = 0; i < nb; i++)
            if (in[i].alive) { heap.push(static_cast<uint32_t>(i)); sift_up(heap.size() - 1); }

        join_path(p, sizeof p, dir_, "post.bin");
        FILE* post = fopen(p, "wb");
        if (!post) die("cannot create post.bin");
        static char b1[1 << 20];
        setvbuf(post, b1, _IOFBF, sizeof b1);

        size_t nterms = terms_.size();
        Vec<uint64_t> off;
        Vec<uint32_t> df;
        off.resize(nterms);
        df.resize(nterms);
        Vec<uint32_t> out;
        uint64_t written = 0;
        while (!heap.empty()) {
            uint32_t b = heap[0];
            uint64_t key = in[b].head();
            uint32_t t = static_cast<uint32_t>(key >> 32);
            if (df[t] == 0) off[t] = written * 4;
            df[t]++;
            out.push(static_cast<uint32_t>(key & 0xFFFFFFFFu));
            written++;
            if (out.size() >= (1u << 20)) { write_all(post, out.data(), out.size() * 4); out.clear(); }
            if (advance(in[b])) sift_dn(0);
            else {
                heap[0] = heap.back();
                heap.resize(heap.size() - 1);
                if (!heap.empty()) sift_dn(0);
            }
        }
        write_all(post, out.data(), out.size() * 4);
        fclose(post);

        // словарь: сортировка термов лексикографически, запись со смещениями
        Vec<uint32_t> order;
        order.resize(nterms);
        for (size_t i = 0; i < nterms; i++) order[i] = static_cast<uint32_t>(i);
        sort(order.data(), order.size(), TermLess{&terms_});
        join_path(p, sizeof p, dir_, "dict.bin");
        FILE* dict = fopen(p, "wb");
        if (!dict) die("cannot create dict.bin");
        static char b2[1 << 20];
        setvbuf(dict, b2, _IOFBF, sizeof b2);
        for (size_t k = 0; k < nterms; k++) {
            uint32_t id = order[k];
            uint16_t tl = static_cast<uint16_t>(terms_.keylen(id));
            write_all(dict, &tl, 2);
            write_all(dict, terms_.key(id), tl);
            write_all(dict, &df[id], 4);
            write_all(dict, &off[id], 8);
        }
        fclose(dict);
        st.terms = nterms;
        st.postings = written;
        for (size_t i = 0; i < nb; i++) {
            fclose(in[i].f);
            block_path(p, sizeof p, i);
            remove(p);
        }
    }

    uint64_t blocks_;
    StrMap terms_;
    Vec<uint32_t> doc_terms_;
    Vec<uint64_t> block_;
};

// Строит индекс из файла корпуса. max_docs == 0 — весь корпус. false — не удалось прочитать
// корпус или создать файлы индекса (каталог должен существовать).
inline bool build_index(const char* corpus, const char* dir, bool stem, Algo algo, uint64_t max_docs,
                        size_t block_postings, BuildStats* out) {
    LineReader r(corpus);
    if (!r.ok()) return false;
    BuilderBase* b = algo == ALGO_SPIMI ? static_cast<BuilderBase*>(new SpimiBuilder(dir, stem, block_postings))
                                        : static_cast<BuilderBase*>(new BsbiBuilder(dir, stem, block_postings));
    if (!b->ok()) { delete b; return false; }
    const char* line;
    size_t len;
    uint64_t n = 0;
    while ((max_docs == 0 || n < max_docs) && r.next(line, len)) {
        DocumentFields fields;
        if (!split_doc(line, len, fields)) { delete b; return false; }
        b->add_document(fields.title, fields.title_length,
                        fields.url, fields.url_length,
                        fields.source, fields.source_length,
                        fields.text, fields.text_length);
        n++;
    }
    *out = b->finish();
    delete b;
    return true;
}

}  // namespace lab
