// ЛР №10: построение позиционного индекса, цитатный и координатный поиск.
#include <cerrno>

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
        "  lr10 build     --corpus F --out DIR [--stem 0|1] [--max-docs N] [--block-coordinates N]\n"
        "  lr10 search    --index DIR [--limit N] [--no-stats] [--ignore-positions] < queries.txt\n"
        "  lr10 benchmark --index DIR --queries F [--repeat N]\n"
        "  lr10 stats     --index DIR\n"
        "  lr10 verify    --index DIR [--sample N]\n"
        "  lr10 serve     --index DIR [--host 127.0.0.1] [--port 8080]\n");
    return 1;
}

static bool open_index(PositionalIndexReader& index, int argc, char** argv) {
    const char* directory = argument(argc, argv, "--index", nullptr);
    if (!directory) {
        fprintf(stderr, "error: укажите --index DIR\n");
        return false;
    }
    if (!index.open(directory)) {
        fprintf(stderr, "error: не удалось открыть позиционный индекс в %s\n", directory);
        return false;
    }
    return true;
}

static int command_build(int argc, char** argv) {
    const char* corpus = argument(argc, argv, "--corpus", nullptr);
    const char* output = argument(argc, argv, "--out", nullptr);
    if (!corpus || !output) return usage();
    bool stem = atoi(argument(argc, argv, "--stem", "1")) != 0;
    uint64_t max_docs = strtoull(argument(argc, argv, "--max-docs", "0"), nullptr, 10);
    size_t block = static_cast<size_t>(
        strtoull(argument(argc, argv, "--block-coordinates", "5000000"), nullptr, 10));
    double started = now_seconds();
    BuildStats stats;
    if (!build_positional_index(corpus, output, stem, max_docs, block, &stats)) {
        fprintf(stderr, "error: не удалось прочитать корпус или создать индекс: %s\n", strerror(errno));
        return 1;
    }
    printf("format\tpositional-v2\nstem\t%d\ndocs\t%llu\ntokens\t%llu\nterms\t%llu\n"
           "coordinates\t%llu\nblocks\t%llu\npost_bytes\t%llu\nmerge_sec\t%.6f\nbuild_sec\t%.6f\n",
           stem ? 1 : 0,
           static_cast<unsigned long long>(stats.docs),
           static_cast<unsigned long long>(stats.tokens),
           static_cast<unsigned long long>(stats.terms),
           static_cast<unsigned long long>(stats.coordinates),
           static_cast<unsigned long long>(stats.blocks),
           static_cast<unsigned long long>(stats.index_bytes),
           stats.merge_sec, now_seconds() - started);
    return 0;
}

static bool execute_and_print(const PositionalIndexReader& index, const char* query, size_t length,
                              size_t limit, bool print_stats, bool ignore_positions) {
    Vec<SearchMatch> matches;
    QueryError error;
    SearchStats stats;
    double started = now_seconds();
    bool ok = phrase_search(index, query, length, matches, error, stats, ignore_positions);
    double milliseconds = (now_seconds() - started) * 1000.0;
    printf("QUERY\t");
    fwrite(query, 1, length, stdout);
    putchar('\n');
    if (!ok) {
        printf("STATUS\tERROR\nERROR_CODE\t%d\nERROR_POSITION\t%zu\nERROR\t%s\nEND\n",
               static_cast<int>(error.code), error.position + 1, error.message);
        return false;
    }
    printf("STATUS\tOK\nMATCHES\t%zu\n", matches.size());
    if (print_stats) {
        printf("TIME_MS\t%.6f\nLOOKUPS\t%llu\nLISTS_READ\t%llu\nBYTES_READ\t%llu\nCANDIDATES\t%llu\n"
               "POSITION_COMPARISONS\t%llu\n",
               milliseconds,
               static_cast<unsigned long long>(stats.dictionary_lookups),
               static_cast<unsigned long long>(stats.lists_read),
               static_cast<unsigned long long>(stats.compressed_bytes_read),
               static_cast<unsigned long long>(stats.candidate_docs),
               static_cast<unsigned long long>(stats.position_comparisons));
    }
    size_t shown = matches.size() < limit ? matches.size() : limit;
    char title[2048], url[4096], source[128];
    for (size_t i = 0; i < shown; i++) {
        index.title(matches[i].doc, title, sizeof title);
        index.url(matches[i].doc, url, sizeof url);
        index.source(matches[i].doc, source, sizeof source);
        printf("DOC\t%u\t%.8f\t%u\t%u\t%u\t%s\t%s\t%s\n",
               matches[i].doc, matches[i].score, matches[i].first_position,
               matches[i].span + 1, matches[i].occurrences, source, url, title);
    }
    if (shown < matches.size()) printf("TRUNCATED\t%zu\n", matches.size() - shown);
    printf("END\n");
    return true;
}

static int command_search(int argc, char** argv) {
    PositionalIndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    long parsed_limit = atol(argument(argc, argv, "--limit", "20"));
    size_t limit = parsed_limit < 0 ? 0 : (parsed_limit == 0 ? static_cast<size_t>(-1)
                                                               : static_cast<size_t>(parsed_limit));
    LineReader input("/dev/stdin");
    const char* line;
    size_t length;
    bool all_ok = true;
    while (input.next(line, length)) {
        if (!length) continue;
        if (!execute_and_print(index, line, length, limit, !has_flag(argc, argv, "--no-stats"),
                               has_flag(argc, argv, "--ignore-positions")))
            all_ok = false;
    }
    return all_ok ? 0 : 2;
}

static int command_benchmark(int argc, char** argv) {
    PositionalIndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    const char* query_file = argument(argc, argv, "--queries", nullptr);
    if (!query_file) return usage();
    int repeat = atoi(argument(argc, argv, "--repeat", "10"));
    if (repeat < 1) repeat = 1;
    LineReader input(query_file);
    if (!input.ok()) {
        fprintf(stderr, "error: не удалось открыть %s\n", query_file);
        return 1;
    }
    printf("query\tmatches\tavg_ms\tmin_ms\tcandidates\tposition_comparisons\tstatus\n");
    const char* line;
    size_t length, query_count = 0;
    double total = 0.0;
    while (input.next(line, length)) {
        if (!length || line[0] == '#') continue;
        double sum = 0.0, minimum = 1e100;
        size_t match_count = 0;
        SearchStats final_stats;
        QueryError final_error;
        bool ok = true;
        for (int run = 0; run < repeat; run++) {
            Vec<SearchMatch> matches;
            SearchStats stats;
            QueryError error;
            double started = now_seconds();
            if (!phrase_search(index, line, length, matches, error, stats)) {
                ok = false;
                final_error = error;
                break;
            }
            double milliseconds = (now_seconds() - started) * 1000.0;
            if (milliseconds < minimum) minimum = milliseconds;
            sum += milliseconds;
            match_count = matches.size();
            final_stats = stats;
        }
        fwrite(line, 1, length, stdout);
        if (ok) {
            double average = sum / repeat;
            printf("\t%zu\t%.6f\t%.6f\t%llu\t%llu\tOK\n", match_count, average, minimum,
                   static_cast<unsigned long long>(final_stats.candidate_docs),
                   static_cast<unsigned long long>(final_stats.position_comparisons));
            total += average;
            query_count++;
        } else {
            printf("\t0\t0\t0\t0\t0\tERROR: %s\n", final_error.message);
        }
    }
    fprintf(stderr, "queries=%zu mean_ms=%.6f repeat=%d\n", query_count,
            query_count ? total / query_count : 0.0, repeat);
    return 0;
}

static int command_stats(int argc, char** argv) {
    PositionalIndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    double bytes_per_coordinate = index.coordinates()
        ? static_cast<double>(index.posting_bytes()) / index.coordinates() : 0.0;
    printf("format\tpositional-v2\ndocs\t%llu\ntokens\t%llu\nterms\t%llu\ncoordinates\t%llu\n"
           "stem\t%d\npost_bytes\t%llu\nbytes_per_coordinate\t%.6f\n",
           static_cast<unsigned long long>(index.ndocs()),
           static_cast<unsigned long long>(index.ntokens()),
           static_cast<unsigned long long>(index.nterms()),
           static_cast<unsigned long long>(index.coordinates()), index.stemmed() ? 1 : 0,
           static_cast<unsigned long long>(index.posting_bytes()), bytes_per_coordinate);
    return 0;
}

static int command_verify(int argc, char** argv) {
    PositionalIndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    uint64_t requested = strtoull(argument(argc, argv, "--sample", "0"), nullptr, 10);
    uint64_t checks = requested && requested < index.nterms() ? requested : index.nterms();
    uint64_t step = checks ? index.nterms() / checks : 1;
    if (!step) step = 1;
    uint64_t verified = 0, positions = 0;
    for (uint64_t entry = 0; entry < index.nterms() && verified < checks; entry += step) {
        PositionalList list;
        if (!index.read_postings(static_cast<size_t>(entry), list)) {
            fprintf(stderr, "FAIL term=%llu: координатный блок повреждён\n",
                    static_cast<unsigned long long>(entry));
            return 2;
        }
        if (list.docs.size() != index.df(static_cast<size_t>(entry)) ||
            list.positions.size() != index.cf(static_cast<size_t>(entry))) {
            fprintf(stderr, "FAIL term=%llu: df/cf не совпадают\n",
                    static_cast<unsigned long long>(entry));
            return 2;
        }
        for (size_t i = 1; i < list.docs.size(); i++) {
            if (list.docs[i] <= list.docs[i - 1]) {
                fprintf(stderr, "FAIL term=%llu: docID не возрастают\n",
                        static_cast<unsigned long long>(entry));
                return 2;
            }
        }
        for (size_t i = 0; i < list.docs.size(); i++) {
            for (uint64_t j = list.offsets[i] + 1; j < list.offsets[i + 1]; j++) {
                if (list.positions[static_cast<size_t>(j)] <= list.positions[static_cast<size_t>(j - 1)]) {
                    fprintf(stderr, "FAIL term=%llu: позиции не возрастают\n",
                            static_cast<unsigned long long>(entry));
                    return 2;
                }
            }
        }
        positions += list.positions.size();
        verified++;
    }
    printf("STATUS\tOK\nTERMS_VERIFIED\t%llu\nPOSITIONS_DECODED\t%llu\n",
           static_cast<unsigned long long>(verified), static_cast<unsigned long long>(positions));
    return 0;
}

static int command_serve(int argc, char** argv) {
    PositionalIndexReader index;
    if (!open_index(index, argc, argv)) return 1;
    const char* host = argument(argc, argv, "--host", "127.0.0.1");
    int port = atoi(argument(argc, argv, "--port", "8080"));
    int actual_port = 0;
    int descriptor = listen_http(host, port, &actual_port);
    if (descriptor < 0) {
        fprintf(stderr, "error: не удалось открыть %s:%d: %s\n", host, port, strerror(errno));
        return 1;
    }
    printf("http://%s:%d/\n", host, actual_port);
    fflush(stdout);
    int max_requests = atoi(argument(argc, argv, "--max-requests", "0"));
    serve_search(descriptor, index, max_requests);
    close(descriptor);
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    if (!strcmp(argv[1], "build")) return command_build(argc, argv);
    if (!strcmp(argv[1], "search")) return command_search(argc, argv);
    if (!strcmp(argv[1], "benchmark")) return command_benchmark(argc, argv);
    if (!strcmp(argv[1], "stats")) return command_stats(argc, argv);
    if (!strcmp(argv[1], "verify")) return command_verify(argc, argv);
    if (!strcmp(argv[1], "serve")) return command_serve(argc, argv);
    return usage();
}
