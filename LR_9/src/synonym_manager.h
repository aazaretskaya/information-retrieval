// Словарь синонимов и расширение термов запроса.
//
// Формат файла: одна группа на строку, слова разделены TAB.
// Пустые строки и строки, начинающиеся с '#', пропускаются.
// Каждый элемент должен давать ровно один токен. Все элементы нормализуются
// тем же способом, что индекс и запрос (включая стемминг).
#pragma once
#include "corpus.h"

namespace lab {

struct SynonymLoadError {
    size_t line = 0;
    char message[192] = {0};
};

struct SynonymGroup {
    size_t offset = 0;
    size_t count = 0;
};

struct SynonymTokenCollector {
    char term[MAX_TOKEN_BYTES + 16];
    size_t len = 0;
    size_t count = 0;
    bool stem = false;

    void operator()(const char* token, size_t size, size_t) {
        count++;
        if (count == 1) len = make_term(token, size, stem, term);
    }
};

class SynonymDictionary {
public:
    bool load(const char* path, bool stem, SynonymLoadError& error) {
        clear();
        error = SynonymLoadError();
        LineReader input(path);
        if (!input.ok()) {
            snprintf(error.message, sizeof error.message, "не удалось открыть словарь %s", path);
            return false;
        }

        const char* line = nullptr;
        size_t size = 0, line_number = 0;
        while (input.next(line, size)) {
            line_number++;
            size_t first = 0;
            while (first < size && static_cast<unsigned char>(line[first]) <= 0x20) first++;
            if (first == size || line[first] == '#') continue;

            Vec<uint32_t> ids;
            size_t begin = 0;
            while (begin <= size) {
                size_t end = begin;
                while (end < size && line[end] != '\t') end++;
                size_t a = begin, b = end;
                while (a < b && static_cast<unsigned char>(line[a]) <= 0x20) a++;
                while (b > a && static_cast<unsigned char>(line[b - 1]) <= 0x20) b--;
                if (a == b) {
                    set_error(error, line_number, "пустой элемент в группе синонимов");
                    return false;
                }
                SynonymTokenCollector collector;
                collector.stem = stem;
                tokenize(line + a, b - a, collector);
                if (collector.count != 1 || collector.len == 0) {
                    set_error(error, line_number, "каждый синоним должен состоять ровно из одного токена");
                    return false;
                }
                bool added = false;
                uint32_t id = terms_.get_or_add(collector.term, collector.len, &added);
                if (added) term_groups_.push(StrMap::NONE);
                bool duplicate_here = false;
                for (size_t i = 0; i < ids.size(); i++) if (ids[i] == id) duplicate_here = true;
                if (!duplicate_here) ids.push(id);
                if (end == size) break;
                begin = end + 1;
            }

            if (ids.size() < 2) {
                set_error(error, line_number, "в группе должно быть не менее двух разных синонимов");
                return false;
            }
            for (size_t i = 0; i < ids.size(); i++) {
                if (term_groups_[ids[i]] != StrMap::NONE) {
                    set_error(error, line_number, "терм уже указан в другой группе");
                    return false;
                }
            }
            SynonymGroup group;
            group.offset = members_.size();
            group.count = ids.size();
            uint32_t group_id = static_cast<uint32_t>(groups_.size());
            for (size_t i = 0; i < ids.size(); i++) {
                members_.push(ids[i]);
                term_groups_[ids[i]] = group_id;
            }
            groups_.push(group);
        }
        return true;
    }

    void clear() {
        terms_.clear();
        term_groups_.clear();
        members_.clear();
        groups_.clear();
    }

    size_t term_count() const { return terms_.size(); }
    size_t group_count() const { return groups_.size(); }

    // Возвращает false, если терм отсутствует в словаре.
    bool group_for(const char* term, size_t size, const SynonymGroup*& group) const {
        uint32_t id = terms_.find(term, size);
        if (id == StrMap::NONE) return false;
        uint32_t group_id = term_groups_[id];
        if (group_id == StrMap::NONE || group_id >= groups_.size()) return false;
        group = &groups_[group_id];
        return true;
    }

    const char* member_term(const SynonymGroup& group, size_t index) const {
        return terms_.key(members_[group.offset + index]);
    }
    size_t member_length(const SynonymGroup& group, size_t index) const {
        return terms_.keylen(members_[group.offset + index]);
    }

private:
    static void set_error(SynonymLoadError& error, size_t line, const char* message) {
        error.line = line;
        snprintf(error.message, sizeof error.message, "%s", message);
    }

    StrMap terms_;
    Vec<uint32_t> term_groups_;
    Vec<uint32_t> members_;
    Vec<SynonymGroup> groups_;
};

inline void trace_append(Vec<char>* trace, const char* text, size_t size) {
    if (trace) trace->append(text, size);
}

inline void trace_append_cstr(Vec<char>* trace, const char* text) {
    trace_append(trace, text, strlen(text));
}

}  // namespace lab
