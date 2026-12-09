// Оценка качества поиска по размеченным запросам.
//   queries.tsv: qid<TAB>текст запроса
//   qrels.tsv:   qid<TAB>docid<TAB>grade   (дополнительные столбцы игнорируются)
#pragma once
#include "metrics.h"
#include "search.h"

namespace lab {

struct Qrel { uint32_t q, doc; int grade; };

struct QuerySet {
    StrMap ids;
    Vec<uint64_t> toff;
    Vec<uint32_t> tlen;
    Vec<char> texts;
    Vec<Qrel> rels;
    int gmax = 1;

    size_t size() const { return ids.size(); }
    const char* text(size_t i) const { return texts.data() + toff[i]; }
    size_t text_len(size_t i) const { return tlen[i]; }

    bool load_queries(const char* path) {
        LineReader r(path);
        if (!r.ok()) return false;
        const char* line;
        size_t len;
        while (r.next(line, len)) {
            const char* tab = static_cast<const char*>(memchr(line, '\t', len));
            if (!tab || tab == line) continue;
            bool added;
            ids.get_or_add(line, static_cast<size_t>(tab - line), &added);
            if (!added) continue;
            size_t tl = len - static_cast<size_t>(tab - line) - 1;
            toff.push(texts.size());
            tlen.push(static_cast<uint32_t>(tl));
            texts.append(tab + 1, tl);
        }
        return true;
    }

    // Возвращает число проигнорированных строк (неизвестный qid / некорректный формат).
    bool load_qrels(const char* path, size_t* skipped) {
        LineReader r(path);
        if (!r.ok()) return false;
        const char* line;
        size_t len;
        *skipped = 0;
        while (r.next(line, len)) {
            if (len == 0 || line[0] == '#') continue;
            const char* f[3];
            size_t fl[3];
            size_t nf = 0, start = 0;
            for (size_t i = 0; i <= len && nf < 3; i++) {
                if (i == len || line[i] == '\t') { f[nf] = line + start; fl[nf] = i - start; nf++; start = i + 1; }
            }
            if (nf < 3 || fl[1] == 0 || fl[2] == 0) { (*skipped)++; continue; }
            uint32_t q = ids.find(f[0], fl[0]);
            if (q == StrMap::NONE) { (*skipped)++; continue; }
            char num[32];
            size_t l1 = fl[1] < 31 ? fl[1] : 31, l2 = fl[2] < 31 ? fl[2] : 31;
            memcpy(num, f[1], l1); num[l1] = 0;
            long doc = atol(num);
            memcpy(num, f[2], l2); num[l2] = 0;
            int g = atoi(num);
            if (doc < 0 || g < 0) { (*skipped)++; continue; }
            Qrel qr = {q, static_cast<uint32_t>(doc), g};
            rels.push(qr);
            if (g > gmax) gmax = g;
        }
        return true;
    }

    int grade(uint32_t q, uint32_t doc) const {
        for (size_t i = 0; i < rels.size(); i++)
            if (rels[i].q == q && rels[i].doc == doc) return rels[i].grade;
        return 0;
    }
    // Оценки всех размеченных документов запроса.
    void judged(uint32_t q, Vec<int>& out) const {
        out.clear();
        for (size_t i = 0; i < rels.size(); i++)
            if (rels[i].q == q) out.push(rels[i].grade);
    }
};

struct QueryMetrics { double p, dcg, ndcg, err; };

inline QueryMetrics eval_query(Engine& e, const QuerySet& qs, uint32_t q, Mode m, size_t k) {
    Vec<Hit> hits;
    hits.resize(k);
    size_t cnt = e.search(qs.text(q), qs.text_len(q), m, k, hits.data());
    Vec<int> g, judged;
    for (size_t i = 0; i < cnt; i++) g.push(qs.grade(q, hits[i].doc));
    qs.judged(q, judged);
    QueryMetrics r;
    r.p = precision_at(g.data(), g.size(), k);
    r.dcg = dcg_at(g.data(), g.size(), k);
    r.ndcg = ndcg_at(g.data(), g.size(), judged.data(), judged.size(), k);
    r.err = err_at(g.data(), g.size(), k, qs.gmax);
    return r;
}

inline bool has_judgments(const QuerySet& qs, uint32_t q) {
    for (size_t i = 0; i < qs.rels.size(); i++)
        if (qs.rels[i].q == q && qs.rels[i].grade > 0) return true;
    return false;
}

// Печатает таблицы: по запросам, сводную и список запросов, где режим стал хуже raw.
inline void run_eval(Engine& e, const QuerySet& qs, size_t k) {
    const Mode modes[3] = {MODE_RAW, MODE_STEM, MODE_MIXED};
    Vec<uint32_t> used;
    for (size_t q = 0; q < qs.size(); q++)
        if (has_judgments(qs, static_cast<uint32_t>(q))) used.push(static_cast<uint32_t>(q));
    size_t nq = used.size();
    Vec<QueryMetrics> res;
    res.resize(3 * nq);
    printf("# per-query (K=%zu, gain=2^g-1, unjudged=0)\n", k);
    printf("qid\tmode\tP\tDCG\tNDCG\tERR\n");
    for (int mi = 0; mi < 3; mi++) {
        if (!e.has(modes[mi])) continue;
        for (size_t i = 0; i < nq; i++) {
            QueryMetrics r = eval_query(e, qs, used[i], modes[mi], k);
            res[mi * nq + i] = r;
            printf("%.*s\t%s\t%.4f\t%.4f\t%.4f\t%.4f\n", static_cast<int>(qs.ids.keylen(used[i])),
                   qs.ids.key(used[i]), mode_name(modes[mi]), r.p, r.dcg, r.ndcg, r.err);
        }
    }
    printf("\n# summary (mean over %zu judged queries)\n", nq);
    printf("mode\tqueries\tP@%zu\tDCG@%zu\tNDCG@%zu\tERR@%zu\n", k, k, k, k);
    for (int mi = 0; mi < 3; mi++) {
        if (!e.has(modes[mi]) || nq == 0) continue;
        double p = 0, d = 0, n = 0, er = 0;
        for (size_t i = 0; i < nq; i++) {
            const QueryMetrics& r = res[mi * nq + i];
            p += r.p; d += r.dcg; n += r.ndcg; er += r.err;
        }
        double inv = 1.0 / static_cast<double>(nq);
        printf("%s\t%zu\t%.4f\t%.4f\t%.4f\t%.4f\n", mode_name(modes[mi]), nq, p * inv, d * inv, n * inv, er * inv);
    }
    if (e.has(MODE_RAW)) {
        for (int mi = 1; mi < 3; mi++) {
            if (!e.has(modes[mi])) continue;
            printf("\n# queries where %s is worse than raw (by NDCG@%zu)\n", mode_name(modes[mi]), k);
            printf("qid\traw\t%s\tquery\n", mode_name(modes[mi]));
            for (size_t i = 0; i < nq; i++) {
                double a = res[i].ndcg, b = res[mi * nq + i].ndcg;
                if (b < a - 1e-9)
                    printf("%.*s\t%.4f\t%.4f\t%.*s\n", static_cast<int>(qs.ids.keylen(used[i])),
                           qs.ids.key(used[i]), a, b, static_cast<int>(qs.text_len(used[i])), qs.text(used[i]));
            }
        }
    }
}

// Формирует пул для ручной разметки: объединение top-depth всех режимов.
// Формат строки: qid<TAB>docid<TAB>0<TAB>заголовок  — grade (3-й столбец) нужно проставить вручную.
inline void run_pool(Engine& e, const QuerySet& qs, size_t depth) {
    const Mode modes[3] = {MODE_RAW, MODE_STEM, MODE_MIXED};
    Vec<Hit> hits;
    hits.resize(depth);
    char title[1024];
    for (size_t q = 0; q < qs.size(); q++) {
        Vec<uint32_t> seen;
        for (int mi = 0; mi < 3; mi++) {
            if (!e.has(modes[mi])) continue;
            size_t cnt = e.search(qs.text(q), qs.text_len(q), modes[mi], depth, hits.data());
            for (size_t i = 0; i < cnt; i++) {
                bool dup = false;
                for (size_t j = 0; j < seen.size(); j++)
                    if (seen[j] == hits[i].doc) { dup = true; break; }
                if (dup) continue;
                seen.push(hits[i].doc);
                e.title(hits[i].doc, title, sizeof title);
                printf("%.*s\t%u\t0\t%s\n", static_cast<int>(qs.ids.keylen(q)), qs.ids.key(q),
                       hits[i].doc, title);
            }
        }
    }
}

}  // namespace lab
