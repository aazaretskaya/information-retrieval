// Стеммер: русский — алгоритм Snowball (Портера для русского языка), реализован с нуля;
// английский — упрощённый («лёгкий») стеммер; остальные токены не изменяются.
#pragma once
#include <cstdint>
#include <cstddef>
#include "tokenizer.h"

namespace lab {
namespace ru {

struct Ending { const char16_t* s; int group; };  // group: 1 — требуется а/я перед окончанием

inline bool is_vowel(char16_t c) {
    return c == u'а' || c == u'е' || c == u'и' || c == u'о' || c == u'у' || c == u'ы' ||
           c == u'э' || c == u'ю' || c == u'я';
}
inline size_t wlen(const char16_t* s) { size_t n = 0; while (s[n]) n++; return n; }

// Самое длинное окончание из списка, начинающееся не левее lim. Возвращает индекс или -1.
inline int longest(const Ending* list, int cnt, const char16_t* w, size_t n, size_t lim) {
    int best = -1;
    size_t bl = 0;
    for (int k = 0; k < cnt; k++) {
        size_t l = wlen(list[k].s);
        if (l <= bl || l > n || n - l < lim) continue;
        size_t j = 0;
        while (j < l && w[n - l + j] == list[k].s[j]) j++;
        if (j == l) { best = k; bl = l; }
    }
    return best;
}

static const Ending PERFECTIVE[] = {
    {u"в", 1}, {u"вши", 1}, {u"вшись", 1}, {u"ив", 2}, {u"ивши", 2}, {u"ившись", 2},
    {u"ыв", 2}, {u"ывши", 2}, {u"ывшись", 2}};
static const Ending ADJECTIVE[] = {
    {u"ее", 0}, {u"ие", 0}, {u"ые", 0}, {u"ое", 0}, {u"ими", 0}, {u"ыми", 0}, {u"ей", 0},
    {u"ий", 0}, {u"ый", 0}, {u"ой", 0}, {u"ем", 0}, {u"им", 0}, {u"ым", 0}, {u"ом", 0},
    {u"его", 0}, {u"ого", 0}, {u"ему", 0}, {u"ому", 0}, {u"их", 0}, {u"ых", 0}, {u"ую", 0},
    {u"юю", 0}, {u"ая", 0}, {u"яя", 0}, {u"ою", 0}, {u"ею", 0}};
static const Ending PARTICIPLE[] = {
    {u"ем", 1}, {u"нн", 1}, {u"вш", 1}, {u"ющ", 1}, {u"щ", 1}, {u"ивш", 2}, {u"ывш", 2}, {u"ующ", 2}};
static const Ending VERB[] = {
    {u"ла", 1}, {u"на", 1}, {u"ете", 1}, {u"йте", 1}, {u"ли", 1}, {u"й", 1}, {u"л", 1}, {u"ем", 1},
    {u"н", 1}, {u"ло", 1}, {u"но", 1}, {u"ет", 1}, {u"ют", 1}, {u"ны", 1}, {u"ть", 1}, {u"ешь", 1},
    {u"нно", 1},
    {u"ила", 2}, {u"ыла", 2}, {u"ена", 2}, {u"ейте", 2}, {u"уйте", 2}, {u"ите", 2}, {u"или", 2},
    {u"ыли", 2}, {u"ей", 2}, {u"уй", 2}, {u"ил", 2}, {u"ыл", 2}, {u"им", 2}, {u"ым", 2}, {u"ен", 2},
    {u"ило", 2}, {u"ыло", 2}, {u"ено", 2}, {u"ят", 2}, {u"ует", 2}, {u"уют", 2}, {u"ит", 2},
    {u"ыт", 2}, {u"ены", 2}, {u"ить", 2}, {u"ыть", 2}, {u"ишь", 2}, {u"ую", 2}, {u"ю", 2}};
static const Ending NOUN[] = {
    {u"а", 0}, {u"ев", 0}, {u"ов", 0}, {u"ие", 0}, {u"ье", 0}, {u"е", 0}, {u"иями", 0}, {u"ями", 0},
    {u"ами", 0}, {u"еи", 0}, {u"ии", 0}, {u"и", 0}, {u"ией", 0}, {u"ей", 0}, {u"ой", 0}, {u"ий", 0},
    {u"й", 0}, {u"иям", 0}, {u"ям", 0}, {u"ием", 0}, {u"ем", 0}, {u"ам", 0}, {u"ом", 0}, {u"о", 0},
    {u"у", 0}, {u"ах", 0}, {u"иях", 0}, {u"ях", 0}, {u"ы", 0}, {u"ь", 0}, {u"ию", 0}, {u"ью", 0},
    {u"ю", 0}, {u"ия", 0}, {u"ья", 0}, {u"я", 0}};
static const Ending REFLEXIVE[] = {{u"ся", 0}, {u"сь", 0}};
static const Ending SUPERLATIVE[] = {{u"ейш", 0}, {u"ейше", 0}};
static const Ending DERIVATIONAL[] = {{u"ост", 0}, {u"ость", 0}};

#define LAB_CNT(a) static_cast<int>(sizeof(a) / sizeof((a)[0]))

// Пробует снять окончание из списка. Для group==1 требуется предшествующая а/я внутри RV.
inline bool strip(const Ending* list, int cnt, const char16_t* w, size_t& n, size_t lim) {
    int k = longest(list, cnt, w, n, lim);
    if (k < 0) return false;
    size_t l = wlen(list[k].s);
    if (list[k].group == 1) {
        size_t before = n - l;
        if (before == 0 || before - 1 < lim) return false;
        if (w[before - 1] != u'а' && w[before - 1] != u'я') return false;
    }
    n -= l;
    return true;
}

// w — слово в нижнем регистре из букв а-я (без ё); n — длина. Возвращает новую длину.
inline size_t stem(char16_t* w, size_t n) {
    size_t rv = n, r1 = n, r2 = n;
    for (size_t i = 0; i < n; i++)
        if (is_vowel(w[i])) { rv = i + 1; break; }
    for (size_t i = 0; i + 1 < n; i++)
        if (is_vowel(w[i]) && !is_vowel(w[i + 1])) { r1 = i + 2; break; }
    for (size_t i = r1; i + 1 < n; i++)
        if (is_vowel(w[i]) && !is_vowel(w[i + 1])) { r2 = i + 2; break; }
    if (rv >= n) return n;

    // Шаг 1
    if (!strip(PERFECTIVE, LAB_CNT(PERFECTIVE), w, n, rv)) {
        strip(REFLEXIVE, LAB_CNT(REFLEXIVE), w, n, rv);
        bool done = false;
        if (strip(ADJECTIVE, LAB_CNT(ADJECTIVE), w, n, rv)) {
            strip(PARTICIPLE, LAB_CNT(PARTICIPLE), w, n, rv);
            done = true;
        }
        if (!done) done = strip(VERB, LAB_CNT(VERB), w, n, rv);
        if (!done) strip(NOUN, LAB_CNT(NOUN), w, n, rv);
    }
    // Шаг 2
    if (n > rv && w[n - 1] == u'и') n--;
    // Шаг 3
    size_t lim3 = r2 > rv ? r2 : rv;
    strip(DERIVATIONAL, LAB_CNT(DERIVATIONAL), w, n, lim3);
    // Шаг 4
    if (strip(SUPERLATIVE, LAB_CNT(SUPERLATIVE), w, n, rv)) {
        if (n >= 2 && n - 1 >= rv && w[n - 1] == u'н' && w[n - 2] == u'н') n--;
    } else if (n >= 2 && n - 1 >= rv && w[n - 1] == u'н' && w[n - 2] == u'н') {
        n--;
    } else if (n > rv && w[n - 1] == u'ь') {
        n--;
    }
    (void)r1;
    return n;
}

}  // namespace ru

namespace en {

inline bool vowel(char c) { return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u'; }
inline bool has_vowel(const char* w, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (vowel(w[i]) || (w[i] == 'y' && i > 0)) return true;
    return false;
}
inline bool ends(const char* w, size_t n, const char* suf) {
    size_t l = 0;
    while (suf[l]) l++;
    if (l > n) return false;
    for (size_t i = 0; i < l; i++)
        if (w[n - l + i] != suf[i]) return false;
    return true;
}

// Лёгкий стеммер: множественное число, -ing, -ed. Работает на месте, возвращает новую длину.
inline size_t stem(char* w, size_t n) {
    if (n > 4 && ends(w, n, "ies")) { n -= 3; w[n++] = 'y'; }
    else if (n > 4 && ends(w, n, "sses")) n -= 2;
    else if (n > 3 && ends(w, n, "es") &&
             (w[n - 3] == 's' || w[n - 3] == 'x' || w[n - 3] == 'z' ||
              (n > 4 && w[n - 3] == 'h' && (w[n - 4] == 'c' || w[n - 4] == 's'))))
        n -= 2;
    else if (n > 3 && w[n - 1] == 's' && w[n - 2] != 's' && w[n - 2] != 'u' && w[n - 2] != 'i')
        n -= 1;

    size_t cut = 0;
    if (n > 5 && ends(w, n, "ing") && has_vowel(w, n - 3)) cut = 3;
    else if (n > 4 && ends(w, n, "ed") && has_vowel(w, n - 2)) cut = 2;
    if (cut) {
        n -= cut;
        if (n >= 2 && w[n - 1] == w[n - 2] && !vowel(w[n - 1]) && w[n - 1] != 'l' &&
            w[n - 1] != 's' && w[n - 1] != 'z')
            n--;
    }
    return n;
}

}  // namespace en

// Нормализует токен: стемминг для чисто русских и чисто английских слов.
// out должен вмещать не менее n+4 байт. Возвращает длину результата.
inline size_t stem_token(const char* tok, size_t n, char* out) {
    char16_t w[MAX_TOKEN_BYTES + 8];
    size_t wl = 0;
    bool cyr = true, lat = true;
    size_t i = 0;
    while (i < n) {
        uint32_t cp;
        size_t l = utf8_decode(tok + i, n - i, cp);
        if (cp >= 0x430 && cp <= 0x44F) { lat = false; w[wl++] = static_cast<char16_t>(cp); }
        else if (cp >= 'a' && cp <= 'z') { cyr = false; w[wl++] = static_cast<char16_t>(cp); }
        else { cyr = lat = false; break; }
        i += l;
    }
    if (cyr && wl > 0) {
        size_t nl = ru::stem(w, wl);
        size_t o = 0;
        for (size_t k = 0; k < nl; k++) o += utf8_encode(w[k], out + o);
        return o;
    }
    if (lat && wl > 0) {
        char a[MAX_TOKEN_BYTES + 8];
        for (size_t k = 0; k < wl; k++) a[k] = static_cast<char>(w[k]);
        size_t nl = en::stem(a, wl);
        for (size_t k = 0; k < nl; k++) out[k] = a[k];
        return nl;
    }
    for (size_t k = 0; k < n; k++) out[k] = tok[k];
    return n;
}

}  // namespace lab
