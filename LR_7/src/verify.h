// Проверка корректности построенного индекса.
//  1. verify_structure — полный проход по индексу: словарь строго отсортирован, списки документов
//     строго возрастают, docID < ndocs, смещения в границах post.bin, сумма df = число постингов,
//     размер post.bin = 4 * число постингов.
//  2. verify_sample   — независимая проверка по корпусу: для каждого step-го документа его
//     термы заново выделяются из текста, и каждый терм должен быть найден в индексе, а docID — в его списке.
//  3. count_pairs     — независимый подсчёт всех пар (документ, уникальный терм) по корпусу;
//     должен совпасть с числом постингов индекса.
#pragma once
#include "index_reader.h"

namespace lab {

struct VerifyReport {
    uint64_t lists = 0, postings = 0, bad_structure = 0;
    uint64_t docs_sampled = 0, terms_checked = 0, missing = 0;
    uint64_t title_mismatch = 0, url_mismatch = 0, source_mismatch = 0;
    char first_error[256];
    VerifyReport() { first_error[0] = 0; }
    void error(const char* msg) {
        if (!first_error[0]) snprintf(first_error, sizeof first_error, "%s", msg);
    }
};

inline bool verify_structure(const IndexReader& ix, VerifyReport& r) {
    Vec<uint32_t> list;
    struct Segment { uint64_t begin, end; };
    Vec<Segment> segments;
    uint64_t total = 0;
    for (size_t e = 0; e < ix.nterms(); e++) {
        r.lists++;
        if (e > 0 && bytes_cmp(ix.term(e - 1), ix.term_len(e - 1), ix.term(e), ix.term_len(e)) >= 0) {
            r.bad_structure++;
            r.error("dictionary is not strictly sorted");
        }
        uint32_t df = ix.df(e);
        if (df == 0) { r.bad_structure++; r.error("term with empty postings list"); continue; }
        if (ix.offset(e) + static_cast<uint64_t>(df) * 4 > ix.post_bytes()) {
            r.bad_structure++;
            r.error("postings list outside post.bin");
            continue;
        }
        segments.push(Segment{ix.offset(e), ix.offset(e) + static_cast<uint64_t>(df) * 4});
        if (!ix.read_postings(e, list)) { r.bad_structure++; r.error("cannot read postings"); continue; }
        for (size_t i = 0; i < list.size(); i++) {
            if (list[i] >= ix.ndocs()) { r.bad_structure++; r.error("docID out of range"); break; }
            if (i > 0 && list[i - 1] >= list[i]) { r.bad_structure++; r.error("postings not strictly increasing"); break; }
        }
        total += df;
    }
    r.postings = total;
    sort(segments.data(), segments.size(), [](const Segment& a, const Segment& b) {
        return a.begin < b.begin;
    });
    uint64_t expected = 0;
    for (size_t i = 0; i < segments.size(); i++) {
        if (segments[i].begin != expected) {
            r.bad_structure++;
            r.error(segments[i].begin < expected ? "postings lists overlap" : "gap between postings lists");
            break;
        }
        expected = segments[i].end;
    }
    if (expected != ix.post_bytes()) {
        r.bad_structure++;
        r.error("postings lists do not cover post.bin");
    }
    if (total != ix.npostings()) { r.bad_structure++; r.error("sum of df != postings in meta.txt"); }
    if (ix.post_bytes() != ix.npostings() * 4) { r.bad_structure++; r.error("post.bin size mismatch"); }
    return r.bad_structure == 0;
}

// Проверка по корпусу: каждый step-й документ (step >= 1).
inline bool verify_sample(const char* corpus, const IndexReader& ix, uint64_t step, VerifyReport& r) {
    if (step == 0) step = 1;
    LineReader rd(corpus);
    if (!rd.ok()) { r.error("cannot read corpus"); return false; }
    const char* line;
    size_t len;
    uint64_t doc = 0;
    char title[4096], url[4096], source[256];
    while (doc < ix.ndocs() && rd.next(line, len)) {
        if (doc % step == 0) {
            DocFields f = split_doc_fields(line, len);
            size_t got = ix.title(static_cast<uint32_t>(doc), title, sizeof title);
            size_t want = f.tlen < sizeof title - 1 ? f.tlen : sizeof title - 1;
            if (got != want || memcmp(title, f.title, want) != 0) {
                r.title_mismatch++;
                r.error("title mismatch");
            }
            got = ix.url(static_cast<uint32_t>(doc), url, sizeof url);
            want = f.ulen < sizeof url - 1 ? f.ulen : sizeof url - 1;
            if (got != want || memcmp(url, f.url, want) != 0) {
                r.url_mismatch++;
                r.error("url mismatch");
            }
            got = ix.source(static_cast<uint32_t>(doc), source, sizeof source);
            want = f.slen < sizeof source - 1 ? f.slen : sizeof source - 1;
            if (got != want || memcmp(source, f.source, want) != 0) {
                r.source_mismatch++;
                r.error("source mismatch");
            }
            StrMap seen;
            struct Em {
                const IndexReader* ix;
                StrMap* seen;
                VerifyReport* r;
                uint32_t doc;
                bool stem;
                void operator()(const char* t, size_t n, size_t) {
                    char term[MAX_TOKEN_BYTES + 16];
                    size_t tl2 = make_term(t, n, stem, term);
                    if (tl2 == 0) return;
                    bool added;
                    seen->get_or_add(term, tl2, &added);
                    if (!added) return;
                    r->terms_checked++;
                    long e = ix->lookup(term, tl2);
                    if (e < 0 || !ix->contains(static_cast<size_t>(e), doc)) {
                        r->missing++;
                        r->error("term/document pair missing in index");
                    }
                }
            } em{&ix, &seen, &r, static_cast<uint32_t>(doc), ix.stemmed()};
            tokenize(f.text, f.xlen, em);
            r.docs_sampled++;
        }
        doc++;
    }
    if (doc < ix.ndocs()) {
        r.error("corpus is shorter than index");
        return false;
    }
    return r.missing == 0 && r.title_mismatch == 0 && r.url_mismatch == 0 && r.source_mismatch == 0;
}

// Число пар (документ, уникальный терм) по корпусу (первые max_docs документов; 0 — все).
inline bool count_pairs(const char* corpus, bool stem, uint64_t max_docs, uint64_t& pairs) {
    LineReader rd(corpus);
    if (!rd.ok()) return false;
    const char* line;
    size_t len;
    uint64_t doc = 0;
    pairs = 0;
    while ((max_docs == 0 || doc < max_docs) && rd.next(line, len)) {
        const char *ti, *tx;
        size_t tl, xl;
        split_doc(line, len, ti, tl, tx, xl);
        StrMap seen;
        struct Em {
            StrMap* seen;
            uint64_t* pairs;
            bool stem;
            void operator()(const char* t, size_t n, size_t) {
                char term[MAX_TOKEN_BYTES + 16];
                size_t tl2 = make_term(t, n, stem, term);
                if (tl2 == 0) return;
                bool added;
                seen->get_or_add(term, tl2, &added);
                if (added) (*pairs)++;
            }
        } em{&seen, &pairs, stem};
        tokenize(tx, xl, em);
        doc++;
    }
    return true;
}

}  // namespace lab
