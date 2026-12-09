// lr8 — построение совместимого индекса и булев поиск.
//
//   lr8 build     --corpus F --out DIR [--stem 0|1] [--algo spimi|bsbi]
//   lr8 search    --index DIR [--limit N] < queries.txt
//   lr8 benchmark --index DIR --queries F [--repeat N]
//   lr8 serve     --index DIR [--host 127.0.0.1] [--port 8080]
#include <cerrno>
#include <sys/stat.h>
#include "index_builder.h"
#include "web.h"

using namespace lab;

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
        "  lr8 build     --corpus F --out DIR [--stem 0|1] [--algo spimi|bsbi] [--max-docs N] [--block-postings N]\n"
        "  lr8 search    --index DIR [--limit N] [--no-stats] < queries.txt\n"
        "  lr8 benchmark --index DIR --queries F [--repeat N]\n"
        "  lr8 serve     --index DIR [--host H] [--port P]\n");
    return 1;
}

static bool open_index(IndexReader& index, int argc, char** argv) {
    const char* dir = argument(argc, argv, "--index", nullptr);
    if (!dir) { fprintf(stderr, "error: укажите --index DIR\n"); return false; }
    if (!index.open(dir)) { fprintf(stderr, "error: не удалось открыть индекс в %s\n", dir); return false; }
    return true;
}

static bool ensure_directory(const char* path) {
    struct stat st;
    if (stat(path, &st) == 0) return S_ISDIR(st.st_mode);
    return mkdir(path, 0755) == 0;
}

static int command_build(int argc, char** argv) {
    const char* corpus = argument(argc, argv, "--corpus", nullptr);
    const char* output = argument(argc, argv, "--out", nullptr);
    if (!corpus || !output) return usage();
    if (!ensure_directory(output)) { fprintf(stderr, "error: не удалось создать каталог %s: %s\n", output, strerror(errno)); return 1; }
    Algo algo;
    if (!parse_algo(argument(argc, argv, "--algo", "spimi"), algo)) {
        fprintf(stderr, "error: --algo должен быть spimi или bsbi\n");
        return 1;
    }
    bool stem = atoi(argument(argc, argv, "--stem", "1")) != 0;
    uint64_t max_docs = strtoull(argument(argc, argv, "--max-docs", "0"), nullptr, 10);
    size_t block = static_cast<size_t>(strtoull(argument(argc, argv, "--block-postings", "20000000"), nullptr, 10));
    double started = now_seconds();
    BuildStats stats;
    if (!build_index(corpus, output, stem, algo, max_docs, block, &stats)) {
        fprintf(stderr, "error: не удалось прочитать корпус или записать индекс\n");
        return 1;
    }
    printf("algo\t%s\nstem\t%d\ndocs\t%llu\ntokens\t%llu\nterms\t%llu\npostings\t%llu\nblocks\t%llu\n"
           "merge_sec\t%.6f\nbuild_sec\t%.6f\n",
           algo_name(algo), stem ? 1 : 0, static_cast<unsigned long long>(stats.docs),
           static_cast<unsigned long long>(stats.tokens), static_cast<unsigned long long>(stats.terms),
           static_cast<unsigned long long>(stats.postings), static_cast<unsigned long long>(stats.blocks),
           stats.merge_sec, now_seconds() - started);
    return 0;
}

static void print_query(const char* query, size_t size) {
    printf("QUERY\t");
    fwrite(query, 1, size, stdout);
    putchar('\n');
}

static bool execute_and_print(const IndexReader& index, const char* query, size_t size,
                              size_t limit, bool print_stats) {
    Vec<uint32_t> docs;
    QueryError error;
    QueryStats stats;
    double started = now_seconds();
    bool ok = boolean_search(index, query, size, docs, error, stats);
    double elapsed_ms = (now_seconds() - started) * 1000.0;
    print_query(query, size);
    if (!ok) {
        printf("STATUS\tERROR\nERROR_CODE\t%d\nERROR_POSITION\t%zu\nERROR\t%s\nEND\n",
               static_cast<int>(error.code), error.position + 1, error.message);
        return false;
    }
    printf("STATUS\tOK\nMATCHES\t%zu\n", docs.size());
    if (print_stats) {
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
    const char* line;
    size_t size;
    bool all_ok = true;
    while (input.next(line, size)) {
        if (size == 0) continue;
        if (!execute_and_print(index, line, size, limit, !has_flag(argc, argv, "--no-stats"))) all_ok = false;
    }
    return all_ok ? 0 : 2;
}

static int command_benchmark(int argc, char** argv) {
    IndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    const char* query_file = argument(argc, argv, "--queries", nullptr);
    if (!query_file) return usage();
    int repeat = atoi(argument(argc, argv, "--repeat", "5"));
    if (repeat < 1) repeat = 1;
    LineReader input(query_file);
    if (!input.ok()) { fprintf(stderr, "error: не удалось открыть %s\n", query_file); return 1; }
    printf("query\tmatches\tavg_ms\tmin_ms\tlookups\tlists_read\tpostings_read\tstatus\n");
    const char* line;
    size_t size;
    size_t query_count = 0;
    double total = 0.0;
    while (input.next(line, size)) {
        if (size == 0 || line[0] == '#') continue;
        double sum = 0.0, minimum = 1e100;
        size_t matches = 0;
        QueryStats last_stats;
        QueryError last_error;
        bool ok = true;
        for (int r = 0; r < repeat; r++) {
            Vec<uint32_t> docs;
            QueryStats stats;
            QueryError error;
            double started = now_seconds();
            bool one_ok = boolean_search(index, line, size, docs, error, stats);
            double ms = (now_seconds() - started) * 1000.0;
            if (!one_ok) { ok = false; last_error = error; break; }
            if (ms < minimum) minimum = ms;
            sum += ms;
            matches = docs.size();
            last_stats = stats;
        }
        fwrite(line, 1, size, stdout);
        if (ok) {
            double average = sum / repeat;
            printf("\t%zu\t%.6f\t%.6f\t%llu\t%llu\t%llu\tOK\n", matches, average, minimum,
                   static_cast<unsigned long long>(last_stats.dictionary_lookups),
                   static_cast<unsigned long long>(last_stats.lists_read),
                   static_cast<unsigned long long>(last_stats.postings_read));
            total += average;
            query_count++;
        } else {
            printf("\t0\t0\t0\t0\t0\t0\tERROR: %s\n", last_error.message);
        }
    }
    fprintf(stderr, "queries=%zu mean_ms=%.6f repeat=%d\n", query_count, query_count ? total / query_count : 0.0, repeat);
    return 0;
}

static int command_serve(int argc, char** argv) {
    IndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    int port = atoi(argument(argc, argv, "--port", "8080"));
    int actual = 0;
    int fd = listen_http(argument(argc, argv, "--host", "127.0.0.1"), port, &actual);
    if (fd < 0) { fprintf(stderr, "error: не удалось открыть порт %d: %s\n", port, strerror(errno)); return 1; }
    fprintf(stderr, "Сервер запущен: http://127.0.0.1:%d/\n", actual);
    serve_search(fd, index, 0);
    close(fd);
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    if (!strcmp(argv[1], "build")) return command_build(argc, argv);
    if (!strcmp(argv[1], "search")) return command_search(argc, argv);
    if (!strcmp(argv[1], "benchmark")) return command_benchmark(argc, argv);
    if (!strcmp(argv[1], "serve")) return command_serve(argc, argv);
    return usage();
}
