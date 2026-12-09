// Метрики качества поиска. Оценки релевантности — целые grade >= 0 (0 — нерелевантно).
//   gain(g)  = 2^g - 1
//   DCG@k    = sum_{i=1..k} gain(g_i) / log2(i + 1)
//   NDCG@k   = DCG@k / IDCG@k, IDCG — DCG идеального порядка всех размеченных документов запроса
//   P@k      = (число документов с grade > 0 среди первых k) / k
//   ERR@k    = sum_i (1/i) * R_i * prod_{j<i} (1 - R_j),  R_i = (2^g_i - 1) / 2^gmax
#pragma once
#include <cmath>
#include "ds.h"

namespace lab {

inline double gain_of(int g) { return g <= 0 ? 0.0 : std::ldexp(1.0, g) - 1.0; }

// g[0..n) — оценки выдачи в порядке ранжирования; неразмеченные документы передаются как 0.
inline double dcg_at(const int* g, size_t n, size_t k) {
    double s = 0;
    for (size_t i = 0; i < n && i < k; i++) s += gain_of(g[i]) / std::log2(static_cast<double>(i) + 2.0);
    return s;
}

inline double precision_at(const int* g, size_t n, size_t k) {
    if (k == 0) return 0;
    size_t rel = 0;
    for (size_t i = 0; i < n && i < k; i++)
        if (g[i] > 0) rel++;
    return static_cast<double>(rel) / static_cast<double>(k);
}

// judged[0..m) — оценки всех размеченных документов запроса (для идеальной выдачи).
inline double ndcg_at(const int* g, size_t n, const int* judged, size_t m, size_t k) {
    Vec<int> ideal;
    ideal.append(judged, m);
    sort(ideal.data(), ideal.size(), [](int a, int b) { return a > b; });
    double idcg = dcg_at(ideal.data(), ideal.size(), k);
    if (idcg <= 0) return 0;
    return dcg_at(g, n, k) / idcg;
}

inline double err_at(const int* g, size_t n, size_t k, int gmax) {
    if (gmax < 1) gmax = 1;
    double denom = std::ldexp(1.0, gmax), p_continue = 1.0, s = 0;
    for (size_t i = 0; i < n && i < k; i++) {
        double r = gain_of(g[i]) / denom;
        s += p_continue * r / static_cast<double>(i + 1);
        p_continue *= (1.0 - r);
    }
    return s;
}

}  // namespace lab
