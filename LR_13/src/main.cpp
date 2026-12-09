// lr13 - TF-IDF index preparation, CLI search, benchmark and web interface.
#include <cerrno>
#include <sys/stat.h>
#include "web.h"

using namespace lab;
using namespace lab13;

static const char* argument(int argc, char** argv, const char* name, const char* fallback = nullptr) {
    for (int i = 2; i + 1 < argc; i++) if (!strcmp(argv[i], name)) return argv[i + 1];
    return fallback;
}

static int usage() {
    fprintf(stderr,
        "Использование:\n"
        "  lr13 build     --corpus F --out DIR [--stem 0|1] [--max-docs N] [--block-postings N]\n"
        "  lr13 norms     --index DIR [--out FILE]\n"
        "  lr13 search    --index DIR [--norms FILE] [--k N] < queries.txt\n"
        "  lr13 benchmark --index DIR [--norms FILE] --queries F [--repeat N] [--k N]\n"
        "  lr13 serve     --index DIR [--norms FILE] [--host 127.0.0.1] [--port 8080]\n");
    return 1;
}

static bool ensure_directory(const char* path) {
    struct stat info;
    if (stat(path, &info) == 0) return S_ISDIR(info.st_mode);
    return mkdir(path, 0755) == 0;
}

static int command_norms(const char* directory, const char* output = nullptr) {
    NormStats stats;
    if (!build_norms(directory, stats, output)) {
        fprintf(stderr, "error: не удалось построить norms.bin для %s\n", directory);
        return 1;
    }
    printf("docs\t%llu\nterms\t%llu\npostings\t%llu\nnorms_bytes\t%llu\nseconds\t%.6f\n",
           static_cast<unsigned long long>(stats.docs), static_cast<unsigned long long>(stats.terms),
           static_cast<unsigned long long>(stats.postings),
           static_cast<unsigned long long>(stats.docs * sizeof(double)), stats.seconds);
    return 0;
}

static int command_build(int argc, char** argv) {
    const char* corpus = argument(argc, argv, "--corpus");
    const char* output = argument(argc, argv, "--out");
    if (!corpus || !output) return usage();
    if (!ensure_directory(output)) {
        fprintf(stderr, "error: не удалось создать %s: %s\n", output, strerror(errno));
        return 1;
    }
    BuildStats stats;
    double started = now_seconds();
    if (!build_index(corpus, output, atoi(argument(argc, argv, "--stem", "1")) != 0,
                     strtoull(argument(argc, argv, "--max-docs", "0"), nullptr, 10),
                     static_cast<size_t>(strtoull(argument(argc, argv, "--block-postings", "20000000"), nullptr, 10)),
                     &stats)) {
        fprintf(stderr, "error: не удалось построить индекс\n");
        return 1;
    }
    printf("docs\t%llu\ntokens\t%llu\nterms\t%llu\nblocks\t%llu\nindex_seconds\t%.6f\n",
           static_cast<unsigned long long>(stats.docs), static_cast<unsigned long long>(stats.tokens),
           static_cast<unsigned long long>(stats.terms), static_cast<unsigned long long>(stats.blocks),
           now_seconds() - started);
    return command_norms(output);
}

static bool open_index(Index& index, int argc, char** argv) {
    const char* directory = argument(argc, argv, "--index");
    if (!directory) { fprintf(stderr, "error: укажите --index DIR\n"); return false; }
    const char* norms = argument(argc, argv, "--norms");
    if (!index.open(directory, true, norms)) {
        fprintf(stderr, "error: индекс не открыт; проверьте файлы и выполните 'lr13 norms --index %s'\n", directory);
        return false;
    }
    return true;
}

static size_t parse_k(int argc, char** argv) {
    unsigned long long value = strtoull(argument(argc, argv, "--k", "10"), nullptr, 10);
    if (value == 0) value = 10;
    if (value > 1000) value = 1000;
    return static_cast<size_t>(value);
}

static int command_search(int argc, char** argv) {
    Index index;
    if (!open_index(index, argc, argv)) return 1;
    size_t k = parse_k(argc, argv);
    Vec<Hit> hits;
    hits.resize(k);
    LineReader input("/dev/stdin");
    const char* line;
    size_t length;
    char title[2048], url[4096], source[128];
    while (input.next(line, length)) {
        if (length == 0) continue;
        SearchStats stats;
        double started = now_seconds();
        size_t count = index.search(line, length, k, hits.data(), &stats);
        double milliseconds = (now_seconds() - started) * 1000.0;
        printf("QUERY\t%.*s\nSTATUS\tOK\nRESULTS\t%zu\nTIME_MS\t%.6f\nTOKENS\t%llu\nUNIQUE_TERMS\t%llu\n"
               "LOOKUPS\t%llu\nLISTS_READ\t%llu\nPOSTINGS_READ\t%llu\nCANDIDATES\t%llu\n",
               static_cast<int>(length), line, count, milliseconds,
               static_cast<unsigned long long>(stats.query_tokens), static_cast<unsigned long long>(stats.unique_terms),
               static_cast<unsigned long long>(stats.dictionary_lookups), static_cast<unsigned long long>(stats.lists_read),
               static_cast<unsigned long long>(stats.postings_read), static_cast<unsigned long long>(stats.candidates));
        for (size_t i = 0; i < count; i++) {
            index.title(hits[i].doc, title, sizeof title);
            index.url(hits[i].doc, url, sizeof url);
            index.source(hits[i].doc, source, sizeof source);
            printf("DOC\t%zu\t%u\t%.12f\t%s\t%s\t%s\n",
                   i + 1, hits[i].doc, hits[i].score, source, title, url);
        }
        printf("END\n");
    }
    return 0;
}

static int command_benchmark(int argc, char** argv) {
    Index index;
    if (!open_index(index, argc, argv)) return 1;
    const char* queries = argument(argc, argv, "--queries");
    if (!queries) return usage();
    LineReader input(queries);
    if (!input.ok()) { fprintf(stderr, "error: не удалось открыть %s\n", queries); return 1; }
    int repeat = atoi(argument(argc, argv, "--repeat", "5"));
    if (repeat < 1) repeat = 1;
    size_t k = parse_k(argc, argv);
    Vec<Hit> hits;
    hits.resize(k);
    printf("query\tresults\tavg_ms\tmin_ms\tpostings_read\tcandidates\n");
    const char* line;
    size_t length, query_count = 0;
    double total = 0.0;
    while (input.next(line, length)) {
        if (length == 0 || line[0] == '#') continue;
        double sum = 0.0, minimum = 1e100;
        size_t count = 0;
        SearchStats stats;
        for (int r = 0; r < repeat; r++) {
            double started = now_seconds();
            count = index.search(line, length, k, hits.data(), &stats);
            double ms = (now_seconds() - started) * 1000.0;
            sum += ms;
            if (ms < minimum) minimum = ms;
        }
        double average = sum / repeat;
        printf("%.*s\t%zu\t%.6f\t%.6f\t%llu\t%llu\n", static_cast<int>(length), line, count,
               average, minimum, static_cast<unsigned long long>(stats.postings_read),
               static_cast<unsigned long long>(stats.candidates));
        total += average;
        query_count++;
    }
    fprintf(stderr, "queries=%zu mean_ms=%.6f repeat=%d k=%zu\n", query_count,
            query_count ? total / query_count : 0.0, repeat, k);
    return 0;
}

static int command_serve(int argc, char** argv) {
    Index index;
    if (!open_index(index, argc, argv)) return 1;
    int port = atoi(argument(argc, argv, "--port", "8080")), actual = 0;
    int listener = listen_http(argument(argc, argv, "--host", "127.0.0.1"), port, &actual);
    if (listener < 0) { fprintf(stderr, "error: не удалось открыть порт\n"); return 1; }
    fprintf(stderr, "Сервер запущен: http://127.0.0.1:%d/\n", actual);
    serve(index, listener);
    close(listener);
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    if (!strcmp(argv[1], "build")) return command_build(argc, argv);
    if (!strcmp(argv[1], "norms")) {
        const char* directory = argument(argc, argv, "--index");
        return directory ? command_norms(directory, argument(argc, argv, "--out")) : usage();
    }
    if (!strcmp(argv[1], "search")) return command_search(argc, argv);
    if (!strcmp(argv[1], "benchmark")) return command_benchmark(argc, argv);
    if (!strcmp(argv[1], "serve")) return command_serve(argc, argv);
    return usage();
}
