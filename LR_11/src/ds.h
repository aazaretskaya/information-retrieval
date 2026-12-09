// Собственные структуры данных (без STL): вектор, хеш-таблица строк, сортировка, varint.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lab {

[[noreturn]] inline void die(const char* msg) {
    fprintf(stderr, "fatal: %s\n", msg);
    exit(2);
}

// Динамический массив для тривиально копируемых типов.
template <class T>
class Vec {
public:
    Vec() : d_(nullptr), n_(0), cap_(0) {}
    ~Vec() { free(d_); }
    Vec(const Vec&) = delete;
    Vec& operator=(const Vec&) = delete;

    size_t size() const { return n_; }
    bool empty() const { return n_ == 0; }
    T* data() { return d_; }
    const T* data() const { return d_; }
    T& operator[](size_t i) { return d_[i]; }
    const T& operator[](size_t i) const { return d_[i]; }
    T& back() { return d_[n_ - 1]; }
    const T& back() const { return d_[n_ - 1]; }

    void swap(Vec& other) {
        T* d = d_; d_ = other.d_; other.d_ = d;
        size_t n = n_; n_ = other.n_; other.n_ = n;
        size_t cap = cap_; cap_ = other.cap_; other.cap_ = cap;
    }

    void reserve(size_t c) {
        if (c <= cap_) return;
        size_t nc = cap_ ? cap_ : 8;
        while (nc < c) nc *= 2;
        T* p = static_cast<T*>(realloc(d_, nc * sizeof(T)));
        if (!p) die("out of memory");
        d_ = p;
        cap_ = nc;
    }
    void push(const T& v) {
        if (n_ == cap_) reserve(n_ + 1);
        d_[n_++] = v;
    }
    void append(const T* p, size_t k) {
        reserve(n_ + k);
        if (k) memcpy(d_ + n_, p, k * sizeof(T));
        n_ += k;
    }
    void resize(size_t k) {  // новые элементы обнуляются
        reserve(k);
        if (k > n_) memset(static_cast<void*>(d_ + n_), 0, (k - n_) * sizeof(T));
        n_ = k;
    }
    void clear() { n_ = 0; }
    void release() { free(d_); d_ = nullptr; n_ = cap_ = 0; }

private:
    T* d_;
    size_t n_, cap_;
};

// ---------- сортировка (интроспективная быстрая + вставками) ----------
template <class T, class Less>
void insertion_sort(T* a, long n, Less& less) {
    for (long i = 1; i < n; i++) {
        T v = a[i];
        long j = i - 1;
        while (j >= 0 && less(v, a[j])) { a[j + 1] = a[j]; j--; }
        a[j + 1] = v;
    }
}
template <class T, class Less>
void sift_down(T* a, long start, long n, Less& less) {
    long root = start;
    while (2 * root + 1 < n) {
        long c = 2 * root + 1;
        if (c + 1 < n && less(a[c], a[c + 1])) c++;
        if (less(a[root], a[c])) { T t = a[root]; a[root] = a[c]; a[c] = t; root = c; }
        else return;
    }
}
template <class T, class Less>
void heap_sort(T* a, long n, Less& less) {
    for (long s = n / 2 - 1; s >= 0; s--) sift_down(a, s, n, less);
    for (long e = n - 1; e > 0; e--) {
        T t = a[0]; a[0] = a[e]; a[e] = t;
        sift_down(a, 0, e, less);
    }
}
template <class T, class Less>
void sort_rec(T* a, long n, int depth, Less& less) {
    while (n > 16) {
        if (depth-- == 0) { heap_sort(a, n, less); return; }
        long m = n / 2;  // медиана трёх
        if (less(a[m], a[0])) { T t = a[m]; a[m] = a[0]; a[0] = t; }
        if (less(a[n - 1], a[0])) { T t = a[n - 1]; a[n - 1] = a[0]; a[0] = t; }
        if (less(a[n - 1], a[m])) { T t = a[n - 1]; a[n - 1] = a[m]; a[m] = t; }
        T pivot = a[m];
        long i = 0, j = n - 1;
        while (i <= j) {
            while (less(a[i], pivot)) i++;
            while (less(pivot, a[j])) j--;
            if (i <= j) { T t = a[i]; a[i] = a[j]; a[j] = t; i++; j--; }
        }
        // рекурсия в меньшую часть, цикл — в большую
        if (j + 1 < n - i) { sort_rec(a, j + 1, depth, less); a += i; n -= i; }
        else { sort_rec(a + i, n - i, depth, less); n = j + 1; }
    }
    insertion_sort(a, n, less);
}
template <class T, class Less>
void sort(T* a, size_t n, Less less) {
    if (n < 2) return;
    int depth = 0;
    for (size_t k = n; k; k >>= 1) depth += 2;
    sort_rec(a, static_cast<long>(n), depth, less);
}

// ---------- хеш-таблица строк: строка -> плотный id (0,1,2,...) ----------
inline uint64_t hash_bytes(const char* s, size_t n) {
    uint64_t h = 1469598103934665603ULL;  // FNV-1a
    for (size_t i = 0; i < n; i++) { h ^= static_cast<unsigned char>(s[i]); h *= 1099511628211ULL; }
    return h;
}

class StrMap {
public:
    static const uint32_t NONE = 0xFFFFFFFFu;
    StrMap() : mask_(0) { rehash(1024); }

    size_t size() const { return ents_.size(); }
    const char* key(uint32_t id) const { return pool_.data() + ents_[id].off; }
    uint32_t keylen(uint32_t id) const { return ents_[id].len; }

    uint32_t find(const char* s, size_t n) const {
        uint64_t h = hash_bytes(s, n);
        size_t i = h & mask_;
        while (slots_[i] != NONE) {
            const Ent& e = ents_[slots_[i]];
            if (e.hash == h && e.len == n && memcmp(pool_.data() + e.off, s, n) == 0) return slots_[i];
            i = (i + 1) & mask_;
        }
        return NONE;
    }
    // Возвращает id; *added = true, если ключ новый.
    uint32_t get_or_add(const char* s, size_t n, bool* added = nullptr) {
        uint64_t h = hash_bytes(s, n);
        size_t i = h & mask_;
        while (slots_[i] != NONE) {
            const Ent& e = ents_[slots_[i]];
            if (e.hash == h && e.len == n && memcmp(pool_.data() + e.off, s, n) == 0) {
                if (added) *added = false;
                return slots_[i];
            }
            i = (i + 1) & mask_;
        }
        Ent e;
        e.hash = h;
        e.off = static_cast<uint64_t>(pool_.size());
        e.len = static_cast<uint32_t>(n);
        pool_.append(s, n);
        uint32_t id = static_cast<uint32_t>(ents_.size());
        ents_.push(e);
        slots_[i] = id;
        if (added) *added = true;
        if (ents_.size() * 2 > mask_ + 1) rehash((mask_ + 1) * 2);
        return id;
    }
    void clear() {
        ents_.clear();
        pool_.clear();
        rehash(1024);
    }

private:
    struct Ent { uint64_t hash; uint64_t off; uint32_t len; };
    void rehash(size_t cap) {
        slots_.resize(cap);
        for (size_t i = 0; i < cap; i++) slots_[i] = NONE;
        mask_ = cap - 1;
        for (size_t id = 0; id < ents_.size(); id++) {
            size_t i = ents_[id].hash & mask_;
            while (slots_[i] != NONE) i = (i + 1) & mask_;
            slots_[i] = static_cast<uint32_t>(id);
        }
    }
    Vec<Ent> ents_;
    Vec<char> pool_;
    Vec<uint32_t> slots_;
    size_t mask_;
};

// ---------- varint ----------
inline void varint_put(Vec<unsigned char>& out, uint64_t v) {
    while (v >= 0x80) { out.push(static_cast<unsigned char>(v | 0x80)); v >>= 7; }
    out.push(static_cast<unsigned char>(v));
}
inline uint64_t varint_get(const unsigned char*& p) {
    uint64_t v = 0;
    int shift = 0;
    while (*p & 0x80) { v |= static_cast<uint64_t>(*p++ & 0x7F) << shift; shift += 7; }
    v |= static_cast<uint64_t>(*p++) << shift;
    return v;
}

inline int bytes_cmp(const char* a, size_t an, const char* b, size_t bn) {
    size_t m = an < bn ? an : bn;
    int c = memcmp(a, b, m);
    if (c) return c;
    return an < bn ? -1 : (an > bn ? 1 : 0);
}

}  // namespace lab
