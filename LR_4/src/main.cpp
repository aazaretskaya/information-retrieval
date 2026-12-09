// lr4 — сравнение поиска по словоформам и леммам.
#include "eval.h"
#include "stats.h"
#include "web.h"

using namespace lab;

static const char* arg(int argc, char** argv, const char* name, const char* def) {
    for (int i = 2; i + 1 < argc; i++) if (!strcmp(argv[i], name)) return argv[i + 1];
    return def;
}
static int usage() {
    fprintf(stderr,
        "usage:\n"
        "  lr4 stats  --corpus F --lemma-dict D [--max-docs N] [--zipf PREFIX]\n"
        "  lr4 build  --corpus F --out DIR --mode raw|stem|lemma [--lemma-dict D] [--max-docs N]\n"
        "  lr4 search [--raw DIR] [--stem DIR] [--lemma DIR] [--lemma-dict D] [--mode raw|stem|lemma] [--k 10]\n"
        "  lr4 serve  [--raw DIR] [--stem DIR] [--lemma DIR] [--lemma-dict D] [--mode M] [--host H] [--port P]\n"
        "  lr4 eval   --queries Q --qrels R [--raw DIR] [--stem DIR] [--lemma DIR] --lemma-dict D [--k 10]\n"
        "  lr4 pool   --queries Q [--raw DIR] [--stem DIR] [--lemma DIR] --lemma-dict D [--depth 20]\n");
    return 1;
}

static bool load_lemmatizer(int argc, char** argv, Lemmatizer& l, bool required) {
    const char* path = arg(argc, argv, "--lemma-dict", nullptr);
    if (!path) {
        if (required) fprintf(stderr, "error: need --lemma-dict FILE\n");
        return !required;
    }
    if (!l.open(path)) { fprintf(stderr, "error: cannot load lemma dictionary\n"); return false; }
    return true;
}
static bool open_engine(Engine& e, Lemmatizer& l, int argc, char** argv) {
    const char* raw = arg(argc, argv, "--raw", nullptr);
    const char* stem = arg(argc, argv, "--stem", nullptr);
    const char* lemma = arg(argc, argv, "--lemma", nullptr);
    if (!raw && !stem && !lemma) { fprintf(stderr, "error: need --raw, --stem and/or --lemma index\n"); return false; }
    if (!load_lemmatizer(argc, argv, l, lemma != nullptr)) return false;
    if (!e.open(raw, stem, lemma, l.loaded() ? &l : nullptr)) { fprintf(stderr, "error: cannot open index\n"); return false; }
    return true;
}
static bool pick_mode(Engine& e, int argc, char** argv, Mode& m) {
    const char* s = arg(argc, argv, "--mode", nullptr);
    if (s) { if (!parse_mode(s, m)) { fprintf(stderr, "error: bad --mode\n"); return false; } }
    else m = e.has(MODE_LEMMA) ? MODE_LEMMA : (e.has(MODE_STEM) ? MODE_STEM : MODE_RAW);
    if (!e.has(m)) { fprintf(stderr, "error: mode %s needs the corresponding index\n", mode_name(m)); return false; }
    return true;
}

static int cmd_stats(int argc, char** argv) {
    const char* corpus = arg(argc, argv, "--corpus", nullptr); if (!corpus) return usage();
    Lemmatizer l; if (!load_lemmatizer(argc, argv, l, true)) return 1;
    CorpusStats st;
    if (!compute_stats(corpus, &l, strtoull(arg(argc, argv, "--max-docs", "0"), nullptr, 10),
                       arg(argc, argv, "--zipf", nullptr), st)) {
        fprintf(stderr, "error: cannot compute corpus statistics\n"); return 1;
    }
    print_stats(st); return 0;
}
static int cmd_build(int argc, char** argv) {
    const char* corpus = arg(argc, argv, "--corpus", nullptr);
    const char* out = arg(argc, argv, "--out", nullptr);
    const char* ms = arg(argc, argv, "--mode", nullptr);
    Mode mode; if (!corpus || !out || !ms || !parse_mode(ms, mode)) return usage();
    Lemmatizer l; if (!load_lemmatizer(argc, argv, l, mode == MODE_LEMMA)) return 1;
    BuildStats bs; double t0 = now_seconds();
    if (!build_index(corpus, out, mode, l.loaded() ? &l : nullptr,
                     strtoull(arg(argc, argv, "--max-docs", "0"), nullptr, 10),
                     static_cast<size_t>(strtoull(arg(argc, argv, "--block-postings", "20000000"), nullptr, 10)), &bs)) {
        fprintf(stderr, "error: cannot build index\n"); return 1;
    }
    printf("mode\t%s\ndocs\t%llu\ntokens\t%llu\nterms\t%llu\nblocks\t%llu\nbuild_sec\t%.3f\n",
           mode_name(mode), static_cast<unsigned long long>(bs.docs),
           static_cast<unsigned long long>(bs.tokens), static_cast<unsigned long long>(bs.terms),
           static_cast<unsigned long long>(bs.blocks), now_seconds() - t0);
    return 0;
}
static int cmd_search(int argc, char** argv) {
    Engine e; Lemmatizer l; Mode m;
    if (!open_engine(e, l, argc, argv) || !pick_mode(e, argc, argv, m)) return 1;
    size_t k = static_cast<size_t>(atoi(arg(argc, argv, "--k", "10"))); if (!k) k = 10;
    Vec<Hit> hits; hits.resize(k); LineReader in("/dev/stdin");
    const char* line; size_t len; char title[2048], url[4096], source[128];
    while (in.next(line, len)) {
        if (!len) continue; printf("# %.*s\n", static_cast<int>(len), line);
        size_t cnt = e.search(line, len, m, k, hits.data());
        for (size_t i = 0; i < cnt; i++) {
            e.title(hits[i].doc, title, sizeof title);
            e.url(hits[i].doc, url, sizeof url);
            e.source(hits[i].doc, source, sizeof source);
            printf("%zu\t%u\t%.4f\t%s\t%s\t%s\n", i + 1, hits[i].doc,
                   static_cast<double>(hits[i].score), source, title, url);
        }
    }
    return 0;
}
static int cmd_serve(int argc, char** argv) {
    Engine e; Lemmatizer l; Mode m;
    if (!open_engine(e, l, argc, argv) || !pick_mode(e, argc, argv, m)) return 1;
    int port = atoi(arg(argc, argv, "--port", "8080")), bound = 0;
    int fd = listen_on(arg(argc, argv, "--host", "127.0.0.1"), port, &bound);
    if (fd < 0) { fprintf(stderr, "error: cannot listen on port %d\n", port); return 1; }
    fprintf(stderr, "listening on port %d (mode %s)\n", bound, mode_name(m));
    serve_loop(fd, e, m, 0); return 0;
}
static int cmd_eval_pool(int argc, char** argv, bool pool) {
    const char* qpath = arg(argc, argv, "--queries", nullptr);
    if (!qpath || (!pool && !arg(argc, argv, "--qrels", nullptr))) return usage();
    Engine e; Lemmatizer l; if (!open_engine(e, l, argc, argv)) return 1;
    QuerySet qs; if (!qs.load_queries(qpath)) { fprintf(stderr, "error: cannot read queries\n"); return 1; }
    if (pool) { run_pool(e, qs, static_cast<size_t>(atoi(arg(argc, argv, "--depth", "20")))); return 0; }
    size_t skipped = 0;
    if (!qs.load_qrels(arg(argc, argv, "--qrels", ""), &skipped)) { fprintf(stderr, "error: cannot read qrels\n"); return 1; }
    if (skipped) fprintf(stderr, "warning: %zu qrels lines skipped\n", skipped);
    size_t k = static_cast<size_t>(atoi(arg(argc, argv, "--k", "10"))); run_eval(e, qs, k ? k : 10); return 0;
}
int main(int argc, char** argv) {
    if (argc < 2) return usage();
    if (!strcmp(argv[1], "stats")) return cmd_stats(argc, argv);
    if (!strcmp(argv[1], "build")) return cmd_build(argc, argv);
    if (!strcmp(argv[1], "search")) return cmd_search(argc, argv);
    if (!strcmp(argv[1], "serve")) return cmd_serve(argc, argv);
    if (!strcmp(argv[1], "eval")) return cmd_eval_pool(argc, argv, false);
    if (!strcmp(argv[1], "pool")) return cmd_eval_pool(argc, argv, true);
    return usage();
}
