// Статистика токенизации и данные для закона Ципфа.
#pragma once
#include <time.h>
#include "index.h"

namespace lab {

inline double now_seconds() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

struct CorpusStats {
    uint64_t docs = 0, text_bytes = 0, tokens = 0, token_chars = 0, token_bytes = 0;
    uint64_t vocab_raw = 0, vocab_stem = 0, vocab_lemma = 0;
    uint64_t hapax_raw = 0, hapax_stem = 0, hapax_lemma = 0;
    double read_sec = 0, tokenize_sec = 0, full_sec = 0;
};

// Частотный словарь: терм -> счётчик.
struct TermCounter {
    StrMap map;
    Vec<uint64_t> cnt;
    void add(const char* t, size_t n) {
        bool added;
        uint32_t id = map.get_or_add(t, n, &added);
        if (added) cnt.push(0);
        cnt[id]++;
    }
};

struct RankLess {
    const TermCounter* tc;
    bool operator()(uint32_t a, uint32_t b) const {
        if (tc->cnt[a] != tc->cnt[b]) return tc->cnt[a] > tc->cnt[b];
        return bytes_cmp(tc->map.key(a), tc->map.keylen(a), tc->map.key(b), tc->map.keylen(b)) < 0;
    }
};

// Пишет "ранг<TAB>частота<TAB>терм", отсортировано по убыванию частоты.
inline bool write_rank_file(const TermCounter& tc, const char* path, uint64_t* hapax) {
    Vec<uint32_t> order;
    order.resize(tc.cnt.size());
    for (size_t i = 0; i < order.size(); i++) order[i] = static_cast<uint32_t>(i);
    sort(order.data(), order.size(), RankLess{&tc});
    uint64_t h = 0;
    FILE* f = path ? fopen(path, "wb") : nullptr;
    if (path && !f) return false;
    for (size_t r = 0; r < order.size(); r++) {
        uint32_t id = order[r];
        if (tc.cnt[id] == 1) h++;
        if (f) {
            fprintf(f, "%zu\t%llu\t", r + 1, static_cast<unsigned long long>(tc.cnt[id]));
            fwrite(tc.map.key(id), 1, tc.map.keylen(id), f);
            fputc('\n', f);
        }
    }
    if (f) fclose(f);
    *hapax = h;
    return true;
}

// max_docs == 0 — весь корпус. zipf_prefix может быть nullptr.
inline bool compute_stats(const char* corpus, const Lemmatizer* lemmatizer, uint64_t max_docs,
                          const char* zipf_prefix, CorpusStats& st) {
    if (!lemmatizer || !lemmatizer->loaded()) return false;
    LineReader r(corpus);
    if (!r.ok()) return false;
    TermCounter raw, stem, lem;
    const char* line;
    size_t len;
    struct Count {
        uint64_t tokens = 0, chars = 0, bytes = 0;
        void operator()(const char*, size_t n, size_t c) { tokens++; chars += c; bytes += n; }
    };
    struct Full {
        TermCounter *raw, *stem, *lem;
        const Lemmatizer* lemmatizer;
        void operator()(const char* t, size_t n, size_t) {
            raw->add(t, n);
            char out[MAX_TOKEN_BYTES + 16];
            size_t sl = stem_token(t, n, out);
            stem->add(out, sl);
            size_t ol = lemmatizer->lemmatize(t, n, out);
            lem->add(out, ol);
        }
    };
    for (;;) {
        double t0 = now_seconds();
        bool ok = r.next(line, len);
        st.read_sec += now_seconds() - t0;
        if (!ok || (max_docs && st.docs >= max_docs)) break;
        const char *ti, *tx;
        size_t tl, xl;
        split_doc(line, len, ti, tl, tx, xl);
        st.docs++;
        st.text_bytes += xl;

        Count c;  // чистая токенизация (без хеш-таблиц и стемминга)
        t0 = now_seconds();
        tokenize(tx, xl, c);
        st.tokenize_sec += now_seconds() - t0;
        st.tokens += c.tokens;
        st.token_chars += c.chars;
        st.token_bytes += c.bytes;

        Full fu{&raw, &stem, &lem, lemmatizer};
        t0 = now_seconds();
        tokenize(tx, xl, fu);
        st.full_sec += now_seconds() - t0;
    }
    st.vocab_raw = raw.cnt.size();
    st.vocab_stem = stem.cnt.size();
    st.vocab_lemma = lem.cnt.size();
    char p[1100];
    bool ok1 = true, ok2 = true, ok3 = true;
    if (zipf_prefix) snprintf(p, sizeof p, "%s_raw.tsv", zipf_prefix);
    ok1 = write_rank_file(raw, zipf_prefix ? p : nullptr, &st.hapax_raw);
    if (zipf_prefix) snprintf(p, sizeof p, "%s_stem.tsv", zipf_prefix);
    ok2 = write_rank_file(stem, zipf_prefix ? p : nullptr, &st.hapax_stem);
    if (zipf_prefix) snprintf(p, sizeof p, "%s_lemma.tsv", zipf_prefix);
    ok3 = write_rank_file(lem, zipf_prefix ? p : nullptr, &st.hapax_lemma);
    return ok1 && ok2 && ok3;
}

inline void print_stats(const CorpusStats& s) {
    double kb = static_cast<double>(s.text_bytes) / 1024.0;
    printf("documents\t%llu\n", static_cast<unsigned long long>(s.docs));
    printf("text_kb\t%.1f\n", kb);
    printf("tokens\t%llu\n", static_cast<unsigned long long>(s.tokens));
    printf("avg_token_len_chars\t%.4f\n", s.tokens ? static_cast<double>(s.token_chars) / s.tokens : 0.0);
    printf("avg_token_len_bytes\t%.4f\n", s.tokens ? static_cast<double>(s.token_bytes) / s.tokens : 0.0);
    printf("vocab_raw\t%llu\n", static_cast<unsigned long long>(s.vocab_raw));
    printf("vocab_stem\t%llu\n", static_cast<unsigned long long>(s.vocab_stem));
    printf("vocab_lemma\t%llu\n", static_cast<unsigned long long>(s.vocab_lemma));
    printf("hapax_raw\t%llu\n", static_cast<unsigned long long>(s.hapax_raw));
    printf("hapax_stem\t%llu\n", static_cast<unsigned long long>(s.hapax_stem));
    printf("hapax_lemma\t%llu\n", static_cast<unsigned long long>(s.hapax_lemma));
    printf("read_sec\t%.4f\n", s.read_sec);
    printf("tokenize_sec\t%.4f\n", s.tokenize_sec);
    printf("tokenize_kb_per_sec\t%.1f\n", s.tokenize_sec > 0 ? kb / s.tokenize_sec : 0.0);
    printf("tokenize_sec_per_kb\t%.3e\n", kb > 0 ? s.tokenize_sec / kb : 0.0);
    printf("tokens_per_sec\t%.0f\n", s.tokenize_sec > 0 ? s.tokens / s.tokenize_sec : 0.0);
    printf("full_sec\t%.4f\n", s.full_sec);
    printf("full_kb_per_sec\t%.1f\n", s.full_sec > 0 ? kb / s.full_sec : 0.0);
}

}  // namespace lab
