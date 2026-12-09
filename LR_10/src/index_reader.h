// Чтение позиционного индекса с диска.
#pragma once

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "corpus.h"

namespace lab {

inline bool pread_all(int descriptor, void* data, size_t size, uint64_t offset) {
    char* destination = static_cast<char*>(data);
    while (size) {
        ssize_t count = pread(descriptor, destination, size, static_cast<off_t>(offset));
        if (count <= 0) return false;
        destination += count;
        size -= static_cast<size_t>(count);
        offset += static_cast<uint64_t>(count);
    }
    return true;
}

struct PositionalList {
    Vec<uint32_t> docs;
    Vec<uint64_t> offsets;  // offsets[i]..offsets[i+1] - координаты docs[i]
    Vec<uint32_t> positions;

    void clear() {
        docs.clear();
        offsets.clear();
        positions.clear();
    }
};

class PositionalIndexReader {
public:
    PositionalIndexReader()
        : posting_fd_(-1), titles_(nullptr), urls_(nullptr), sources_(nullptr),
          ndocs_(0), ntokens_(0), nterms_(0),
          coordinates_(0), stem_(false), posting_bytes_(0) {}

    ~PositionalIndexReader() {
        if (posting_fd_ >= 0) close(posting_fd_);
        if (titles_) fclose(titles_);
        if (urls_) fclose(urls_);
        if (sources_) fclose(sources_);
    }

    bool open(const char* directory) {
        char path[1100], format[64];
        join_path(path, sizeof path, directory, "meta.txt");
        FILE* metadata = fopen(path, "rb");
        if (!metadata) return false;
        unsigned long long docs = 0, tokens = 0, terms = 0, coordinates = 0;
        int stem = 0;
        int fields = fscanf(metadata,
            "format %63s ndocs %llu ntokens %llu nterms %llu coordinates %llu stem %d",
            format, &docs, &tokens, &terms, &coordinates, &stem);
        fclose(metadata);
        if (fields != 6 || strcmp(format, "positional-v2") != 0) return false;
        ndocs_ = docs;
        ntokens_ = tokens;
        nterms_ = terms;
        coordinates_ = coordinates;
        stem_ = stem != 0;

        if (!open_field(directory, "titles.off", "titles.bin", title_offsets_, titles_)) return false;
        if (!open_field(directory, "urls.off", "urls.bin", url_offsets_, urls_)) return false;
        if (!open_field(directory, "sources.off", "sources.bin", source_offsets_, sources_)) return false;

        join_path(path, sizeof path, directory, "dict.bin");
        FILE* dictionary = fopen(path, "rb");
        if (!dictionary) return false;
        if (fseek(dictionary, 0, SEEK_END) != 0) { fclose(dictionary); return false; }
        long dictionary_size = ftell(dictionary);
        if (dictionary_size < 0 || fseek(dictionary, 0, SEEK_SET) != 0) {
            fclose(dictionary);
            return false;
        }
        dictionary_blob_.resize(static_cast<size_t>(dictionary_size));
        bool ok = fread(dictionary_blob_.data(), 1, dictionary_blob_.size(), dictionary)
             == dictionary_blob_.size();
        fclose(dictionary);
        if (!ok) return false;

        size_t position = 0;
        while (position < dictionary_blob_.size()) {
            if (position + 2 > dictionary_blob_.size()) return false;
            uint16_t length = 0;
            memcpy(&length, dictionary_blob_.data() + position, 2);
            position += 2;
            if (position + length + 28 > dictionary_blob_.size()) return false;
            DictionaryEntry entry;
            entry.term_offset = position;
            entry.term_length = length;
            position += length;
            memcpy(&entry.df, dictionary_blob_.data() + position, 4);
            memcpy(&entry.cf, dictionary_blob_.data() + position + 4, 8);
            memcpy(&entry.posting_offset, dictionary_blob_.data() + position + 12, 8);
            memcpy(&entry.posting_bytes, dictionary_blob_.data() + position + 20, 8);
            position += 28;
            entries_.push(entry);
        }
        if (entries_.size() != nterms_) return false;

        join_path(path, sizeof path, directory, "post.bin");
        posting_fd_ = ::open(path, O_RDONLY);
        if (posting_fd_ < 0) return false;
        struct stat status;
        if (fstat(posting_fd_, &status) != 0) return false;
        posting_bytes_ = static_cast<uint64_t>(status.st_size);
        for (size_t i = 0; i < entries_.size(); i++) {
            if (entries_[i].posting_offset + entries_[i].posting_bytes > posting_bytes_) return false;
        }
        return true;
    }

    uint64_t ndocs() const { return ndocs_; }
    uint64_t ntokens() const { return ntokens_; }
    uint64_t nterms() const { return nterms_; }
    uint64_t coordinates() const { return coordinates_; }
    uint64_t posting_bytes() const { return posting_bytes_; }
    bool stemmed() const { return stem_; }

    const char* term(size_t index) const { return dictionary_blob_.data() + entries_[index].term_offset; }
    size_t term_length(size_t index) const { return entries_[index].term_length; }
    uint32_t df(size_t index) const { return entries_[index].df; }
    uint64_t cf(size_t index) const { return entries_[index].cf; }
    uint64_t posting_block_bytes(size_t index) const { return entries_[index].posting_bytes; }

    long lookup(const char* value, size_t length) const {
        long left = 0, right = static_cast<long>(entries_.size()) - 1;
        while (left <= right) {
            long middle = (left + right) / 2;
            int comparison = bytes_cmp(term(static_cast<size_t>(middle)),
                                       term_length(static_cast<size_t>(middle)), value, length);
            if (!comparison) return middle;
            if (comparison < 0) left = middle + 1;
            else right = middle - 1;
        }
        return -1;
    }

    bool read_postings(size_t index, PositionalList& output) const {
        output.clear();
        const DictionaryEntry& entry = entries_[index];
        Vec<unsigned char> encoded;
        encoded.resize(static_cast<size_t>(entry.posting_bytes));
        if (!pread_all(posting_fd_, encoded.data(), encoded.size(), entry.posting_offset)) return false;
        const unsigned char* current = encoded.data();
        const unsigned char* end = current + encoded.size();
        uint32_t previous_doc = 0;
        output.offsets.push(0);
        for (uint32_t i = 0; i < entry.df; i++) {
            uint64_t doc_gap = 0, frequency = 0;
            if (!decode_varint(current, end, doc_gap) || !decode_varint(current, end, frequency)) return false;
            if (frequency > 0xffffffffULL) return false;
            uint64_t doc64 = i ? static_cast<uint64_t>(previous_doc) + doc_gap : doc_gap;
            if (doc64 >= ndocs_ || doc64 > 0xffffffffULL) return false;
            uint32_t doc = static_cast<uint32_t>(doc64);
            if (i && doc <= previous_doc) return false;
            output.docs.push(doc);
            previous_doc = doc;

            uint32_t previous_position = 0;
            for (uint64_t j = 0; j < frequency; j++) {
                uint64_t gap = 0;
                if (!decode_varint(current, end, gap)) return false;
                uint64_t value = j ? static_cast<uint64_t>(previous_position) + gap : gap;
                if (value > 0xffffffffULL || (j && value <= previous_position)) return false;
                previous_position = static_cast<uint32_t>(value);
                output.positions.push(previous_position);
            }
            output.offsets.push(output.positions.size());
        }
        return current == end && output.positions.size() == entry.cf;
    }

    size_t title(uint32_t doc, char* output, size_t capacity) const {
        return read_field(titles_, title_offsets_, doc, output, capacity);
    }

    size_t url(uint32_t doc, char* output, size_t capacity) const {
        return read_field(urls_, url_offsets_, doc, output, capacity);
    }

    size_t source(uint32_t doc, char* output, size_t capacity) const {
        return read_field(sources_, source_offsets_, doc, output, capacity);
    }

private:
    bool open_field(const char* directory, const char* offset_name, const char* data_name,
                    Vec<uint64_t>& offsets, FILE*& data) {
        char path[1100];
        join_path(path, sizeof path, directory, offset_name);
        FILE* offset_file = fopen(path, "rb");
        if (!offset_file) return false;
        offsets.resize(static_cast<size_t>(ndocs_ + 1));
        bool ok = fread(offsets.data(), sizeof(uint64_t), offsets.size(), offset_file)
                  == offsets.size();
        fclose(offset_file);
        if (!ok) return false;
        for (size_t i = 1; i < offsets.size(); i++) {
            if (offsets[i] < offsets[i - 1]) return false;
        }
        join_path(path, sizeof path, directory, data_name);
        data = fopen(path, "rb");
        if (!data) return false;
        if (fseek(data, 0, SEEK_END) != 0) return false;
        long size = ftell(data);
        if (size < 0 || static_cast<uint64_t>(size) != offsets.back()) return false;
        return fseek(data, 0, SEEK_SET) == 0;
    }

    size_t read_field(FILE* file, const Vec<uint64_t>& offsets, uint32_t doc,
                      char* output, size_t capacity) const {
        if (!capacity) return 0;
        if (!file || doc >= ndocs_) { output[0] = 0; return 0; }
        uint64_t begin = offsets[doc], end = offsets[doc + 1];
        size_t full = static_cast<size_t>(end - begin);
        size_t length = full < capacity - 1 ? full : capacity - 1;
        if (fseek(file, static_cast<long>(begin), SEEK_SET) != 0 ||
            fread(output, 1, length, file) != length) {
            output[0] = 0;
            return 0;
        }
        if (length < full && length) {
            size_t start = length - 1;
            while (start && (static_cast<unsigned char>(output[start]) & 0xc0) == 0x80) start--;
            unsigned char lead = static_cast<unsigned char>(output[start]);
            size_t required = lead < 0x80 ? 1 : ((lead & 0xe0) == 0xc0 ? 2 : ((lead & 0xf0) == 0xe0 ? 3 : 4));
            if (start + required > length) length = start;
        }
        output[length] = 0;
        return length;
    }

    struct DictionaryEntry {
        uint64_t term_offset;
        uint16_t term_length;
        uint32_t df;
        uint64_t cf;
        uint64_t posting_offset;
        uint64_t posting_bytes;
    };

    static bool decode_varint(const unsigned char*& current, const unsigned char* end, uint64_t& value) {
        value = 0;
        int shift = 0;
        while (current < end && shift <= 63) {
            unsigned char byte = *current++;
            value |= static_cast<uint64_t>(byte & 0x7f) << shift;
            if (!(byte & 0x80)) return true;
            shift += 7;
        }
        return false;
    }

    int posting_fd_;
    FILE* titles_;
    FILE* urls_;
    FILE* sources_;
    uint64_t ndocs_, ntokens_, nterms_, coordinates_;
    bool stem_;
    uint64_t posting_bytes_;
    Vec<uint64_t> title_offsets_;
    Vec<uint64_t> url_offsets_;
    Vec<uint64_t> source_offsets_;
    Vec<char> dictionary_blob_;
    Vec<DictionaryEntry> entries_;
};

}  // namespace lab
