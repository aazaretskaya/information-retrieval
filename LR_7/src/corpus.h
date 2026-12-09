// Чтение корпуса и общие вспомогательные функции.
//
// Формат корпуса (tools/prepare_corpus.py): одна строка = один документ,
// "заголовок<TAB>URL<TAB>источник<TAB>текст", UTF-8.
// Старый формат "заголовок<TAB>текст" также поддерживается.
// Идентификатор документа = номер строки (с нуля).
#pragma once
#include <time.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "ds.h"
#include "stemmer.h"
#include "tokenizer.h"

namespace lab {

inline double now_seconds() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

// Построчное чтение файла; буфер растёт под очень длинные строки.
class LineReader {
public:
    explicit LineReader(const char* path) : f_(fopen(path, "rb")), pos_(0), end_(0), eof_(false) {
        buf_.resize(1 << 20);
    }
    ~LineReader() { if (f_) fclose(f_); }
    bool ok() const { return f_ != nullptr; }
    // Следующая строка без '\n' (и без '\r'); указатель действителен до следующего вызова.
    bool next(const char*& line, size_t& len) {
        if (!f_) return false;
        for (;;) {
            char* nl = static_cast<char*>(memchr(buf_.data() + pos_, '\n', end_ - pos_));
            if (nl) {
                size_t l = static_cast<size_t>(nl - (buf_.data() + pos_));
                line = buf_.data() + pos_;
                len = (l > 0 && line[l - 1] == '\r') ? l - 1 : l;
                pos_ += l + 1;
                return true;
            }
            if (eof_) {
                if (pos_ == end_) return false;
                line = buf_.data() + pos_;
                len = end_ - pos_;
                if (len > 0 && line[len - 1] == '\r') len--;
                pos_ = end_;
                return true;
            }
            if (pos_ > 0) {
                memmove(buf_.data(), buf_.data() + pos_, end_ - pos_);
                end_ -= pos_;
                pos_ = 0;
            }
            if (end_ == buf_.size()) buf_.resize(buf_.size() * 2);
            size_t got = fread(buf_.data() + end_, 1, buf_.size() - end_, f_);
            if (got == 0) eof_ = true;
            end_ += got;
        }
    }

private:
    FILE* f_;
    Vec<char> buf_;
    size_t pos_, end_;
    bool eof_;
};

struct DocFields {
    const char *title, *url, *source, *text;
    size_t tlen, ulen, slen, xlen;
};

// Разделяет новую четырёхколоночную строку. Если найдено меньше трёх TAB,
// строка трактуется как прежний формат "заголовок<TAB>текст".
inline DocFields split_doc_fields(const char* line, size_t len) {
    DocFields f = {line, line, line, line, 0, 0, 0, len};
    const char* t1 = static_cast<const char*>(memchr(line, '\t', len));
    if (!t1) return f;
    const char* end = line + len;
    f.title = line;
    f.tlen = static_cast<size_t>(t1 - line);
    const char* t2 = static_cast<const char*>(memchr(t1 + 1, '\t', static_cast<size_t>(end - t1 - 1)));
    const char* t3 = t2 ? static_cast<const char*>(memchr(t2 + 1, '\t', static_cast<size_t>(end - t2 - 1))) : nullptr;
    if (!t2 || !t3) {
        f.text = t1 + 1;
        f.xlen = static_cast<size_t>(end - f.text);
        return f;
    }
    f.url = t1 + 1;
    f.ulen = static_cast<size_t>(t2 - f.url);
    f.source = t2 + 1;
    f.slen = static_cast<size_t>(t3 - f.source);
    f.text = t3 + 1;
    f.xlen = static_cast<size_t>(end - f.text);
    return f;
}

// Совместимый интерфейс для кода, которому нужны только заголовок и текст.
inline void split_doc(const char* line, size_t len, const char*& title, size_t& tlen,
                      const char*& text, size_t& xlen) {
    DocFields f = split_doc_fields(line, len);
    title = f.title; tlen = f.tlen; text = f.text; xlen = f.xlen;
}

// Нормализация терма — общая для индексации и запросов. out >= MAX_TOKEN_BYTES + 16 байт.
inline size_t make_term(const char* tok, size_t n, bool stem, char* out) {
    if (stem) return stem_token(tok, n, out);
    memcpy(out, tok, n);
    return n;
}

inline void join_path(char* out, size_t cap, const char* dir, const char* name) {
    snprintf(out, cap, "%s/%s", dir, name);
}
inline void write_all(FILE* f, const void* p, size_t n) {
    if (n && fwrite(p, 1, n, f) != n) die("write error (disk full?)");
}
inline void read_all(FILE* f, void* p, size_t n) {
    if (n && fread(p, 1, n, f) != n) die("read error (truncated file?)");
}

}  // namespace lab
