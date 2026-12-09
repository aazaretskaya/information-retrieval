// lr12 — ускорение булева пересечения skip-указателями.
//
//   lr12 build     --corpus F --out DIR [--stem 0|1] [--algo spimi|bsbi]
//   lr12 augment   --index DIR
//   lr12 verify    --index DIR
//   lr12 stats     --index DIR
//   lr12 search    --index DIR [--mode skip|linear] [--limit N] < queries.txt
//   lr12 benchmark --index DIR --queries F [--mode compare|skip|linear] [--repeat N]
//   lr12 serve     --index DIR [--host 127.0.0.1] [--port 8080]
#include <cerrno>
#include <sys/stat.h>
#include "augment.h"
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
        "  lr12 build     --corpus F --out DIR [--stem 0|1] [--algo spimi|bsbi] [--max-docs N]\n"
        "  lr12 augment   --index DIR\n"
        "  lr12 verify    --index DIR\n"
        "  lr12 stats     --index DIR\n"
        "  lr12 search    --index DIR [--mode skip|linear] [--limit N] [--no-stats] < queries.txt\n"
        "  lr12 benchmark --index DIR --queries F [--mode compare|skip|linear] [--repeat N]\n"
        "  lr12 serve     --index DIR [--host H] [--port P]\n");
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

static bool selected_mode(int argc, char** argv, SearchMode& mode) {
    const char* value = argument(argc, argv, "--mode", "skip");
    if (parse_search_mode(value, mode)) return true;
    fprintf(stderr, "error: --mode должен быть skip или linear\n");
    return false;
}

static void print_augment(const AugmentStats& stats) {
    printf("skip_terms\t%llu\npostings\t%llu\nskip_links\t%llu\nlists_with_skips\t%llu\n"
           "skip_bytes\t%llu\naugment_sec\t%.6f\n",
           static_cast<unsigned long long>(stats.terms),
           static_cast<unsigned long long>(stats.postings),
           static_cast<unsigned long long>(stats.links),
           static_cast<unsigned long long>(stats.lists_with_skips),
           static_cast<unsigned long long>(stats.skip_bytes), stats.seconds);
}

static int command_build(int argc, char** argv) {
    const char* corpus = argument(argc, argv, "--corpus", nullptr);
    const char* output = argument(argc, argv, "--out", nullptr);
    if (!corpus || !output) return usage();
    if (!ensure_directory(output)) {
        fprintf(stderr, "error: не удалось создать каталог %s: %s\n", output, strerror(errno));
        return 1;
    }
    Algo algo;
    if (!parse_algo(argument(argc, argv, "--algo", "spimi"), algo)) {
        fprintf(stderr, "error: --algo должен быть spimi или bsbi\n");
        return 1;
    }
    bool stem = atoi(argument(argc, argv, "--stem", "1")) != 0;
    uint64_t max_docs = strtoull(argument(argc, argv, "--max-docs", "0"), nullptr, 10);
    size_t block = static_cast<size_t>(strtoull(argument(argc, argv, "--block-postings", "20000000"), nullptr, 10));
    char path[1100];
    join_path(path, sizeof path, output, "skips.off"); remove(path);
    join_path(path, sizeof path, output, "skips.bin"); remove(path);
    double started = now_seconds();
    BuildStats stats;
    if (!build_index(corpus, output, stem, algo, max_docs, block, &stats)) {
        fprintf(stderr, "error: не удалось прочитать корпус или записать индекс\n");
        return 1;
    }
    AugmentStats skips;
    if (!augment_index(output, skips)) {
        fprintf(stderr, "error: основной индекс построен, но skip-файлы создать не удалось\n");
        return 1;
    }
    printf("algo\t%s\nstem\t%d\ndocs\t%llu\ntokens\t%llu\nterms\t%llu\npostings\t%llu\nblocks\t%llu\n"
           "merge_sec\t%.6f\nbuild_sec\t%.6f\n",
           algo_name(algo), stem ? 1 : 0, static_cast<unsigned long long>(stats.docs),
           static_cast<unsigned long long>(stats.tokens), static_cast<unsigned long long>(stats.terms),
           static_cast<unsigned long long>(stats.postings), static_cast<unsigned long long>(stats.blocks),
           stats.merge_sec, now_seconds() - started);
    print_augment(skips);
    return 0;
}

static int command_augment(int argc, char** argv) {
    const char* dir = argument(argc, argv, "--index", nullptr);
    if (!dir) return usage();
    AugmentStats stats;
    if (!augment_index(dir, stats)) {
        fprintf(stderr, "error: не удалось построить skip-файлы для %s\n", dir);
        return 1;
    }
    print_augment(stats);
    return 0;
}

static int command_verify(int argc, char** argv) {
    IndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    char message[256];
    bool ok = verify_skip_index(index, message, sizeof message);
    printf("%s\n", message);
    return ok ? 0 : 1;
}

static int command_stats(int argc, char** argv) {
    IndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    printf("documents\t%llu\nterms\t%llu\npostings\t%llu\npostings_bytes\t%llu\n"
           "has_skip_files\t%d\nskip_links\t%llu\nstem\t%d\n",
           static_cast<unsigned long long>(index.ndocs()),
           static_cast<unsigned long long>(index.nterms()),
           static_cast<unsigned long long>(index.npostings()),
           static_cast<unsigned long long>(index.post_bytes()), index.has_skips() ? 1 : 0,
           static_cast<unsigned long long>(index.skip_links()), index.stemmed() ? 1 : 0);
    return 0;
}

static void print_query(const char* query, size_t size) {
    printf("QUERY\t");
    fwrite(query, 1, size, stdout);
    putchar('\n');
}

static bool execute_and_print(const IndexReader& index, const char* query, size_t size,
                              size_t limit, bool print_stats, SearchMode mode) {
    Vec<uint32_t> docs;
    QueryError error;
    QueryStats stats;
    double started = now_seconds();
    bool ok = boolean_search(index, query, size, docs, error, stats, mode);
    double elapsed_ms = (now_seconds() - started) * 1000.0;
    print_query(query, size);
    if (!ok) {
        printf("STATUS\tERROR\nERROR_CODE\t%d\nERROR_POSITION\t%zu\nERROR\t%s\nEND\n",
               static_cast<int>(error.code), error.position + 1, error.message);
        return false;
    }
    printf("STATUS\tOK\nMODE\t%s\nMATCHES\t%zu\n", search_mode_name(mode), docs.size());
    if (print_stats) {
        printf("TIME_MS\t%.6f\nLOOKUPS\t%llu\nLISTS_READ\t%llu\nPOSTINGS_READ\t%llu\nMERGES\t%llu\n"
               "COMPARISONS\t%llu\nLINEAR_STEPS\t%llu\nSKIP_CHECKS\t%llu\nSKIPS_TAKEN\t%llu\n"
               "POSTINGS_SKIPPED\t%llu\nSKIP_LINKS_READ\t%llu\n",
               elapsed_ms, static_cast<unsigned long long>(stats.dictionary_lookups),
               static_cast<unsigned long long>(stats.lists_read),
               static_cast<unsigned long long>(stats.postings_read),
               static_cast<unsigned long long>(stats.merge_operations),
               static_cast<unsigned long long>(stats.comparisons),
               static_cast<unsigned long long>(stats.linear_steps),
               static_cast<unsigned long long>(stats.skip_checks),
               static_cast<unsigned long long>(stats.skips_taken),
               static_cast<unsigned long long>(stats.postings_skipped),
               static_cast<unsigned long long>(stats.skip_links_read));
    }
    char title[2048], url[4096], source[128];
    size_t show = docs.size() < limit ? docs.size() : limit;
    for (size_t i = 0; i < show; i++) {
        index.title(docs[i], title, sizeof title);
        index.url(docs[i], url, sizeof url);
        index.source(docs[i], source, sizeof source);
        printf("DOC\t%u\t%s\t%s\t%s\n", docs[i], source, url, title);
    }
    if (show < docs.size()) printf("TRUNCATED\t%zu\n", docs.size() - show);
    printf("END\n");
    return true;
}

static int command_search(int argc, char** argv) {
    IndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    SearchMode mode;
    if (!selected_mode(argc, argv, mode)) return 1;
    long parsed_limit = atol(argument(argc, argv, "--limit", "20"));
    size_t limit = parsed_limit < 0 ? 0 : (parsed_limit == 0 ? static_cast<size_t>(-1) : static_cast<size_t>(parsed_limit));
    LineReader input("/dev/stdin");
    const char* line;
    size_t size;
    bool all_ok = true;
    while (input.next(line, size)) {
        if (size == 0) continue;
        if (!execute_and_print(index, line, size, limit, !has_flag(argc, argv, "--no-stats"), mode)) all_ok = false;
    }
    return all_ok ? 0 : 2;
}

static bool benchmark_one(const IndexReader& index, const char* query, size_t size, int repeat,
                          SearchMode mode, double& average, double& minimum, size_t& matches,
                          QueryStats& last_stats, QueryError& last_error) {
    // Один нетаймируемый прогон устраняет преимущество режима, запущенного вторым,
    // из-за уже прогретого файлового кэша.
    {
        Vec<uint32_t> warm_docs;
        QueryStats warm_stats;
        QueryError warm_error;
        if (!boolean_search(index, query, size, warm_docs, warm_error, warm_stats, mode)) {
            last_error = warm_error;
            return false;
        }
    }
    double sum = 0.0;
    minimum = 1e100;
    for (int r = 0; r < repeat; r++) {
        Vec<uint32_t> docs;
        QueryStats stats;
        QueryError error;
        double started = now_seconds();
        bool ok = boolean_search(index, query, size, docs, error, stats, mode);
        double ms = (now_seconds() - started) * 1000.0;
        if (!ok) { last_error = error; return false; }
        if (ms < minimum) minimum = ms;
        sum += ms;
        matches = docs.size();
        last_stats = stats;
    }
    average = sum / repeat;
    return true;
}

static void benchmark_row(const char* query, size_t size, SearchMode mode, size_t matches,
                          double average, double minimum, const QueryStats& stats) {
    fwrite(query, 1, size, stdout);
    printf("\t%s\t%zu\t%.6f\t%.6f\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\tOK\n",
           search_mode_name(mode), matches, average, minimum,
           static_cast<unsigned long long>(stats.postings_read),
           static_cast<unsigned long long>(stats.comparisons),
           static_cast<unsigned long long>(stats.linear_steps),
           static_cast<unsigned long long>(stats.skip_checks),
           static_cast<unsigned long long>(stats.skips_taken),
           static_cast<unsigned long long>(stats.postings_skipped));
}

static int command_benchmark(int argc, char** argv) {
    IndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    const char* query_file = argument(argc, argv, "--queries", nullptr);
    if (!query_file) return usage();
    int repeat = atoi(argument(argc, argv, "--repeat", "5"));
    if (repeat < 1) repeat = 1;
    const char* mode_value = argument(argc, argv, "--mode", "compare");
    bool compare = !strcmp(mode_value, "compare");
    SearchMode single_mode = SEARCH_SKIPS;
    if (!compare && !parse_search_mode(mode_value, single_mode)) {
        fprintf(stderr, "error: --mode должен быть compare, skip или linear\n");
        return 1;
    }
    LineReader input(query_file);
    if (!input.ok()) { fprintf(stderr, "error: не удалось открыть %s\n", query_file); return 1; }
    printf("query\tmode\tmatches\tavg_ms\tmin_ms\tpostings_read\tcomparisons\tlinear_steps\t"
           "skip_checks\tskips_taken\tpostings_skipped\tstatus\n");
    const char* line;
    size_t size;
    size_t rows = 0;
    double total = 0.0;
    while (input.next(line, size)) {
        if (size == 0 || line[0] == '#') continue;
        SearchMode modes[2] = {SEARCH_LINEAR, SEARCH_SKIPS};
        int count = compare ? 2 : 1;
        if (!compare) modes[0] = single_mode;
        for (int m = 0; m < count; m++) {
            double average = 0.0, minimum = 0.0;
            size_t matches = 0;
            QueryStats stats;
            QueryError error;
            if (benchmark_one(index, line, size, repeat, modes[m], average, minimum, matches, stats, error)) {
                benchmark_row(line, size, modes[m], matches, average, minimum, stats);
                total += average;
                rows++;
            } else {
                fwrite(line, 1, size, stdout);
                printf("\t%s\t0\t0\t0\t0\t0\t0\t0\t0\t0\tERROR: %s\n",
                       search_mode_name(modes[m]), error.message);
            }
        }
    }
    fprintf(stderr, "rows=%zu mean_ms=%.6f repeat=%d skip_files=%d\n",
            rows, rows ? total / rows : 0.0, repeat, index.has_skips() ? 1 : 0);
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
    if (!strcmp(argv[1], "augment")) return command_augment(argc, argv);
    if (!strcmp(argv[1], "verify")) return command_verify(argc, argv);
    if (!strcmp(argv[1], "stats")) return command_stats(argc, argv);
    if (!strcmp(argv[1], "search")) return command_search(argc, argv);
    if (!strcmp(argv[1], "benchmark")) return command_benchmark(argc, argv);
    if (!strcmp(argv[1], "serve")) return command_serve(argc, argv);
    return usage();
}
