// Разбор цитатных/координатных запросов и позиционное пересечение.
#pragma once

#include <cmath>

#include "index_reader.h"

namespace lab {

enum QueryKind { QUERY_PHRASE = 0, QUERY_NEAR = 1 };
enum QueryErrorCode {
    QUERY_OK = 0,
    QUERY_EMPTY,
    QUERY_UNCLOSED_QUOTE,
    QUERY_BAD_SUFFIX,
    QUERY_BAD_NEAR,
    QUERY_TOO_SHORT
};

struct QueryError {
    QueryErrorCode code = QUERY_OK;
    size_t position = 0;
    const char* message = "";
};

struct ParsedQuery {
    QueryKind kind = QUERY_PHRASE;
    uint32_t distance = 1;  // phrase: максимальный шаг; near: максимальное расстояние
    Vec<char> pool;
    Vec<uint32_t> offsets;
    Vec<uint16_t> lengths;

    size_t size() const { return offsets.size(); }
    const char* term(size_t index) const { return pool.data() + offsets[index]; }
    size_t term_length(size_t index) const { return lengths[index]; }

    void add(const char* value, size_t length) {
        offsets.push(static_cast<uint32_t>(pool.size()));
        lengths.push(static_cast<uint16_t>(length));
        pool.append(value, length);
    }
};

inline bool ascii_equal_ci(char left, char right) {
    if (left >= 'A' && left <= 'Z') left = static_cast<char>(left + ('a' - 'A'));
    if (right >= 'A' && right <= 'Z') right = static_cast<char>(right + ('a' - 'A'));
    return left == right;
}

inline bool is_space_byte(char value) {
    return value == ' ' || value == '\t' || value == '\r' || value == '\n';
}

inline void trim_range(const char* text, size_t& begin, size_t& end) {
    while (begin < end && is_space_byte(text[begin])) begin++;
    while (end > begin && is_space_byte(text[end - 1])) end--;
}

inline bool parse_uint32(const char* text, size_t begin, size_t end, uint32_t& value) {
    if (begin == end) return false;
    uint64_t result = 0;
    for (size_t i = begin; i < end; i++) {
        if (text[i] < '0' || text[i] > '9') return false;
        result = result * 10 + static_cast<unsigned>(text[i] - '0');
        if (result > 0xffffffffULL) return false;
    }
    value = static_cast<uint32_t>(result);
    return true;
}

inline bool find_near(const char* text, size_t begin, size_t end,
                      size_t& operator_begin, size_t& operator_end, uint32_t& distance) {
    for (size_t i = begin; i < end; i++) {
        if (i > begin && !is_space_byte(text[i - 1])) continue;
        size_t digits = i;
        if (i + 5 <= end && ascii_equal_ci(text[i], 'n') && ascii_equal_ci(text[i + 1], 'e') &&
            ascii_equal_ci(text[i + 2], 'a') && ascii_equal_ci(text[i + 3], 'r') && text[i + 4] == '/') {
            digits = i + 5;
        } else if (text[i] == '/') {
            digits = i + 1;
        } else {
            continue;
        }
        size_t after = digits;
        while (after < end && text[after] >= '0' && text[after] <= '9') after++;
        if (after == digits || (after < end && !is_space_byte(text[after]))) continue;
        uint32_t parsed = 0;
        if (!parse_uint32(text, digits, after, parsed) || parsed == 0) continue;
        operator_begin = i;
        operator_end = after;
        distance = parsed;
        return true;
    }
    return false;
}

inline bool has_near_marker(const char* text, size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
        if (i > begin && !is_space_byte(text[i - 1])) continue;
        if (text[i] == '/') return true;
        if (i + 5 <= end && ascii_equal_ci(text[i], 'n') && ascii_equal_ci(text[i + 1], 'e') &&
            ascii_equal_ci(text[i + 2], 'a') && ascii_equal_ci(text[i + 3], 'r') && text[i + 4] == '/')
            return true;
    }
    return false;
}

inline size_t tokenize_query_part(const char* text, size_t length, bool stem, ParsedQuery& query) {
    size_t count = 0;
    struct Emitter {
        bool stem;
        ParsedQuery* query;
        size_t* count;
        void operator()(const char* token, size_t length, size_t) {
            char normalized[MAX_TOKEN_BYTES + 16];
            size_t normalized_length = make_term(token, length, stem, normalized);
            if (!normalized_length) return;
            query->add(normalized, normalized_length);
            (*count)++;
        }
    } emitter{stem, &query, &count};
    tokenize(text, length, emitter);
    return count;
}

inline bool parse_query(const char* text, size_t length, bool stem,
                        ParsedQuery& query, QueryError& error) {
    size_t begin = 0, end = length;
    trim_range(text, begin, end);
    if (begin == end) {
        error = {QUERY_EMPTY, begin, "пустой запрос"};
        return false;
    }

    if (text[begin] == '"') {
        size_t close = begin + 1;
        while (close < end && text[close] != '"') close++;
        if (close == end) {
            error = {QUERY_UNCLOSED_QUOTE, begin, "нет закрывающей кавычки"};
            return false;
        }
        size_t suffix_begin = close + 1, suffix_end = end;
        trim_range(text, suffix_begin, suffix_end);
        uint32_t slop = 0;
        if (suffix_begin < suffix_end) {
            if (text[suffix_begin] != '~' ||
                !parse_uint32(text, suffix_begin + 1, suffix_end, slop) || slop == 0xffffffffU) {
                error = {QUERY_BAD_SUFFIX, suffix_begin, "после цитаты допустим только суффикс ~N"};
                return false;
            }
        }
        query.kind = QUERY_PHRASE;
        query.distance = slop + 1;
        tokenize_query_part(text + begin + 1, close - begin - 1, stem, query);
    } else {
        size_t operator_begin = 0, operator_end = 0;
        uint32_t distance = 0;
        if (find_near(text, begin, end, operator_begin, operator_end, distance)) {
            size_t left_begin = begin, left_end = operator_begin;
            size_t right_begin = operator_end, right_end = end;
            trim_range(text, left_begin, left_end);
            trim_range(text, right_begin, right_end);
            query.kind = QUERY_NEAR;
            query.distance = distance;
            size_t left_count = tokenize_query_part(text + left_begin, left_end - left_begin, stem, query);
            size_t right_count = tokenize_query_part(text + right_begin, right_end - right_begin, stem, query);
            if (left_count != 1 || right_count != 1) {
                error = {QUERY_BAD_NEAR, operator_begin,
                         "NEAR/N должен соединять ровно два отдельных терма"};
                return false;
            }
        } else if (has_near_marker(text, begin, end)) {
            error = {QUERY_BAD_NEAR, begin, "расстояние NEAR/N должно быть положительным целым числом"};
            return false;
        } else {
            query.kind = QUERY_PHRASE;
            query.distance = 1;
            tokenize_query_part(text + begin, end - begin, stem, query);
        }
    }

    if (query.size() < 2) {
        error = {QUERY_TOO_SHORT, begin, "цитатный запрос должен содержать не менее двух термов"};
        return false;
    }
    return true;
}

struct SearchStats {
    uint64_t dictionary_lookups = 0;
    uint64_t lists_read = 0;
    uint64_t compressed_bytes_read = 0;
    uint64_t candidate_docs = 0;
    uint64_t position_comparisons = 0;
};

struct SearchMatch {
    uint32_t doc = 0;
    uint32_t first_position = 0;
    uint32_t span = 0;
    uint32_t occurrences = 0;
    double score = 0.0;
};

inline long find_doc(const PositionalList& list, uint32_t doc) {
    long left = 0, right = static_cast<long>(list.docs.size()) - 1;
    while (left <= right) {
        long middle = (left + right) / 2;
        uint32_t value = list.docs[static_cast<size_t>(middle)];
        if (value == doc) return middle;
        if (value < doc) left = middle + 1;
        else right = middle - 1;
    }
    return -1;
}

inline size_t lower_bound_position(const uint32_t* positions, size_t count, uint32_t value,
                                   SearchStats& stats) {
    size_t left = 0, right = count;
    while (left < right) {
        size_t middle = (left + right) / 2;
        stats.position_comparisons++;
        if (positions[middle] < value) left = middle + 1;
        else right = middle;
    }
    return left;
}

inline bool ordered_match(PositionalList* lists, const long* doc_indexes, size_t term_count,
                          uint32_t maximum_step, SearchMatch& match, SearchStats& stats) {
    uint64_t first_begin = lists[0].offsets[static_cast<size_t>(doc_indexes[0])];
    uint64_t first_end = lists[0].offsets[static_cast<size_t>(doc_indexes[0]) + 1];
    uint32_t occurrences = 0, best_span = 0xffffffffU, best_start = 0;
    for (uint64_t first_index = first_begin; first_index < first_end; first_index++) {
        uint32_t start = lists[0].positions[static_cast<size_t>(first_index)];
        uint32_t previous = start;
        bool found = true;
        for (size_t term = 1; term < term_count; term++) {
            size_t doc_index = static_cast<size_t>(doc_indexes[term]);
            uint64_t begin = lists[term].offsets[doc_index];
            uint64_t end = lists[term].offsets[doc_index + 1];
            const uint32_t* positions = lists[term].positions.data() + begin;
            size_t count = static_cast<size_t>(end - begin);
            size_t selected = lower_bound_position(positions, count, previous + 1, stats);
            if (selected == count || static_cast<uint64_t>(positions[selected]) >
                                     static_cast<uint64_t>(previous) + maximum_step) {
                found = false;
                break;
            }
            previous = positions[selected];
        }
        if (found) {
            uint32_t span = previous - start;
            if (span < best_span) { best_span = span; best_start = start; }
            occurrences++;
        }
    }
    if (!occurrences) return false;
    match.first_position = best_start;
    match.span = best_span;
    match.occurrences = occurrences;
    uint32_t ideal = static_cast<uint32_t>(term_count - 1);
    match.score = static_cast<double>(occurrences) + 1.0 / (1.0 + best_span - ideal);
    return true;
}

inline bool near_match(PositionalList* lists, const long* doc_indexes, uint32_t distance,
                       SearchMatch& match, SearchStats& stats) {
    uint64_t left_begin = lists[0].offsets[static_cast<size_t>(doc_indexes[0])];
    uint64_t left_end = lists[0].offsets[static_cast<size_t>(doc_indexes[0]) + 1];
    uint64_t right_begin = lists[1].offsets[static_cast<size_t>(doc_indexes[1])];
    uint64_t right_end = lists[1].offsets[static_cast<size_t>(doc_indexes[1]) + 1];
    const uint32_t* right = lists[1].positions.data() + right_begin;
    size_t right_count = static_cast<size_t>(right_end - right_begin);
    uint32_t occurrences = 0, best_span = 0xffffffffU, best_start = 0;
    for (uint64_t i = left_begin; i < left_end; i++) {
        uint32_t left = lists[0].positions[static_cast<size_t>(i)];
        uint32_t minimum = left > distance ? left - distance : 0;
        size_t j = lower_bound_position(right, right_count, minimum, stats);
        while (j < right_count && static_cast<uint64_t>(right[j]) <=
                                  static_cast<uint64_t>(left) + distance) {
            stats.position_comparisons++;
            uint32_t span = left > right[j] ? left - right[j] : right[j] - left;
            if (span != 0) {
                if (span < best_span) {
                    best_span = span;
                    best_start = left < right[j] ? left : right[j];
                }
                occurrences++;
            }
            j++;
        }
    }
    if (!occurrences) return false;
    match.first_position = best_start;
    match.span = best_span;
    match.occurrences = occurrences;
    match.score = 1.0 / best_span + std::log(1.0 + occurrences);
    return true;
}

inline bool phrase_search(const PositionalIndexReader& index, const char* text, size_t length,
                          Vec<SearchMatch>& matches, QueryError& error, SearchStats& stats,
                          bool ignore_positions = false) {
    ParsedQuery query;
    if (!parse_query(text, length, index.stemmed(), query, error)) return false;
    size_t term_count = query.size();
    PositionalList* lists = new PositionalList[term_count];
    long* dictionary_entries = new long[term_count];
    bool missing = false;
    for (size_t i = 0; i < term_count; i++) {
        stats.dictionary_lookups++;
        long entry = index.lookup(query.term(i), query.term_length(i));
        dictionary_entries[i] = entry;
        if (entry < 0) { missing = true; break; }
        if (!index.read_postings(static_cast<size_t>(entry), lists[i])) {
            delete[] dictionary_entries;
            delete[] lists;
            error = {QUERY_BAD_SUFFIX, 0, "ошибка чтения координатного блока"};
            return false;
        }
        stats.lists_read++;
        stats.compressed_bytes_read += index.posting_block_bytes(static_cast<size_t>(entry));
    }
    if (missing) {
        delete[] dictionary_entries;
        delete[] lists;
        return true;
    }

    size_t anchor = 0;
    for (size_t i = 1; i < term_count; i++)
        if (lists[i].docs.size() < lists[anchor].docs.size()) anchor = i;
    long* doc_indexes = new long[term_count];
    for (size_t i = 0; i < lists[anchor].docs.size(); i++) {
        uint32_t doc = lists[anchor].docs[i];
        bool candidate = true;
        for (size_t term = 0; term < term_count; term++) {
            doc_indexes[term] = term == anchor ? static_cast<long>(i) : find_doc(lists[term], doc);
            if (doc_indexes[term] < 0) { candidate = false; break; }
        }
        if (!candidate) continue;
        stats.candidate_docs++;
        SearchMatch match;
        match.doc = doc;
        bool found = ignore_positions || (query.kind == QUERY_NEAR
            ? near_match(lists, doc_indexes, query.distance, match, stats)
            : ordered_match(lists, doc_indexes, term_count, query.distance, match, stats));
        if (found) matches.push(match);
    }

    sort(matches.data(), matches.size(), [](const SearchMatch& left, const SearchMatch& right) {
        if (left.score != right.score) return left.score > right.score;
        if (left.span != right.span) return left.span < right.span;
        return left.doc < right.doc;
    });
    delete[] doc_indexes;
    delete[] dictionary_entries;
    delete[] lists;
    return true;
}

}  // namespace lab
