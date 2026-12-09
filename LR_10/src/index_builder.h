// Потоковое построение позиционного инвертированного индекса методом SPIMI.
//
// Итоговый формат:
//   meta.txt    - версия, число документов, токенов, термов и координат;
//   dict.bin    - [u16 len][term][u32 df][u64 cf][u64 offset][u64 bytes];
//   post.bin    - для каждого документа: varint(doc-gap), varint(tf),
//                 затем tf значений varint(position-gap);
//   titles/urls/sources.bin - метаданные документов подряд;
//   titles/urls/sources.off - uint64 x (ndocs + 1).
#pragma once

#include <cerrno>
#include <sys/stat.h>

#include "corpus.h"

namespace lab {

struct BuildStats {
    uint64_t docs = 0;
    uint64_t tokens = 0;
    uint64_t terms = 0;
    uint64_t coordinates = 0;
    uint64_t blocks = 0;
    uint64_t index_bytes = 0;
    double merge_sec = 0.0;
};

class PositionalIndexBuilder {
public:
    PositionalIndexBuilder(const char* directory, bool stem, size_t block_coordinates)
        : directory_(directory), stem_(stem), limit_(block_coordinates ? block_coordinates : 1),
          coordinates_in_block_(0), doc_(0), tokens_(0), blocks_(0), titles_(nullptr),
          urls_(nullptr), sources_(nullptr) {
        char path[1100];
        join_path(path, sizeof path, directory_, "titles.bin");
        titles_ = fopen(path, "wb");
        join_path(path, sizeof path, directory_, "urls.bin");
        urls_ = fopen(path, "wb");
        join_path(path, sizeof path, directory_, "sources.bin");
        sources_ = fopen(path, "wb");
        title_offsets_.push(0);
        url_offsets_.push(0);
        source_offsets_.push(0);
    }

    ~PositionalIndexBuilder() {
        if (titles_) fclose(titles_);
        if (urls_) fclose(urls_);
        if (sources_) fclose(sources_);
        for (size_t i = 0; i < lists_.size(); i++) free(lists_[i].data);
    }

    bool ok() const { return titles_ != nullptr && urls_ != nullptr && sources_ != nullptr; }

    void add_document(const char* title, size_t title_length,
                      const char* url, size_t url_length,
                      const char* source, size_t source_length,
                      const char* text, size_t text_length) {
        write_all(titles_, title, title_length);
        title_offsets_.push(title_offsets_.back() + title_length);
        write_all(urls_, url, url_length);
        url_offsets_.push(url_offsets_.back() + url_length);
        write_all(sources_, source, source_length);
        source_offsets_.push(source_offsets_.back() + source_length);

        uint32_t position = 0;
        struct Emitter {
            PositionalIndexBuilder* self;
            uint32_t* position;
            void operator()(const char* token, size_t length, size_t) {
                char term[MAX_TOKEN_BYTES + 16];
                size_t term_length = make_term(token, length, self->stem_, term);
                if (!term_length) return;
                self->add_coordinate(term, term_length, *position);
                (*position)++;
                self->tokens_++;
            }
        } emitter{this, &position};
        tokenize(text, text_length, emitter);

        doc_++;
        if (coordinates_in_block_ >= limit_) flush_block();
    }

    BuildStats finish() {
        fclose(titles_);
        titles_ = nullptr;
        fclose(urls_);
        urls_ = nullptr;
        fclose(sources_);
        sources_ = nullptr;
        if (map_.size() || blocks_ == 0) flush_block();

        char path[1100];
        join_path(path, sizeof path, directory_, "titles.off");
        FILE* offsets = fopen(path, "wb");
        if (!offsets) die("cannot write titles.off");
        write_all(offsets, title_offsets_.data(), title_offsets_.size() * sizeof(uint64_t));
        fclose(offsets);

        join_path(path, sizeof path, directory_, "urls.off");
        offsets = fopen(path, "wb");
        if (!offsets) die("cannot write urls.off");
        write_all(offsets, url_offsets_.data(), url_offsets_.size() * sizeof(uint64_t));
        fclose(offsets);

        join_path(path, sizeof path, directory_, "sources.off");
        offsets = fopen(path, "wb");
        if (!offsets) die("cannot write sources.off");
        write_all(offsets, source_offsets_.data(), source_offsets_.size() * sizeof(uint64_t));
        fclose(offsets);

        BuildStats stats;
        stats.docs = doc_;
        stats.tokens = tokens_;
        stats.coordinates = tokens_;
        stats.blocks = blocks_;
        double started = now_seconds();
        merge_blocks(stats);
        stats.merge_sec = now_seconds() - started;

        join_path(path, sizeof path, directory_, "meta.txt");
        FILE* metadata = fopen(path, "wb");
        if (!metadata) die("cannot write meta.txt");
        fprintf(metadata,
                "format positional-v2\nndocs %llu\nntokens %llu\nnterms %llu\ncoordinates %llu\nstem %d\n",
                static_cast<unsigned long long>(stats.docs),
                static_cast<unsigned long long>(stats.tokens),
                static_cast<unsigned long long>(stats.terms),
                static_cast<unsigned long long>(stats.coordinates), stem_ ? 1 : 0);
        fclose(metadata);
        return stats;
    }

private:
    struct PositionList {
        uint32_t* data;  // пары docID, position
        uint32_t size;
        uint32_t capacity;
    };

    void add_coordinate(const char* term, size_t length, uint32_t position) {
        bool added = false;
        uint32_t id = map_.get_or_add(term, length, &added);
        if (added) lists_.push(PositionList{nullptr, 0, 0});
        PositionList& list = lists_[id];
        if (list.size == list.capacity) {
            uint32_t capacity = list.capacity ? list.capacity * 2 : 4;
            uint32_t* grown = static_cast<uint32_t*>(
                realloc(list.data, static_cast<size_t>(capacity) * 2 * sizeof(uint32_t)));
            if (!grown) die("out of memory");
            list.data = grown;
            list.capacity = capacity;
        }
        list.data[2 * list.size] = static_cast<uint32_t>(doc_);
        list.data[2 * list.size + 1] = position;
        list.size++;
        coordinates_in_block_++;
    }

    struct TermLess {
        const StrMap* map;
        bool operator()(uint32_t left, uint32_t right) const {
            return bytes_cmp(map->key(left), map->keylen(left), map->key(right), map->keylen(right)) < 0;
        }
    };

    void block_path(char* output, size_t capacity, uint64_t number) const {
        snprintf(output, capacity, "%s/block_%06llu.tmp", directory_,
                 static_cast<unsigned long long>(number));
    }

    // Блок: [u16 len][term][u32 coordinate_count][coordinate_count x (u32 doc, u32 pos)].
    void flush_block() {
        Vec<uint32_t> order;
        order.resize(map_.size());
        for (size_t i = 0; i < order.size(); i++) order[i] = static_cast<uint32_t>(i);
        sort(order.data(), order.size(), TermLess{&map_});

        char path[1100];
        block_path(path, sizeof path, blocks_);
        FILE* block = fopen(path, "wb");
        if (!block) die("cannot create temporary block");
        static char buffer[1 << 20];
        setvbuf(block, buffer, _IOFBF, sizeof buffer);
        for (size_t i = 0; i < order.size(); i++) {
            uint32_t id = order[i];
            uint16_t length = static_cast<uint16_t>(map_.keylen(id));
            write_all(block, &length, sizeof length);
            write_all(block, map_.key(id), length);
            write_all(block, &lists_[id].size, sizeof(uint32_t));
            write_all(block, lists_[id].data,
                      static_cast<size_t>(lists_[id].size) * 2 * sizeof(uint32_t));
        }
        fclose(block);
        blocks_++;

        for (size_t i = 0; i < lists_.size(); i++) free(lists_[i].data);
        lists_.clear();
        map_.clear();
        coordinates_in_block_ = 0;
    }

    struct BlockInput {
        FILE* file;
        char term[MAX_TOKEN_BYTES + 16];
        uint16_t term_length;
        uint32_t coordinate_count;
        bool alive;
    };

    static bool read_block_header(BlockInput& input) {
        uint16_t length = 0;
        if (fread(&length, 1, sizeof length, input.file) != sizeof length) {
            input.alive = false;
            return false;
        }
        if (length > MAX_TOKEN_BYTES + 15) die("invalid temporary block term");
        input.term_length = length;
        read_all(input.file, input.term, length);
        read_all(input.file, &input.coordinate_count, sizeof(uint32_t));
        input.alive = true;
        return true;
    }

    static void heap_up(Vec<uint32_t>& heap, size_t position, BlockInput* blocks) {
        while (position) {
            size_t parent = (position - 1) / 2;
            uint32_t a = heap[position], b = heap[parent];
            int comparison = bytes_cmp(blocks[a].term, blocks[a].term_length,
                                       blocks[b].term, blocks[b].term_length);
            if (comparison > 0 || (comparison == 0 && a >= b)) break;
            heap[position] = b;
            heap[parent] = a;
            position = parent;
        }
    }

    static void heap_down(Vec<uint32_t>& heap, size_t position, BlockInput* blocks) {
        for (;;) {
            size_t left = position * 2 + 1;
            if (left >= heap.size()) return;
            size_t best = left;
            size_t right = left + 1;
            auto before = [&](uint32_t a, uint32_t b) {
                int comparison = bytes_cmp(blocks[a].term, blocks[a].term_length,
                                           blocks[b].term, blocks[b].term_length);
                return comparison < 0 || (comparison == 0 && a < b);
            };
            if (right < heap.size() && before(heap[right], heap[left])) best = right;
            if (!before(heap[best], heap[position])) return;
            uint32_t temporary = heap[position];
            heap[position] = heap[best];
            heap[best] = temporary;
            position = best;
        }
    }

    static void write_varint(FILE* output, uint64_t value, uint64_t& byte_count) {
        unsigned char encoded[10];
        size_t size = 0;
        do {
            unsigned char byte = static_cast<unsigned char>(value & 0x7f);
            value >>= 7;
            if (value) byte |= 0x80;
            encoded[size++] = byte;
        } while (value);
        write_all(output, encoded, size);
        byte_count += size;
    }

    void merge_blocks(BuildStats& stats) {
        size_t count = static_cast<size_t>(blocks_);
        Vec<BlockInput> inputs;
        inputs.resize(count);
        Vec<uint32_t> heap;
        char path[1100];
        for (size_t i = 0; i < count; i++) {
            block_path(path, sizeof path, i);
            inputs[i].file = fopen(path, "rb");
            if (!inputs[i].file) die("cannot open temporary block");
            if (read_block_header(inputs[i])) {
                heap.push(static_cast<uint32_t>(i));
                heap_up(heap, heap.size() - 1, inputs.data());
            }
        }

        join_path(path, sizeof path, directory_, "post.bin");
        FILE* postings = fopen(path, "wb");
        if (!postings) die("cannot create post.bin");
        join_path(path, sizeof path, directory_, "dict.bin");
        FILE* dictionary = fopen(path, "wb");
        if (!dictionary) die("cannot create dict.bin");
        static char post_buffer[1 << 20], dict_buffer[1 << 20];
        setvbuf(postings, post_buffer, _IOFBF, sizeof post_buffer);
        setvbuf(dictionary, dict_buffer, _IOFBF, sizeof dict_buffer);

        Vec<uint32_t> coordinates;
        uint64_t posting_offset = 0;
        while (!heap.empty()) {
            char current_term[MAX_TOKEN_BYTES + 16];
            uint16_t current_length = inputs[heap[0]].term_length;
            memcpy(current_term, inputs[heap[0]].term, current_length);
            uint64_t start = posting_offset;
            uint64_t df = 0, cf = 0;
            uint32_t previous_doc = 0;
            bool have_previous_doc = false;

            while (!heap.empty()) {
                uint32_t block_number = heap[0];
                BlockInput& input = inputs[block_number];
                if (input.term_length != current_length ||
                    memcmp(input.term, current_term, current_length) != 0) break;

                coordinates.resize(static_cast<size_t>(input.coordinate_count) * 2);
                read_all(input.file, coordinates.data(), coordinates.size() * sizeof(uint32_t));
                size_t position = 0;
                while (position < input.coordinate_count) {
                    uint32_t doc = coordinates[2 * position];
                    size_t end = position + 1;
                    while (end < input.coordinate_count && coordinates[2 * end] == doc) end++;
                    uint64_t gap = have_previous_doc ? static_cast<uint64_t>(doc - previous_doc) : doc;
                    write_varint(postings, gap, posting_offset);
                    write_varint(postings, end - position, posting_offset);
                    uint32_t previous_position = 0;
                    for (size_t i = position; i < end; i++) {
                        uint32_t coordinate = coordinates[2 * i + 1];
                        uint64_t coordinate_gap = i == position ? coordinate : coordinate - previous_position;
                        write_varint(postings, coordinate_gap, posting_offset);
                        previous_position = coordinate;
                    }
                    previous_doc = doc;
                    have_previous_doc = true;
                    df++;
                    cf += end - position;
                    position = end;
                }

                if (read_block_header(input)) {
                    heap_down(heap, 0, inputs.data());
                } else {
                    heap[0] = heap.back();
                    heap.resize(heap.size() - 1);
                    if (!heap.empty()) heap_down(heap, 0, inputs.data());
                }
            }

            uint32_t df32 = static_cast<uint32_t>(df);
            uint64_t bytes = posting_offset - start;
            write_all(dictionary, &current_length, sizeof current_length);
            write_all(dictionary, current_term, current_length);
            write_all(dictionary, &df32, sizeof df32);
            write_all(dictionary, &cf, sizeof cf);
            write_all(dictionary, &start, sizeof start);
            write_all(dictionary, &bytes, sizeof bytes);
            stats.terms++;
        }

        fclose(postings);
        fclose(dictionary);
        stats.index_bytes = posting_offset;
        for (size_t i = 0; i < count; i++) {
            fclose(inputs[i].file);
            block_path(path, sizeof path, i);
            remove(path);
        }
    }

    const char* directory_;
    bool stem_;
    size_t limit_, coordinates_in_block_;
    uint64_t doc_, tokens_, blocks_;
    FILE* titles_;
    FILE* urls_;
    FILE* sources_;
    Vec<uint64_t> title_offsets_;
    Vec<uint64_t> url_offsets_;
    Vec<uint64_t> source_offsets_;
    StrMap map_;
    Vec<PositionList> lists_;
};

inline bool ensure_directory(const char* path) {
    struct stat status;
    if (stat(path, &status) == 0) return S_ISDIR(status.st_mode);
    return mkdir(path, 0755) == 0;
}

inline bool build_positional_index(const char* corpus, const char* output, bool stem,
                                   uint64_t max_docs, size_t block_coordinates, BuildStats* result) {
    if (!ensure_directory(output)) return false;
    LineReader input(corpus);
    if (!input.ok()) return false;
    PositionalIndexBuilder builder(output, stem, block_coordinates);
    if (!builder.ok()) return false;

    const char* line = nullptr;
    size_t length = 0;
    uint64_t docs = 0;
    while ((!max_docs || docs < max_docs) && input.next(line, length)) {
        DocumentFields fields;
        if (!split_doc(line, length, fields)) return false;
        builder.add_document(fields.title, fields.title_length,
                             fields.url, fields.url_length,
                             fields.source, fields.source_length,
                             fields.text, fields.text_length);
        docs++;
    }
    *result = builder.finish();
    return true;
}

}  // namespace lab
