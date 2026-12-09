// Словарная лемматизация русского языка.
// Формат словаря:
//   magic[8] = "LR4LEM1\0", uint32 count,
//   затем count записей [uint16 form_len][uint16 lemma_len][form][lemma].
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "ds.h"
#include "tokenizer.h"

namespace lab {

class Lemmatizer {
public:
    Lemmatizer() : loaded_(false) {}

    bool open(const char* path) {
        forms_.clear();
        lemma_off_.clear();
        lemma_len_.clear();
        lemmas_.clear();
        loaded_ = false;

        FILE* f = fopen(path, "rb");
        if (!f) return false;
        char magic[8];
        uint32_t count = 0;
        if (fread(magic, 1, sizeof magic, f) != sizeof magic ||
            memcmp(magic, "LR4LEM1\0", sizeof magic) != 0 ||
            fread(&count, 1, sizeof count, f) != sizeof count || count > 10000000u) {
            fclose(f);
            return false;
        }

        char form[MAX_TOKEN_BYTES + 8];
        char lemma[MAX_TOKEN_BYTES + 8];
        for (uint32_t i = 0; i < count; i++) {
            uint16_t fl = 0, ll = 0;
            if (fread(&fl, 1, 2, f) != 2 || fread(&ll, 1, 2, f) != 2 ||
                fl == 0 || ll == 0 || fl > MAX_TOKEN_BYTES || ll > MAX_TOKEN_BYTES ||
                fread(form, 1, fl, f) != fl || fread(lemma, 1, ll, f) != ll) {
                fclose(f);
                forms_.clear(); lemma_off_.clear(); lemma_len_.clear(); lemmas_.clear();
                return false;
            }
            bool added = false;
            uint32_t id = forms_.get_or_add(form, fl, &added);
            if (!added || id != lemma_off_.size()) {
                fclose(f);
                forms_.clear(); lemma_off_.clear(); lemma_len_.clear(); lemmas_.clear();
                return false;
            }
            lemma_off_.push(static_cast<uint64_t>(lemmas_.size()));
            lemma_len_.push(ll);
            lemmas_.append(lemma, ll);
        }
        if (fgetc(f) != EOF) {
            fclose(f);
            forms_.clear(); lemma_off_.clear(); lemma_len_.clear(); lemmas_.clear();
            return false;
        }
        fclose(f);
        loaded_ = true;
        return true;
    }

    bool loaded() const { return loaded_; }
    size_t size() const { return forms_.size(); }

    // Токены уже приведены токенизатором к нижнему регистру и ё -> е.
    // Возвращает длину результата; неизвестный токен копируется без изменений.
    size_t lemmatize(const char* token, size_t n, char* out, bool* found = nullptr) const {
        uint32_t id = loaded_ ? forms_.find(token, n) : StrMap::NONE;
        if (id == StrMap::NONE) {
            memcpy(out, token, n);
            if (found) *found = false;
            return n;
        }
        size_t len = lemma_len_[id];
        memcpy(out, lemmas_.data() + lemma_off_[id], len);
        if (found) *found = true;
        return len;
    }

private:
    bool loaded_;
    StrMap forms_;
    Vec<uint64_t> lemma_off_;
    Vec<uint16_t> lemma_len_;
    Vec<char> lemmas_;
};

}  // namespace lab
