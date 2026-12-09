// Построение и проверка sidecar-файлов со skip-указателями.
#pragma once
#include <cerrno>
#include "index_reader.h"

namespace lab {

struct AugmentStats {
    uint64_t terms = 0;
    uint64_t postings = 0;
    uint64_t links = 0;
    uint64_t lists_with_skips = 0;
    uint64_t skip_bytes = 0;
    double seconds = 0.0;
};

inline bool augment_index(const char* dir, AugmentStats& stats) {
    IndexReader index;
    if (!index.open(dir)) return false;

    char meta_tmp[1100], data_tmp[1100], meta_final[1100], data_final[1100];
    join_path(meta_tmp, sizeof meta_tmp, dir, "skips.off.tmp");
    join_path(data_tmp, sizeof data_tmp, dir, "skips.bin.tmp");
    join_path(meta_final, sizeof meta_final, dir, "skips.off");
    join_path(data_final, sizeof data_final, dir, "skips.bin");
    FILE* meta = fopen(meta_tmp, "wb");
    FILE* data = fopen(data_tmp, "wb");
    if (!meta || !data) {
        if (meta) fclose(meta);
        if (data) fclose(data);
        remove(meta_tmp);
        remove(data_tmp);
        return false;
    }
    static char meta_buffer[1 << 16], data_buffer[1 << 20];
    setvbuf(meta, meta_buffer, _IOFBF, sizeof meta_buffer);
    setvbuf(data, data_buffer, _IOFBF, sizeof data_buffer);

    double started = now_seconds();
    Vec<uint32_t> docs;
    Vec<SkipLink> links;
    uint64_t offset = 0;
    bool ok = true;
    for (size_t entry = 0; entry < index.nterms(); entry++) {
        if (!index.read_postings(entry, docs)) { ok = false; break; }
        uint32_t step = 0;
        make_skips(docs, links, step);
        SkipMeta record{offset, static_cast<uint32_t>(links.size()), step};
        if (fwrite(&record, sizeof record, 1, meta) != 1 ||
            (links.size() && fwrite(links.data(), sizeof(SkipLink), links.size(), data) != links.size())) {
            ok = false;
            break;
        }
        stats.terms++;
        stats.postings += docs.size();
        stats.links += links.size();
        if (!links.empty()) stats.lists_with_skips++;
        offset += links.size() * sizeof(SkipLink);
    }
    if (fclose(meta) != 0 || fclose(data) != 0) ok = false;
    if (ok) {
        // Сначала данные, затем таблица смещений: неполная пара не считается валидной.
        if (rename(data_tmp, data_final) != 0 || rename(meta_tmp, meta_final) != 0) ok = false;
    }
    if (!ok) {
        remove(meta_tmp);
        remove(data_tmp);
        return false;
    }
    stats.skip_bytes = offset + index.nterms() * sizeof(SkipMeta);
    stats.seconds = now_seconds() - started;
    return true;
}

inline bool verify_skip_index(const IndexReader& index, char* message, size_t cap) {
    if (!index.has_skips()) {
        snprintf(message, cap, "skip-файлы отсутствуют");
        return false;
    }
    PostingList list;
    for (size_t entry = 0; entry < index.nterms(); entry++) {
        if (!index.read_posting_list(entry, list, true)) {
            snprintf(message, cap, "не удалось прочитать терм %zu", entry);
            return false;
        }
        uint32_t expected_step = skip_step_for(list.docs.size());
        if (list.skip_step != expected_step) {
            snprintf(message, cap, "неверный шаг у терма %zu", entry);
            return false;
        }
        size_t expected_count = expected_step ? (list.docs.size() - 1) / expected_step : 0;
        if (list.skips.size() != expected_count) {
            snprintf(message, cap, "неверное число указателей у терма %zu", entry);
            return false;
        }
        for (size_t i = 0; i < list.skips.size(); i++) {
            const SkipLink& link = list.skips[i];
            uint32_t from = static_cast<uint32_t>(i) * expected_step;
            uint32_t to = from + expected_step;
            if (link.from_index != from || link.to_index != to ||
                to >= list.docs.size() || link.target_doc != list.docs[to]) {
                snprintf(message, cap, "повреждён указатель %zu у терма %zu", i, entry);
                return false;
            }
        }
    }
    snprintf(message, cap, "OK: термов=%llu, указателей=%llu",
             static_cast<unsigned long long>(index.nterms()),
             static_cast<unsigned long long>(index.skip_links()));
    return true;
}

}  // namespace lab
