// ЛР №11 «Сжатие»: front coding словаря и d-gap + Variable Byte / gamma для постингов.
#include <cerrno>
#include "operations.h"
#include "web.h"

using namespace lab;
using namespace lab11;

static const char* argument(int argc, char** argv, const char* name, const char* fallback) {
    for (int i = 2; i + 1 < argc; i++) if (!strcmp(argv[i], name)) return argv[i + 1];
    return fallback;
}

static bool has_flag(int argc, char** argv, const char* name) {
    for (int i = 2; i < argc; i++) if (!strcmp(argv[i], name)) return true;
    return false;
}

static int usage() {
    fprintf(stderr,
        "Использование:\n"
        "  lr11 compress  --input DIR --out DIR --codec vb|gamma [--dict-block 4]\n"
        "  lr11 verify    --original DIR --index DIR [--sample N] [--full]\n"
        "  lr11 stats     --original DIR --index DIR\n"
        "  lr11 decode-benchmark --original DIR --index DIR [--sample N] [--repeat N]\n"
        "  lr11 search    --index DIR [--limit N] [--no-stats] < queries.txt\n"
        "  lr11 search-original --index DIR [--limit N] [--no-stats] < queries.txt\n"
        "  lr11 benchmark --index DIR --queries FILE [--repeat N]\n"
        "  lr11 serve     --index DIR [--host 127.0.0.1] [--port 8080]\n");
    return 1;
}

static bool open_index(IndexReader& index, int argc, char** argv) {
    const char* dir = argument(argc, argv, "--index", nullptr);
    if (!dir) { fprintf(stderr, "error: укажите --index DIR\n"); return false; }
    if (!index.open(dir)) { fprintf(stderr, "error: не удалось открыть индекс в %s\n", dir); return false; }
    return true;
}

static int command_compress(int argc, char** argv) {
    const char* input = argument(argc, argv, "--input", nullptr);
    const char* output = argument(argc, argv, "--out", nullptr);
    Codec codec;
    if (!input || !output || !parse_codec(argument(argc, argv, "--codec", "vb"), codec)) return usage();
    unsigned long block = strtoul(argument(argc, argv, "--dict-block", "4"), nullptr, 10);
    if (!block || block > 65535) { fprintf(stderr, "error: --dict-block должен быть от 1 до 65535\n"); return 1; }
    CompressionStats stats;
    if (!compress_index(input, output, codec, static_cast<uint32_t>(block), stats)) {
        fprintf(stderr, "error: сжатие не выполнено; проверьте исходный индекс и каталог результата\n"); return 1;
    }
    printf("codec\t%s\ndict_block\t%lu\nsource_dict_bytes\t%llu\ncompressed_dict_bytes\t%llu\n"
           "source_post_bytes\t%llu\ncompressed_post_bytes\t%llu\nexact_post_bits\t%llu\ncompress_sec\t%.6f\n",
           codec_name(codec), block, static_cast<unsigned long long>(stats.input_dict_bytes),
           static_cast<unsigned long long>(stats.output_dict_bytes),
           static_cast<unsigned long long>(stats.input_post_bytes),
           static_cast<unsigned long long>(stats.output_post_bytes),
           static_cast<unsigned long long>(stats.exact_post_bits), stats.seconds);
    return 0;
}

static int command_verify(int argc, char** argv) {
    const char* original = argument(argc, argv, "--original", nullptr);
    const char* index = argument(argc, argv, "--index", nullptr);
    if (!original || !index) return usage();
    uint64_t sample = strtoull(argument(argc, argv, "--sample", "1000"), nullptr, 10);
    VerifyStats stats;
    const char* reason = "неизвестная ошибка";
    double started = lab11::now_seconds();
    if (!verify_index(original, index, sample, has_flag(argc, argv, "--full"), stats, &reason)) {
        printf("status\tFAILED\nreason\t%s\n", reason); return 2;
    }
    printf("status\tOK\nterms_checked\t%llu\npostings_checked\t%llu\ndocuments_checked\t%llu\nverify_sec\t%.6f\n",
           static_cast<unsigned long long>(stats.checked_terms),
           static_cast<unsigned long long>(stats.checked_postings),
           static_cast<unsigned long long>(stats.checked_documents), lab11::now_seconds() - started);
    return 0;
}

static int command_stats(int argc, char** argv) {
    const char* original = argument(argc, argv, "--original", nullptr);
    const char* index = argument(argc, argv, "--index", nullptr);
    if (!original || !index) return usage();
    if (!print_stats(original, index)) { fprintf(stderr, "error: не удалось прочитать индексы\n"); return 1; }
    return 0;
}

static int command_decode_benchmark(int argc, char** argv) {
    const char* original_dir = argument(argc, argv, "--original", nullptr);
    const char* compressed_dir = argument(argc, argv, "--index", nullptr);
    if (!original_dir || !compressed_dir) return usage();
    OriginalIndexReader original; CompressedIndexReader compressed;
    if (!original.open(original_dir) || !compressed.open(compressed_dir) ||
        original.meta().nterms != compressed.meta().nterms) {
        fprintf(stderr, "error: не удалось открыть совместимые индексы\n"); return 1;
    }
    uint64_t nterms = original.meta().nterms;
    uint64_t sample = strtoull(argument(argc, argv, "--sample", "10000"), nullptr, 10);
    if (!sample || sample > nterms) sample = nterms;
    int repeat = atoi(argument(argc, argv, "--repeat", "3")); if (repeat < 1) repeat = 1;
    printf("mode\tterms\tpostings\tseconds\tmillion_postings_per_sec\n");
    for (int mode = 0; mode < 2; mode++) {
        uint64_t decoded_postings = 0, decoded_terms = 0;
        double started = lab11::now_seconds();
        for (int r = 0; r < repeat; r++) {
            uint64_t last = static_cast<uint64_t>(-1);
            for (uint64_t i = 0; i < sample; i++) {
                uint64_t ordinal = sample == 1 ? 0 : (i * (nterms - 1)) / (sample - 1);
                if (ordinal == last) continue;
                Vec<uint32_t> docs;
                bool ok = mode == 0 ? original.read_postings(static_cast<size_t>(ordinal), docs)
                                    : compressed.read_postings(static_cast<size_t>(ordinal), docs);
                if (!ok) { fprintf(stderr, "error: сбой декодирования терма %llu\n", static_cast<unsigned long long>(ordinal)); return 2; }
                decoded_postings += docs.size(); decoded_terms++; last = ordinal;
            }
        }
        double seconds = lab11::now_seconds() - started;
        printf("%s\t%llu\t%llu\t%.6f\t%.6f\n", mode == 0 ? "uncompressed" : compressed.meta().codec,
               static_cast<unsigned long long>(decoded_terms), static_cast<unsigned long long>(decoded_postings), seconds,
               seconds ? decoded_postings / seconds / 1e6 : 0.0);
    }
    return 0;
}

static void print_query(const char* query, size_t size) {
    printf("QUERY\t"); fwrite(query, 1, size, stdout); putchar('\n');
}

template <class Reader>
static bool execute_and_print(const Reader& index, const char* query, size_t size,
                              size_t limit, bool print_statistics) {
    Vec<uint32_t> docs;
    QueryError error;
    QueryStats stats;
    double started = lab11::now_seconds();
    bool ok = boolean_search(index, query, size, docs, error, stats);
    double elapsed_ms = (lab11::now_seconds() - started) * 1000.0;
    print_query(query, size);
    if (!ok) {
        printf("STATUS\tERROR\nERROR_CODE\t%d\nERROR_POSITION\t%zu\nERROR\t%s\nEND\n",
               static_cast<int>(error.code), error.position + 1, error.message);
        return false;
    }
    printf("STATUS\tOK\nMATCHES\t%zu\n", docs.size());
    if (print_statistics) {
        printf("TIME_MS\t%.6f\nLOOKUPS\t%llu\nLISTS_READ\t%llu\nPOSTINGS_READ\t%llu\nMERGES\t%llu\n",
               elapsed_ms, static_cast<unsigned long long>(stats.dictionary_lookups),
               static_cast<unsigned long long>(stats.lists_read), static_cast<unsigned long long>(stats.postings_read),
               static_cast<unsigned long long>(stats.merge_operations));
    }
    char title[2048], url[4096], source[64];
    size_t show = docs.size() < limit ? docs.size() : limit;
    for (size_t i = 0; i < show; i++) {
        index.title(docs[i], title, sizeof title);
        index.url(docs[i], url, sizeof url);
        index.source(docs[i], source, sizeof source);
        printf("DOC\t%u\t%s\t%s\t%s\n", docs[i], source, title, url);
    }
    if (show < docs.size()) printf("TRUNCATED\t%zu\n", docs.size() - show);
    printf("END\n");
    return true;
}

static int command_search(int argc, char** argv) {
    IndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    long parsed_limit = atol(argument(argc, argv, "--limit", "20"));
    size_t limit = parsed_limit < 0 ? 0 : (parsed_limit == 0 ? static_cast<size_t>(-1) : static_cast<size_t>(parsed_limit));
    LineReader input("/dev/stdin");
    const char* line; size_t size; bool all_ok = true;
    while (input.next(line, size)) {
        if (size && !execute_and_print(index, line, size, limit, !has_flag(argc, argv, "--no-stats"))) all_ok = false;
    }
    return all_ok ? 0 : 2;
}

static int command_search_original(int argc, char** argv) {
    const char* dir = argument(argc, argv, "--index", nullptr);
    if (!dir) return usage();
    OriginalIndexReader index;
    if (!index.open(dir)) { fprintf(stderr, "error: не удалось открыть исходный индекс в %s\n", dir); return 1; }
    long parsed_limit = atol(argument(argc, argv, "--limit", "20"));
    size_t limit = parsed_limit < 0 ? 0 : (parsed_limit == 0 ? static_cast<size_t>(-1) : static_cast<size_t>(parsed_limit));
    LineReader input("/dev/stdin");
    const char* line; size_t size; bool all_ok = true;
    while (input.next(line, size)) {
        if (size && !execute_and_print(index, line, size, limit, !has_flag(argc, argv, "--no-stats"))) all_ok = false;
    }
    return all_ok ? 0 : 2;
}

static int command_benchmark(int argc, char** argv) {
    IndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    const char* query_file = argument(argc, argv, "--queries", nullptr);
    if (!query_file) return usage();
    int repeat = atoi(argument(argc, argv, "--repeat", "5")); if (repeat < 1) repeat = 1;
    LineReader input(query_file);
    if (!input.ok()) { fprintf(stderr, "error: не удалось открыть %s\n", query_file); return 1; }
    printf("query\tmatches\tavg_ms\tmin_ms\tlookups\tlists_read\tpostings_read\tstatus\n");
    const char* line; size_t size, query_count = 0; double total = 0;
    while (input.next(line, size)) {
        if (!size || line[0] == '#') continue;
        double sum = 0, minimum = 1e100; size_t matches = 0; QueryStats last_stats; QueryError last_error; bool ok = true;
        for (int r = 0; r < repeat; r++) {
            Vec<uint32_t> docs; QueryStats stats; QueryError error;
            double started = lab11::now_seconds();
            bool one_ok = boolean_search(index, line, size, docs, error, stats);
            double ms = (lab11::now_seconds() - started) * 1000.0;
            if (!one_ok) { ok = false; last_error = error; break; }
            if (ms < minimum) minimum = ms; sum += ms; matches = docs.size(); last_stats = stats;
        }
        fwrite(line, 1, size, stdout);
        if (ok) {
            double average = sum / repeat;
            printf("\t%zu\t%.6f\t%.6f\t%llu\t%llu\t%llu\tOK\n", matches, average, minimum,
                   static_cast<unsigned long long>(last_stats.dictionary_lookups),
                   static_cast<unsigned long long>(last_stats.lists_read),
                   static_cast<unsigned long long>(last_stats.postings_read));
            total += average; query_count++;
        } else printf("\t0\t0\t0\t0\t0\t0\tERROR: %s\n", last_error.message);
    }
    fprintf(stderr, "queries=%zu mean_ms=%.6f repeat=%d\n", query_count, query_count ? total / query_count : 0.0, repeat);
    return 0;
}

static int command_serve(int argc, char** argv) {
    IndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    int port = atoi(argument(argc, argv, "--port", "8080")), actual = 0;
    int fd = listen_http(argument(argc, argv, "--host", "127.0.0.1"), port, &actual);
    if (fd < 0) { fprintf(stderr, "error: не удалось открыть порт %d: %s\n", port, strerror(errno)); return 1; }
    fprintf(stderr, "Сервер запущен: http://127.0.0.1:%d/\n", actual);
    serve_search(fd, index, 0); close(fd); return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    if (!strcmp(argv[1], "compress")) return command_compress(argc, argv);
    if (!strcmp(argv[1], "verify")) return command_verify(argc, argv);
    if (!strcmp(argv[1], "stats")) return command_stats(argc, argv);
    if (!strcmp(argv[1], "decode-benchmark")) return command_decode_benchmark(argc, argv);
    if (!strcmp(argv[1], "search")) return command_search(argc, argv);
    if (!strcmp(argv[1], "search-original")) return command_search_original(argc, argv);
    if (!strcmp(argv[1], "benchmark")) return command_benchmark(argc, argv);
    if (!strcmp(argv[1], "serve")) return command_serve(argc, argv);
    return usage();
}

