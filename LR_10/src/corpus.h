// Потоковое чтение корпуса и общие функции ЛР №10.
// Формат корпуса: одна строка =
// "заголовок<TAB>URL<TAB>источник<TAB>текст", UTF-8.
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
    timespec value;
    clock_gettime(CLOCK_MONOTONIC, &value);
    return static_cast<double>(value.tv_sec) + static_cast<double>(value.tv_nsec) * 1e-9;
}

class LineReader {
public:
    explicit LineReader(const char* path) : file_(fopen(path, "rb")), begin_(0), end_(0), eof_(false) {
        buffer_.resize(1 << 20);
    }
    ~LineReader() { if (file_) fclose(file_); }
    bool ok() const { return file_ != nullptr; }

    bool next(const char*& line, size_t& length) {
        if (!file_) return false;
        for (;;) {
            char* newline = static_cast<char*>(memchr(buffer_.data() + begin_, '\n', end_ - begin_));
            if (newline) {
                size_t raw = static_cast<size_t>(newline - (buffer_.data() + begin_));
                line = buffer_.data() + begin_;
                length = raw > 0 && line[raw - 1] == '\r' ? raw - 1 : raw;
                begin_ += raw + 1;
                return true;
            }
            if (eof_) {
                if (begin_ == end_) return false;
                line = buffer_.data() + begin_;
                length = end_ - begin_;
                if (length && line[length - 1] == '\r') length--;
                begin_ = end_;
                return true;
            }
            if (begin_) {
                memmove(buffer_.data(), buffer_.data() + begin_, end_ - begin_);
                end_ -= begin_;
                begin_ = 0;
            }
            if (end_ == buffer_.size()) buffer_.resize(buffer_.size() * 2);
            size_t count = fread(buffer_.data() + end_, 1, buffer_.size() - end_, file_);
            if (!count) eof_ = true;
            end_ += count;
        }
    }

private:
    FILE* file_;
    Vec<char> buffer_;
    size_t begin_, end_;
    bool eof_;
};

struct DocumentFields {
    const char* title;
    size_t title_length;
    const char* url;
    size_t url_length;
    const char* source;
    size_t source_length;
    const char* text;
    size_t text_length;
};

inline bool split_doc(const char* line, size_t length, DocumentFields& fields) {
    const char* end = line + length;
    const char* first = static_cast<const char*>(memchr(line, '\t', length));
    if (!first) return false;
    const char* second = static_cast<const char*>(
        memchr(first + 1, '\t', static_cast<size_t>(end - first - 1)));
    if (!second) return false;
    const char* third = static_cast<const char*>(
        memchr(second + 1, '\t', static_cast<size_t>(end - second - 1)));
    if (!third) return false;
    fields.title = line;
    fields.title_length = static_cast<size_t>(first - line);
    fields.url = first + 1;
    fields.url_length = static_cast<size_t>(second - first - 1);
    fields.source = second + 1;
    fields.source_length = static_cast<size_t>(third - second - 1);
    fields.text = third + 1;
    fields.text_length = static_cast<size_t>(end - third - 1);
    return true;
}

inline size_t make_term(const char* token, size_t length, bool stem, char* output) {
    if (stem) return stem_token(token, length, output);
    memcpy(output, token, length);
    return length;
}

inline void join_path(char* output, size_t capacity, const char* directory, const char* name) {
    snprintf(output, capacity, "%s/%s", directory, name);
}

inline void write_all(FILE* file, const void* data, size_t size) {
    if (size && fwrite(data, 1, size, file) != size) die("write error (disk full?)");
}

inline bool read_exact(FILE* file, void* data, size_t size) {
    return !size || fread(data, 1, size, file) == size;
}

inline void read_all(FILE* file, void* data, size_t size) {
    if (!read_exact(file, data, size)) die("read error (truncated file?)");
}

}  // namespace lab
