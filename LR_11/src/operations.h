#pragma once
#include "compressed_index.h"

namespace lab11 {

struct VerifyStats {
    uint64_t checked_terms = 0;
    uint64_t checked_postings = 0;
    uint64_t checked_documents = 0;
};

inline bool verify_document(const OriginalIndexReader& source, const CompressedIndexReader& compressed,
                            uint32_t doc, VerifyStats& stats, const char** reason) {
    char expected[4096], actual[4096];
    size_t a = source.title(doc, expected, sizeof expected);
    size_t b = compressed.title(doc, actual, sizeof actual);
    if (a != b || memcmp(expected, actual, a)) { *reason = "заголовок документа изменился"; return false; }
    a = source.url(doc, expected, sizeof expected);
    b = compressed.url(doc, actual, sizeof actual);
    if (a != b || memcmp(expected, actual, a)) { *reason = "URL документа изменился"; return false; }
    a = source.source(doc, expected, sizeof expected);
    b = compressed.source(doc, actual, sizeof actual);
    if (a != b || memcmp(expected, actual, a)) { *reason = "источник документа изменился"; return false; }
    stats.checked_documents++;
    return true;
}

inline bool verify_one(const OriginalIndexReader& source, const CompressedIndexReader& compressed,
                       size_t ordinal, VerifyStats& stats, const char** reason) {
    Vec<char> term;
    CompressedEntry entry;
    if (!compressed.read_entry(ordinal, term, entry)) { *reason = "не удалось прочитать запись сжатого словаря"; return false; }
    if (term.size() != source.term_len(ordinal) || memcmp(term.data(), source.term(ordinal), term.size())) {
        *reason = "терм после распаковки не совпадает"; return false;
    }
    if (entry.df != source.df(ordinal)) { *reason = "df после распаковки не совпадает"; return false; }
    CompressedEntry found;
    long looked_up = compressed.lookup(term.data(), term.size(), found);
    if (looked_up != static_cast<long>(ordinal) || found.df != entry.df || found.post_off != entry.post_off) {
        *reason = "поиск по сжатому словарю вернул неверную запись"; return false;
    }
    Vec<uint32_t> expected, actual;
    if (!source.read_postings(ordinal, expected) || !compressed.read_postings(entry, actual)) {
        *reason = "не удалось прочитать координатный блок"; return false;
    }
    if (expected.size() != actual.size()) { *reason = "размер списка постингов изменился"; return false; }
    for (size_t i = 0; i < expected.size(); i++) {
        if (expected[i] != actual[i]) { *reason = "docID после распаковки не совпадает"; return false; }
    }
    stats.checked_terms++;
    stats.checked_postings += expected.size();
    return true;
}

inline bool verify_index(const char* source_dir, const char* compressed_dir, uint64_t sample,
                         bool full, VerifyStats& stats, const char** reason) {
    OriginalIndexReader source;
    CompressedIndexReader compressed;
    if (!source.open(source_dir)) { *reason = "не удалось открыть исходный индекс"; return false; }
    if (!compressed.open(compressed_dir)) { *reason = "не удалось открыть сжатый индекс"; return false; }
    if (source.meta().ndocs != compressed.meta().ndocs || source.meta().nterms != compressed.meta().nterms ||
        source.meta().postings != compressed.meta().postings || source.meta().stem != compressed.meta().stem) {
        *reason = "метаданные индексов не совпадают"; return false;
    }
    if (source.meta().ndocs) {
        uint64_t ids[] = {0, source.meta().ndocs / 2, source.meta().ndocs - 1};
        uint64_t previous = static_cast<uint64_t>(-1);
        for (size_t i = 0; i < 3; i++) {
            if (ids[i] == previous) continue;
            if (!verify_document(source, compressed, static_cast<uint32_t>(ids[i]), stats, reason)) return false;
            previous = ids[i];
        }
    }
    uint64_t n = source.meta().nterms;
    if (!n) return true;
    if (full || sample >= n) {
        Vec<char> previous;
        for (uint64_t i = 0; i < n; i++) {
            if (!verify_one(source, compressed, static_cast<size_t>(i), stats, reason)) return false;
            Vec<char> current;
            CompressedEntry entry;
            if (!compressed.read_entry(static_cast<size_t>(i), current, entry)) return false;
            if (i && byte_compare(previous.data(), previous.size(), current.data(), current.size()) >= 0) {
                *reason = "сжатый словарь не отсортирован"; return false;
            }
            previous.swap(current);
        }
        return true;
    }
    if (sample == 0) sample = 1;
    uint64_t last = static_cast<uint64_t>(-1);
    for (uint64_t i = 0; i < sample; i++) {
        uint64_t ordinal = sample == 1 ? 0 : (i * (n - 1)) / (sample - 1);
        if (ordinal == last) continue;
        if (!verify_one(source, compressed, static_cast<size_t>(ordinal), stats, reason)) return false;
        last = ordinal;
    }
    CompressedEntry unused;
    if (compressed.lookup("__терм_которого_нет__", strlen("__терм_которого_нет__"), unused) >= 0) {
        *reason = "найден отсутствующий терм"; return false;
    }
    return true;
}

inline bool print_stats(const char* source_dir, const char* compressed_dir) {
    OriginalIndexReader source;
    CompressedIndexReader compressed;
    if (!source.open(source_dir) || !compressed.open(compressed_dir)) return false;
    char path[PATH_MAX];
    join_path(path, sizeof path, source_dir, "dict.bin"); uint64_t source_dict = file_size(path);
    join_path(path, sizeof path, compressed_dir, "dict.bin"); uint64_t compressed_dict = file_size(path);
    uint64_t source_post = source.post_bytes(), compressed_post = compressed.post_bytes();
    double dict_ratio = source_dict ? static_cast<double>(compressed_dict) / source_dict : 0;
    double post_ratio = source_post ? static_cast<double>(compressed_post) / source_post : 0;
    double total_ratio = source_dict + source_post ? static_cast<double>(compressed_dict + compressed_post) / (source_dict + source_post) : 0;
    double bits = source.meta().postings ? static_cast<double>(compressed_post) * 8.0 / source.meta().postings : 0;
    printf("codec\t%s\n", compressed.meta().codec);
    printf("documents\t%llu\nterms\t%llu\npostings\t%llu\n",
           static_cast<unsigned long long>(source.meta().ndocs),
           static_cast<unsigned long long>(source.meta().nterms),
           static_cast<unsigned long long>(source.meta().postings));
    printf("component\toriginal_bytes\tcompressed_bytes\tratio\tsaving_percent\n");
    printf("dictionary\t%llu\t%llu\t%.6f\t%.3f\n",
           static_cast<unsigned long long>(source_dict), static_cast<unsigned long long>(compressed_dict),
           dict_ratio, (1.0 - dict_ratio) * 100.0);
    printf("postings\t%llu\t%llu\t%.6f\t%.3f\n",
           static_cast<unsigned long long>(source_post), static_cast<unsigned long long>(compressed_post),
           post_ratio, (1.0 - post_ratio) * 100.0);
    printf("core_total\t%llu\t%llu\t%.6f\t%.3f\n",
           static_cast<unsigned long long>(source_dict + source_post),
           static_cast<unsigned long long>(compressed_dict + compressed_post), total_ratio, (1.0 - total_ratio) * 100.0);
    printf("bits_per_posting\t%.6f\n", bits);
    return true;
}

}  // namespace lab11

