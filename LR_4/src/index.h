// Построение инвертированного индекса, не помещающегося в память (SPIMI):
//  1. Документы читаются потоком, токены накапливаются в блоке в памяти.
//  2. При превышении лимита постингов блок сортируется по терму и сбрасывается на диск.
//  3. Блоки сливаются k-путевым слиянием (бинарная куча) в итоговый индекс с varint-сжатием.
//
// Формат корпуса (после tools/prepare_corpus.py): одна строка = один документ,
// "заголовок<TAB>URL<TAB>источник<TAB>текст", UTF-8.
// Старый формат "заголовок<TAB>текст" также поддерживается.
// Идентификатор документа = номер строки (с нуля).
//
// Файлы индекса (каталог DIR):
//   meta.txt     — ndocs, ntokens, nterms, mode
//   doclen.bin   — uint32 x ndocs (длина документа в токенах)
//   titles.bin   — заголовки подряд; titles.off — uint64 x (ndocs+1) смещения
//   urls.bin     — URL подряд; urls.off — uint64 x (ndocs+1) смещения
//   sources.bin  — источники подряд; sources.off — uint64 x (ndocs+1) смещения
//   dict.bin     — отсортированный словарь: [u16 len][term][u32 df][u64 off][u32 bytes]
//   post.bin     — для каждого терма df пар varint (дельта docid, tf)
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "ds.h"
#include "lemmatizer.h"
#include "stemmer.h"
#include "tokenizer.h"

namespace lab {

// ---------- построчное чтение файла (с ростом буфера под длинные строки) ----------
class LineReader {
public:
    explicit LineReader(const char* path) : f_(fopen(path, "rb")), pos_(0), end_(0), eof_(false) {
        buf_.resize(1 << 20);
    }
    ~LineReader() { if (f_) fclose(f_); }
    bool ok() const { return f_ != nullptr; }
    // Возвращает следующую строку без '\n' (и без '\r'). Указатель действителен до следующего вызова.
    bool next(const char*& line, size_t& len) {
        if (!f_) return false;
        for (;;) {
            char* nl = static_cast<char*>(memchr(buf_.data() + pos_, '\n', end_ - pos_));
            if (nl) {
                size_t l = static_cast<size_t>(nl - (buf_.data() + pos_));
                line = buf_.data() + pos_;
                len = (l > 0 && line[l - 1] == '\r') ? l - 1 : l;
                pos_ += l + 1;
                return true;
            }
            if (eof_) {
                if (pos_ == end_) return false;
                line = buf_.data() + pos_;
                len = end_ - pos_;
                pos_ = end_;
                return true;
            }
            // дочитать
            if (pos_ > 0) {
                memmove(buf_.data(), buf_.data() + pos_, end_ - pos_);
                end_ -= pos_;
                pos_ = 0;
            }
            if (end_ == buf_.size()) buf_.resize(buf_.size() * 2);
            size_t got = fread(buf_.data() + end_, 1, buf_.size() - end_, f_);
            if (got == 0) eof_ = true;
            end_ += got;
        }
    }

private:
    FILE* f_;
    Vec<char> buf_;
    size_t pos_, end_;
    bool eof_;
};

struct DocFields {
    const char *title, *url, *source, *text;
    size_t tlen, ulen, slen, xlen;
};

inline DocFields split_doc_fields(const char* line, size_t len) {
    DocFields f = {line, line, line, line, 0, 0, 0, len};
    const char* t1 = static_cast<const char*>(memchr(line, '\t', len));
    if (!t1) return f;
    f.title = line;
    f.tlen = static_cast<size_t>(t1 - line);
    const char* end = line + len;
    const char* t2 = static_cast<const char*>(memchr(t1 + 1, '\t', static_cast<size_t>(end - t1 - 1)));
    const char* t3 = t2 ? static_cast<const char*>(memchr(t2 + 1, '\t', static_cast<size_t>(end - t2 - 1))) : nullptr;
    if (!t2 || !t3) {
        f.text = t1 + 1;
        f.xlen = static_cast<size_t>(end - f.text);
        return f;
    }
    f.url = t1 + 1;
    f.ulen = static_cast<size_t>(t2 - f.url);
    f.source = t2 + 1;
    f.slen = static_cast<size_t>(t3 - f.source);
    f.text = t3 + 1;
    f.xlen = static_cast<size_t>(end - f.text);
    return f;
}

inline void split_doc(const char* line, size_t len, const char*& title, size_t& tlen,
                      const char*& text, size_t& xlen) {
    DocFields f = split_doc_fields(line, len);
    title = f.title; tlen = f.tlen; text = f.text; xlen = f.xlen;
}

enum Mode { MODE_RAW = 0, MODE_STEM = 1, MODE_LEMMA = 2 };

inline bool parse_mode(const char* s, Mode& m) {
    if (!strcmp(s, "raw")) { m = MODE_RAW; return true; }
    if (!strcmp(s, "stem")) { m = MODE_STEM; return true; }
    if (!strcmp(s, "lemma")) { m = MODE_LEMMA; return true; }
    return false;
}
inline const char* mode_name(Mode m) {
    return m == MODE_RAW ? "raw" : (m == MODE_STEM ? "stem" : "lemma");
}

// Единая нормализация для индексации и запросов.
inline size_t make_term(const char* tok, size_t n, Mode mode,
                        const Lemmatizer* lemmatizer, char* out) {
    if (mode == MODE_STEM) return stem_token(tok, n, out);
    if (mode == MODE_LEMMA) return lemmatizer->lemmatize(tok, n, out);
    memcpy(out, tok, n);
    return n;
}

inline void join_path(char* out, size_t cap, const char* dir, const char* name) {
    snprintf(out, cap, "%s/%s", dir, name);
}

inline void write_all(FILE* f, const void* p, size_t n) {
    if (n && fwrite(p, 1, n, f) != n) die("write error");
}
inline void read_all(FILE* f, void* p, size_t n) {
    if (n && fread(p, 1, n, f) != n) die("read error (truncated index?)");
}

// ---------- построитель ----------
struct BuildStats {
    uint64_t docs = 0, tokens = 0, terms = 0, blocks = 0;
};

class IndexBuilder {
public:
    IndexBuilder(const char* dir, Mode mode, const Lemmatizer* lemmatizer, size_t block_postings)
        : dir_(dir), mode_(mode), lemmatizer_(lemmatizer), limit_(block_postings),
          postings_in_block_(0), doc_(0), blocks_(0) {
        char p[1024];
        join_path(p, sizeof p, dir, "titles.bin");
        titles_ = fopen(p, "wb");
        join_path(p, sizeof p, dir, "urls.bin");
        urls_ = fopen(p, "wb");
        join_path(p, sizeof p, dir, "sources.bin");
        sources_ = fopen(p, "wb");
        if (!titles_ || !urls_ || !sources_)
            die("cannot create index directory files (does the directory exist?)");
        titles_off_.push(0); urls_off_.push(0); sources_off_.push(0);
    }
    ~IndexBuilder() {
        for (size_t i = 0; i < lists_.size(); i++) free(lists_[i].d);
    }

    void add_document(const char* title, size_t tlen, const char* url, size_t ulen,
                      const char* source, size_t slen, const char* text, size_t xlen) {
        write_all(titles_, title, tlen);
        titles_off_.push(titles_off_.back() + tlen);
        write_all(urls_, url, ulen);
        urls_off_.push(urls_off_.back() + ulen);
        write_all(sources_, source, slen);
        sources_off_.push(sources_off_.back() + slen);
        cur_len_ = 0;
        struct Em {
            IndexBuilder* self;
            void operator()(const char* t, size_t n, size_t) { self->on_token(t, n); }
        } em{this};
        tokenize(text, xlen, em);
        doclen_.push(static_cast<uint32_t>(cur_len_));
        total_tokens_ += cur_len_;
        doc_++;
        if (postings_in_block_ >= limit_) flush_block();
    }

    // Завершает построение: слияние блоков, запись словаря и служебных файлов.
    BuildStats finish() {
        fclose(titles_);
        fclose(urls_);
        fclose(sources_);
        if (!lists_.empty() || blocks_ == 0) flush_block();
        char p[1024];
        write_offsets(p, "titles.off", titles_off_);
        write_offsets(p, "urls.off", urls_off_);
        write_offsets(p, "sources.off", sources_off_);
        join_path(p, sizeof p, dir_, "doclen.bin");
        FILE* f = fopen(p, "wb");
        if (!f) die("cannot write doclen.bin");
        write_all(f, doclen_.data(), doclen_.size() * 4);
        fclose(f);

        uint64_t nterms = merge_blocks();

        join_path(p, sizeof p, dir_, "meta.txt");
        f = fopen(p, "wb");
        if (!f) die("cannot write meta.txt");
        fprintf(f, "ndocs %llu\nntokens %llu\nnterms %llu\nmode %s\n",
                static_cast<unsigned long long>(doc_), static_cast<unsigned long long>(total_tokens_),
                static_cast<unsigned long long>(nterms), mode_name(mode_));
        fclose(f);
        BuildStats st;
        st.docs = doc_; st.tokens = total_tokens_; st.terms = nterms; st.blocks = blocks_;
        return st;
    }

private:
    struct PostList { uint32_t* d; uint32_t n, cap; };  // d: пары (doc, tf)

    void write_offsets(char* path, const char* name, const Vec<uint64_t>& offsets) {
        join_path(path, 1024, dir_, name);
        FILE* file = fopen(path, "wb");
        if (!file) die("cannot write metadata offsets");
        write_all(file, offsets.data(), offsets.size() * sizeof(uint64_t));
        fclose(file);
    }

    void on_token(const char* tok, size_t n) {
        char term[MAX_TOKEN_BYTES + 16];
        size_t tl = make_term(tok, n, mode_, lemmatizer_, term);
        if (tl == 0) return;
        cur_len_++;
        bool added;
        uint32_t id = map_.get_or_add(term, tl, &added);
        if (added) { PostList pl = {nullptr, 0, 0}; lists_.push(pl); }
        PostList& pl = lists_[id];
        if (pl.n > 0 && pl.d[2 * (pl.n - 1)] == doc_) {
            pl.d[2 * (pl.n - 1) + 1]++;
            return;
        }
        if (pl.n == pl.cap) {
            uint32_t nc = pl.cap ? pl.cap * 2 : 4;
            uint32_t* nd = static_cast<uint32_t*>(realloc(pl.d, static_cast<size_t>(nc) * 8));
            if (!nd) die("out of memory");
            pl.d = nd;
            pl.cap = nc;
        }
        pl.d[2 * pl.n] = static_cast<uint32_t>(doc_);
        pl.d[2 * pl.n + 1] = 1;
        pl.n++;
        postings_in_block_++;
    }

    struct TermLess {
        const StrMap* m;
        bool operator()(uint32_t a, uint32_t b) const {
            return bytes_cmp(m->key(a), m->keylen(a), m->key(b), m->keylen(b)) < 0;
        }
    };

    void block_path(char* out, size_t cap, uint64_t i) const {
        snprintf(out, cap, "%s/block_%06llu.tmp", dir_, static_cast<unsigned long long>(i));
    }

    void flush_block() {
        Vec<uint32_t> order;
        order.resize(map_.size());
        for (size_t i = 0; i < order.size(); i++) order[i] = static_cast<uint32_t>(i);
        TermLess less{&map_};
        sort(order.data(), order.size(), less);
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
            write_all(f, lists_[id].d, static_cast<size_t>(lists_[id].n) * 8);
        }
        fclose(f);
        blocks_++;
        for (size_t i = 0; i < lists_.size(); i++) free(lists_[i].d);
        lists_.clear();
        map_.clear();
        postings_in_block_ = 0;
    }

    // --- чтение блока при слиянии ---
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

    uint64_t merge_blocks() {
        size_t nb = static_cast<size_t>(blocks_);
        Vec<BlockIn> in;
        in.resize(nb);
        char p[1100];
        for (size_t i = 0; i < nb; i++) {
            block_path(p, sizeof p, i);
            in[i].f = fopen(p, "rb");
            if (!in[i].f) die("cannot open block file");
            in[i].alive = true;
            if (!block_next(in[i])) in[i].alive = false;
        }
        // бинарная куча индексов блоков, ключ: (терм, номер блока)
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

        Vec<unsigned char> enc;
        Vec<uint32_t> raw;
        uint64_t off = 0, nterms = 0;
        char cur[MAX_TOKEN_BYTES + 16];
        while (!heap.empty()) {
            uint16_t cl = in[heap[0]].tl;
            memcpy(cur, in[heap[0]].term, cl);
            enc.clear();
            uint64_t df = 0, prev = 0;
            // Все блоки с этим термом приходят в порядке возрастания номера блока => docid возрастают.
            while (!heap.empty()) {
                uint32_t b = heap[0];
                if (in[b].tl != cl || memcmp(in[b].term, cur, cl) != 0) break;
                raw.resize(static_cast<size_t>(in[b].n) * 2);
                read_all(in[b].f, raw.data(), static_cast<size_t>(in[b].n) * 8);
                for (uint32_t k = 0; k < in[b].n; k++) {
                    varint_put(enc, raw[2 * k] - prev);
                    varint_put(enc, raw[2 * k + 1]);
                    prev = raw[2 * k];
                }
                df += in[b].n;
                if (block_next(in[b])) sift_dn(0);
                else {  // блок исчерпан: убрать из кучи
                    heap[0] = heap.back();
                    heap.resize(heap.size() - 1);
                    if (!heap.empty()) sift_dn(0);
                }
            }
            write_all(post, enc.data(), enc.size());
            uint32_t df32 = static_cast<uint32_t>(df), nbytes = static_cast<uint32_t>(enc.size());
            write_all(dict, &cl, 2);
            write_all(dict, cur, cl);
            write_all(dict, &df32, 4);
            write_all(dict, &off, 8);
            write_all(dict, &nbytes, 4);
            off += nbytes;
            nterms++;
        }
        fclose(post);
        fclose(dict);
        for (size_t i = 0; i < nb; i++) {
            fclose(in[i].f);
            block_path(p, sizeof p, i);
            remove(p);
        }
        return nterms;
    }

    const char* dir_;
    Mode mode_;
    const Lemmatizer* lemmatizer_;
    size_t limit_;
    size_t postings_in_block_;
    uint64_t doc_, blocks_;
    uint64_t total_tokens_ = 0, cur_len_ = 0;
    FILE *titles_, *urls_, *sources_;
    StrMap map_;
    Vec<PostList> lists_;
    Vec<uint32_t> doclen_;
    Vec<uint64_t> titles_off_, urls_off_, sources_off_;
};

// Строит индекс из файла корпуса. max_docs == 0 — весь файл.
inline bool build_index(const char* corpus, const char* dir, Mode mode,
                        const Lemmatizer* lemmatizer, uint64_t max_docs,
                        size_t block_postings, BuildStats* out) {
    if (mode == MODE_LEMMA && (!lemmatizer || !lemmatizer->loaded())) return false;
    LineReader r(corpus);
    if (!r.ok()) return false;
    IndexBuilder b(dir, mode, lemmatizer, block_postings);
    const char* line;
    size_t len;
    uint64_t n = 0;
    while ((max_docs == 0 || n < max_docs) && r.next(line, len)) {
        DocFields f = split_doc_fields(line, len);
        b.add_document(f.title, f.tlen, f.url, f.ulen, f.source, f.slen, f.text, f.xlen);
        n++;
    }
    *out = b.finish();
    return true;
}

}  // namespace lab
