// Токенизатор: ручной разбор UTF-8, приведение к нижнему регистру, правила выделения слов.
//
// Правила (подробно — в REPORT_TEMPLATE.md):
//  1. Токен — максимальная последовательность букв и цифр (кириллица, латиница, греческий,
//     прочие алфавиты Юникода из таблицы is_letter; цифры — только ASCII 0-9).
//  2. Регистр приводится к нижнему; «ё» заменяется на «е».
//  3. Дефис — разделитель («кто-то» -> «кто», «то»; «Санкт-Петербург» -> «санкт», «петербург»).
//  4. Апостроф (' или ’) между двумя буквами остаётся в токене и нормализуется к '.
//  5. '.' и ',' между двумя цифрами остаются в токене («3.14», «1,5»).
//  6. Одиночная латинская буква + "++" или "#" — один токен («c++», «c#», «f#»).
//  7. Комбинирующие знаки (ударение U+0301 и др.), мягкий перенос и «нулевой ширины» символы
//     игнорируются и не разрывают слово.
//  8. Токен длиннее MAX_TOKEN_BYTES байт разбивается на части.
#pragma once
#include <cstdint>
#include <cstddef>

namespace lab {

const size_t MAX_TOKEN_BYTES = 200;

inline size_t utf8_decode(const char* s, size_t n, uint32_t& cp) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s);
    unsigned c = p[0];
    if (c < 0x80) { cp = c; return 1; }
    if (c >= 0xC2 && c <= 0xDF && n >= 2 && (p[1] & 0xC0) == 0x80) {
        cp = ((c & 0x1F) << 6) | (p[1] & 0x3F);
        return 2;
    }
    if (c >= 0xE0 && c <= 0xEF && n >= 3 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        uint32_t v = ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        if (v >= 0x800 && !(v >= 0xD800 && v <= 0xDFFF)) { cp = v; return 3; }
    }
    if (c >= 0xF0 && c <= 0xF4 && n >= 4 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
        (p[3] & 0xC0) == 0x80) {
        uint32_t v = ((c & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        if (v >= 0x10000 && v <= 0x10FFFF) { cp = v; return 4; }
    }
    cp = 0xFFFD;  // некорректная последовательность: один байт, трактуется как разделитель
    return 1;
}

inline size_t utf8_encode(uint32_t cp, char* out) {
    if (cp < 0x80) { out[0] = static_cast<char>(cp); return 1; }
    if (cp < 0x800) {
        out[0] = static_cast<char>(0xC0 | (cp >> 6));
        out[1] = static_cast<char>(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = static_cast<char>(0xE0 | (cp >> 12));
        out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out[2] = static_cast<char>(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = static_cast<char>(0xF0 | (cp >> 18));
    out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out[3] = static_cast<char>(0x80 | (cp & 0x3F));
    return 4;
}

// Число кодовых точек в UTF-8 строке.
inline size_t utf8_length(const char* s, size_t n) {
    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) k++;
    return k;
}

inline bool is_digit_cp(uint32_t c) { return c >= '0' && c <= '9'; }

inline bool is_letter_cp(uint32_t c) {
    if (c < 0x80) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    return (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7) ||  // латиница-1, расширенная A/B
           c == 0xAA || c == 0xB5 || c == 0xBA ||
           (c >= 0x370 && c <= 0x3FF && c != 0x37E && c != 0x387) ||  // греческий
           (c >= 0x400 && c <= 0x481) || (c >= 0x48A && c <= 0x52F) ||  // кириллица
           (c >= 0x531 && c <= 0x556) || (c >= 0x561 && c <= 0x587) ||  // армянский
           (c >= 0x5D0 && c <= 0x5EA) ||                                // иврит
           (c >= 0x620 && c <= 0x64A) || (c >= 0x671 && c <= 0x6D3) ||  // арабский
           (c >= 0x10A0 && c <= 0x10FF) ||                              // грузинский
           (c >= 0x1E00 && c <= 0x1FFF) ||                              // доп. латиница, греч. расш.
           (c >= 0x3040 && c <= 0x30FF) || (c >= 0x4E00 && c <= 0x9FFF) ||  // кана, CJK
           (c >= 0xAC00 && c <= 0xD7A3);                                // хангыль
}

// Символы, которые молча пропускаются внутри слова.
inline bool is_ignorable_cp(uint32_t c) {
    return (c >= 0x300 && c <= 0x36F) || (c >= 0x483 && c <= 0x489) || c == 0xAD ||
           (c >= 0x200B && c <= 0x200D) || c == 0xFEFF || (c >= 0xFE00 && c <= 0xFE0F);
}

// Нижний регистр + ё -> е.
inline uint32_t fold_cp(uint32_t c) {
    if (c < 0x80) return (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if (c >= 0x100 && c <= 0x17F) {
        if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) return (c & 1) ? c : c + 1;
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return (c & 1) ? c + 1 : c;
        if (c == 0x178) return 0xFF;
        return c;
    }
    if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) return c + 32;
    if (c == 0x401 || c == 0x451) return 0x435;  // Ё, ё -> е
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    return c;
}

// Разбивает текст на токены. emit(const char* токен, size_t байт, size_t символов).
// Токен — нормализованный UTF-8; указатель действителен только во время вызова.
template <class F>
void tokenize(const char* s, size_t n, F& emit) {
    char buf[MAX_TOKEN_BYTES + 8];
    size_t bl = 0, cps = 0;
    bool last_digit = false, last_letter = false;
    size_t i = 0;
    while (i < n) {
        uint32_t cp;
        size_t l = utf8_decode(s + i, n - i, cp);
        if (is_ignorable_cp(cp)) { i += l; continue; }
        bool let = is_letter_cp(cp), dig = is_digit_cp(cp);
        if (let || dig) {
            if (bl + 4 > MAX_TOKEN_BYTES) { emit(buf, bl, cps); bl = 0; cps = 0; }
            bl += utf8_encode(fold_cp(cp), buf + bl);
            cps++;
            last_digit = dig;
            last_letter = let;
            i += l;
            continue;
        }
        if (bl > 0) {
            uint32_t nx = 0;
            size_t nl = (i + l < n) ? utf8_decode(s + i + l, n - i - l, nx) : 0;
            if ((cp == '\'' || cp == 0x2019) && last_letter && nl && is_letter_cp(nx)) {
                buf[bl++] = '\'';
                cps++;
                last_letter = false;
                i += l;
                continue;
            }
            if ((cp == '.' || cp == ',') && last_digit && nl && is_digit_cp(nx)) {
                buf[bl++] = static_cast<char>(cp);
                cps++;
                last_digit = false;
                i += l;
                continue;
            }
            if ((cp == '+' || cp == '#') && cps == 1 && bl == 1 && buf[0] >= 'a' && buf[0] <= 'z') {
                if (cp == '#') {
                    buf[bl++] = '#';
                    emit(buf, bl, 2);
                    bl = 0; cps = 0;
                    i += l;
                    continue;
                }
                if (i + l < n && s[i + l] == '+') {
                    buf[bl++] = '+';
                    buf[bl++] = '+';
                    emit(buf, bl, 3);
                    bl = 0; cps = 0;
                    i += l + 1;
                    continue;
                }
            }
            emit(buf, bl, cps);
            bl = 0; cps = 0;
        }
        i += l;
    }
    if (bl) emit(buf, bl, cps);
}

}  // namespace lab
