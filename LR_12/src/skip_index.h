// Skip-указатели для отсортированных списков docID.
//
// Формат sidecar-файлов:
//   skips.off — по одной записи SkipMetaDisk на каждый терм словаря;
//   skips.bin — последовательность записей SkipLinkDisk.
//
// Основной индекс ЛР №7 не изменяется, поэтому указатели можно добавить к уже
// построенному индексу командой `lr12 augment --index DIR`.
#pragma once
#include <cstdint>
#include "ds.h"

namespace lab {

struct SkipLink {
    uint32_t from_index = 0;
    uint32_t to_index = 0;
    uint32_t target_doc = 0;
};

struct SkipMeta {
    uint64_t offset = 0;
    uint32_t count = 0;
    uint32_t step = 0;
};

static_assert(sizeof(SkipLink) == 12, "unexpected SkipLink layout");
static_assert(sizeof(SkipMeta) == 16, "unexpected SkipMeta layout");

inline uint32_t integer_sqrt(uint32_t value) {
    if (value < 2) return value;
    uint32_t x = value;
    uint32_t y = (x + 1) / 2;
    while (y < x) {
        x = y;
        y = (x + value / x) / 2;
    }
    return x;
}

inline uint32_t skip_step_for(size_t postings) {
    if (postings < 4 || postings > 0xFFFFFFFFULL) return 0;
    uint32_t step = integer_sqrt(static_cast<uint32_t>(postings));
    return step >= 2 ? step : 0;
}

inline void make_skips(const Vec<uint32_t>& docs, Vec<SkipLink>& skips, uint32_t& step) {
    skips.clear();
    step = skip_step_for(docs.size());
    if (!step) return;
    for (uint32_t from = 0; static_cast<size_t>(from) + step < docs.size(); from += step) {
        uint32_t to = from + step;
        skips.push(SkipLink{from, to, docs[to]});
    }
}

struct PostingList {
    Vec<uint32_t> docs;
    Vec<SkipLink> skips;
    uint32_t skip_step = 0;

    void clear() {
        docs.clear();
        skips.clear();
        skip_step = 0;
    }
    void swap(PostingList& other) {
        docs.swap(other.docs);
        skips.swap(other.skips);
        uint32_t value = skip_step;
        skip_step = other.skip_step;
        other.skip_step = value;
    }
    void rebuild_skips() { make_skips(docs, skips, skip_step); }
};

inline bool skip_from(const PostingList& list, size_t index, SkipLink& link) {
    if (!list.skip_step || index % list.skip_step != 0) return false;
    size_t slot = index / list.skip_step;
    if (slot >= list.skips.size() || list.skips[slot].from_index != index) return false;
    link = list.skips[slot];
    return true;
}

}  // namespace lab
