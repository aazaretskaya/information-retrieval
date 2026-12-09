// Чтение булева индекса.
//
// Формат индекса (каталог DIR):
//   meta.txt    — "ndocs N nterms N postings N stem 0|1 algo spimi|bsbi"
//   dict.bin    — словарь, отсортирован по байтам терма: [u16 длина][терм][u32 df][u64 смещение в post.bin]
//   post.bin    — для каждого терма df значений uint32 (docID по возрастанию, без повторов),
//                 порядок байт — little-endian (порядок байт машины x86/ARM)
//   titles.bin  — заголовки документов подряд; titles.off — uint64 x (ndocs+1) смещений
//   urls.bin    — URL документов подряд; urls.off — uint64 x (ndocs+1) смещений
//   sources.bin — источники документов подряд; sources.off — uint64 x (ndocs+1) смещений
//
// Булев индекс: для терма хранится только множество документов (без частот и координат).
// Словарь целиком в памяти, списки документов читаются с диска (pread) по запросу.
#pragma once
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "corpus.h"

namespace lab {

inline bool pread_all(int fd, void* buf, size_t n, uint64_t off) {
    char* p = static_cast<char*>(buf);
    while (n) {
        ssize_t r = pread(fd, p, n, static_cast<off_t>(off));
        if (r <= 0) return false;
        p += r;
        n -= static_cast<size_t>(r);
        off += static_cast<uint64_t>(r);
    }
    return true;
}

class IndexReader {
public:
    IndexReader() : fd_(-1), titles_(nullptr), urls_(nullptr), sources_(nullptr),
                    ndocs_(0), nterms_decl_(0), npost_(0), stem_(false) {}
    ~IndexReader() {
        if (fd_ >= 0) close(fd_);
        if (titles_) fclose(titles_);
        if (urls_) fclose(urls_);
        if (sources_) fclose(sources_);
    }

    bool open(const char* dir) {
        char p[1100];
        join_path(p, sizeof p, dir, "meta.txt");
        FILE* f = fopen(p, "rb");
        if (!f) return false;
        unsigned long long nd = 0, nt = 0, np = 0;
        int st = 0;
        int got = fscanf(f, "ndocs %llu nterms %llu postings %llu stem %d", &nd, &nt, &np, &st);
        fclose(f);
        if (got != 4) return false;
        ndocs_ = nd; nterms_decl_ = nt; npost_ = np; stem_ = st != 0;

        join_path(p, sizeof p, dir, "titles.off");
        f = fopen(p, "rb");
        if (!f) return false;
        toff_.resize(nd + 1);
        bool ok = fread(toff_.data(), 8, nd + 1, f) == nd + 1;
        fclose(f);
        if (!ok) return false;
        join_path(p, sizeof p, dir, "titles.bin");
        titles_ = fopen(p, "rb");
        if (!titles_) return false;
        if (!open_field(dir, "urls.off", "urls.bin", uoff_, urls_)) return false;
        if (!open_field(dir, "sources.off", "sources.bin", soff_, sources_)) return false;

        join_path(p, sizeof p, dir, "dict.bin");
        f = fopen(p, "rb");
        if (!f) return false;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        blob_.resize(static_cast<size_t>(sz));
        ok = fread(blob_.data(), 1, static_cast<size_t>(sz), f) == static_cast<size_t>(sz);
        fclose(f);
        if (!ok) return false;
        size_t pos = 0;
        while (pos < blob_.size()) {
            if (pos + 2 > blob_.size()) return false;
            DictEnt e;
            uint16_t tl;
            memcpy(&tl, blob_.data() + pos, 2);
            if (pos + 2 + tl + 12 > blob_.size()) return false;
            e.toff = pos + 2;
            e.tl = tl;
            pos += 2 + tl;
            memcpy(&e.df, blob_.data() + pos, 4);
            memcpy(&e.off, blob_.data() + pos + 4, 8);
            pos += 12;
            dict_.push(e);
        }
        if (dict_.size() != nterms_decl_) return false;
        join_path(p, sizeof p, dir, "post.bin");
        fd_ = ::open(p, O_RDONLY);
        if (fd_ < 0) return false;
        struct stat sb;
        if (fstat(fd_, &sb) != 0) return false;
        post_bytes_ = static_cast<uint64_t>(sb.st_size);
        return true;
    }

    uint64_t ndocs() const { return ndocs_; }
    uint64_t nterms() const { return dict_.size(); }
    uint64_t npostings() const { return npost_; }
    uint64_t post_bytes() const { return post_bytes_; }
    bool stemmed() const { return stem_; }

    // Запись словаря по номеру (0..nterms-1; порядок — лексикографический по байтам).
    const char* term(size_t e) const { return blob_.data() + dict_[e].toff; }
    size_t term_len(size_t e) const { return dict_[e].tl; }
    uint32_t df(size_t e) const { return dict_[e].df; }
    uint64_t offset(size_t e) const { return dict_[e].off; }

    // Индекс записи словаря или -1.
    long lookup(const char* t, size_t tl) const {
        long lo = 0, hi = static_cast<long>(dict_.size()) - 1;
        while (lo <= hi) {
            long mid = (lo + hi) / 2;
            int c = bytes_cmp(term(static_cast<size_t>(mid)), term_len(static_cast<size_t>(mid)), t, tl);
            if (c == 0) return mid;
            if (c < 0) lo = mid + 1; else hi = mid - 1;
        }
        return -1;
    }

    // Читает весь список документов терма. Возвращает false при ошибке чтения.
    bool read_postings(size_t e, Vec<uint32_t>& out) const {
        out.clear();
        const DictEnt& d = dict_[e];
        out.resize(d.df);
        return pread_all(fd_, out.data(), static_cast<size_t>(d.df) * 4, d.off);
    }

    // Принадлежит ли документ списку терма (бинарный поиск прямо по файлу, без чтения списка).
    bool contains(size_t e, uint32_t doc) const {
        const DictEnt& d = dict_[e];
        long lo = 0, hi = static_cast<long>(d.df) - 1;
        while (lo <= hi) {
            long mid = (lo + hi) / 2;
            uint32_t v = 0;
            if (!pread_all(fd_, &v, 4, d.off + static_cast<uint64_t>(mid) * 4)) return false;
            if (v == doc) return true;
            if (v < doc) lo = mid + 1; else hi = mid - 1;
        }
        return false;
    }

    // Заголовок документа (обрезается до cap-1 байт), завершается нулём.
    size_t title(uint32_t doc, char* buf, size_t cap) const {
        return read_field(titles_, toff_, doc, buf, cap);
    }
    size_t url(uint32_t doc, char* buf, size_t cap) const {
        return read_field(urls_, uoff_, doc, buf, cap);
    }
    size_t source(uint32_t doc, char* buf, size_t cap) const {
        return read_field(sources_, soff_, doc, buf, cap);
    }

private:
    bool open_field(const char* dir, const char* off_name, const char* bin_name,
                    Vec<uint64_t>& offsets, FILE*& data) {
        char p[1100];
        join_path(p, sizeof p, dir, off_name);
        FILE* f = fopen(p, "rb");
        if (!f) return false;
        offsets.resize(ndocs_ + 1);
        bool ok = fread(offsets.data(), 8, ndocs_ + 1, f) == ndocs_ + 1;
        fclose(f);
        if (!ok) return false;
        join_path(p, sizeof p, dir, bin_name);
        data = fopen(p, "rb");
        return data != nullptr;
    }

    size_t read_field(FILE* data, const Vec<uint64_t>& offsets, uint32_t doc,
                      char* buf, size_t cap) const {
        if (cap == 0) return 0;
        if (doc >= ndocs_) { buf[0] = 0; return 0; }
        uint64_t a = offsets[doc], b = offsets[doc + 1];
        size_t full = static_cast<size_t>(b - a);
        size_t l = full;
        if (l > cap - 1) l = cap - 1;
        fseek(data, static_cast<long>(a), SEEK_SET);
        read_all(data, buf, l);
        // Не оставляем в конце обрезанную многобайтовую последовательность UTF-8.
        if (l < full && l > 0) {
            size_t start = l - 1;
            while (start > 0 && (static_cast<unsigned char>(buf[start]) & 0xC0) == 0x80) start--;
            unsigned char lead = static_cast<unsigned char>(buf[start]);
            size_t need = lead < 0x80 ? 1 : ((lead & 0xE0) == 0xC0 ? 2 : ((lead & 0xF0) == 0xE0 ? 3 : 4));
            if (start + need > l) l = start;
        }
        buf[l] = 0;
        return l;
    }

    struct DictEnt { uint64_t toff; uint16_t tl; uint32_t df; uint64_t off; };
    int fd_;
    FILE *titles_, *urls_, *sources_;
    uint64_t ndocs_, nterms_decl_, npost_, post_bytes_ = 0;
    bool stem_;
    Vec<uint64_t> toff_, uoff_, soff_;
    Vec<char> blob_;
    Vec<DictEnt> dict_;
};

}  // namespace lab
