// lr7 — утилита командной строки: построение и просмотр булева индекса.
//
//   lr7 build    --corpus F --out DIR [--stem 0|1] [--algo spimi|bsbi] [--max-docs N] [--block-postings N]
//   lr7 postings --index DIR [--limit N]        термы читаются со стандартного ввода (по одному запросу в строке)
//   lr7 stats    --index DIR                    размеры, число термов/постингов, самые длинные списки
//   lr7 verify   --index DIR --corpus F [--sample N] [--full]
//   lr7 serve    --index DIR [--host 127.0.0.1] [--port 8080]
#include <sys/stat.h>
#include "verify.h"
#include "web.h"
#include "index_builder.h"

using namespace lab;

static const char* arg(int argc, char** argv, const char* name, const char* def) {
    for (int i = 2; i + 1 < argc; i++)
        if (!strcmp(argv[i], name)) return argv[i + 1];
    return def;
}
static bool flag(int argc, char** argv, const char* name) {
    for (int i = 2; i < argc; i++)
        if (!strcmp(argv[i], name)) return true;
    return false;
}

static int usage() {
    fprintf(stderr,
            "usage:\n"
            "  lr7 build    --corpus F --out DIR [--stem 0|1] [--algo spimi|bsbi] [--max-docs N] [--block-postings N]\n"
            "  lr7 postings --index DIR [--limit N] < terms\n"
            "  lr7 stats    --index DIR\n"
            "  lr7 verify   --index DIR --corpus F [--sample N] [--full]\n"
            "  lr7 serve    --index DIR [--host H] [--port P]\n");
    return 1;
}

static bool open_index(IndexReader& ix, int argc, char** argv) {
    const char* dir = arg(argc, argv, "--index", nullptr);
    if (!dir) { fprintf(stderr, "error: need --index DIR\n"); return false; }
    if (!ix.open(dir)) { fprintf(stderr, "error: cannot open index in %s\n", dir); return false; }
    return true;
}

static int cmd_build(int argc, char** argv) {
    const char* corpus = arg(argc, argv, "--corpus", nullptr);
    const char* out = arg(argc, argv, "--out", nullptr);
    if (!corpus || !out) return usage();
    Algo algo;
    if (!parse_algo(arg(argc, argv, "--algo", "spimi"), algo)) { fprintf(stderr, "error: bad --algo\n"); return 1; }
    bool stem = atoi(arg(argc, argv, "--stem", "1")) != 0;
    double t0 = now_seconds();
    BuildStats bs;
    if (!build_index(corpus, out, stem, algo, strtoull(arg(argc, argv, "--max-docs", "0"), nullptr, 10),
                     static_cast<size_t>(strtoull(arg(argc, argv, "--block-postings", "20000000"), nullptr, 10)),
                     &bs)) {
        fprintf(stderr, "error: cannot read corpus or write index (does the directory exist?)\n");
        return 1;
    }
    double total = now_seconds() - t0;
    printf("algo\t%s\nstem\t%d\ndocs\t%llu\ntokens\t%llu\nterms\t%llu\npostings\t%llu\nblocks\t%llu\n"
           "merge_sec\t%.3f\nbuild_sec\t%.3f\n",
           algo_name(algo), stem ? 1 : 0, static_cast<unsigned long long>(bs.docs),
           static_cast<unsigned long long>(bs.tokens), static_cast<unsigned long long>(bs.terms),
           static_cast<unsigned long long>(bs.postings), static_cast<unsigned long long>(bs.blocks),
           bs.merge_sec, total);
    return 0;
}

static int cmd_postings(int argc, char** argv) {
    IndexReader ix;
    if (!open_index(ix, argc, argv)) return 1;
    long limit_arg = atol(arg(argc, argv, "--limit", "20"));
    size_t limit = limit_arg <= 0 ? static_cast<size_t>(-1) : static_cast<size_t>(limit_arg);
    LineReader in("/dev/stdin");
    const char* line;
    size_t len;
    char title[1024], url[2048], source[64];
    Vec<uint32_t> list;
    while (in.next(line, len)) {
        if (len == 0) continue;
        StrMap seen;
        struct Em {
            IndexReader* ix;
            StrMap* seen;
            Vec<uint32_t>* list;
            size_t limit;
            char *title, *url, *source;
            size_t title_cap, url_cap, source_cap;
            void operator()(const char* t, size_t n, size_t) {
                char term[MAX_TOKEN_BYTES + 16];
                size_t tl = make_term(t, n, ix->stemmed(), term);
                if (tl == 0) return;
                bool added;
                seen->get_or_add(term, tl, &added);
                if (!added) return;
                long e = ix->lookup(term, tl);
                if (e < 0) { printf("# %.*s\t0\n", static_cast<int>(tl), term); return; }
                printf("# %.*s\t%u\n", static_cast<int>(tl), term, ix->df(static_cast<size_t>(e)));
                ix->read_postings(static_cast<size_t>(e), *list);
                for (size_t i = 0; i < list->size() && i < limit; i++) {
                    ix->title((*list)[i], title, title_cap);
                    ix->url((*list)[i], url, url_cap);
                    ix->source((*list)[i], source, source_cap);
                    printf("%u\t%s\t%s\t%s\n", (*list)[i], source, title, url);
                }
            }
        } em{&ix, &seen, &list, limit, title, url, source,
             sizeof title, sizeof url, sizeof source};
        tokenize(line, len, em);
    }
    return 0;
}

static unsigned long long file_size(const char* dir, const char* name) {
    char p[1100];
    join_path(p, sizeof p, dir, name);
    struct stat sb;
    return stat(p, &sb) == 0 ? static_cast<unsigned long long>(sb.st_size) : 0ULL;
}

static int cmd_stats(int argc, char** argv) {
    IndexReader ix;
    if (!open_index(ix, argc, argv)) return 1;
    const char* dir = arg(argc, argv, "--index", "");
    unsigned long long dict = file_size(dir, "dict.bin"), post = file_size(dir, "post.bin"),
                       titles = file_size(dir, "titles.bin") + file_size(dir, "titles.off"),
                       urls = file_size(dir, "urls.bin") + file_size(dir, "urls.off"),
                       sources = file_size(dir, "sources.bin") + file_size(dir, "sources.off");
    printf("documents\t%llu\nterms\t%llu\npostings\t%llu\nstem\t%d\n", (unsigned long long)ix.ndocs(),
           (unsigned long long)ix.nterms(), (unsigned long long)ix.npostings(), ix.stemmed() ? 1 : 0);
    printf("dict_bytes\t%llu\npost_bytes\t%llu\ntitles_bytes\t%llu\nurls_bytes\t%llu\nsources_bytes\t%llu\n"
           "index_bytes\t%llu\n", dict, post, titles, urls, sources, dict + post + titles + urls + sources);
    printf("avg_list_len\t%.3f\n", ix.nterms() ? static_cast<double>(ix.npostings()) / ix.nterms() : 0.0);
    printf("bytes_per_posting\t%.3f\n", ix.npostings() ? static_cast<double>(post) / ix.npostings() : 0.0);
    // десять самых длинных списков (вставка в небольшой отсортированный массив)
    const size_t K = 10;
    size_t top[K];
    size_t cnt = 0;
    for (size_t e = 0; e < ix.nterms(); e++) {
        uint32_t d = ix.df(e);
        if (cnt == K && d <= ix.df(top[K - 1])) continue;
        size_t pos = cnt < K ? cnt : K - 1;
        while (pos > 0 && ix.df(top[pos - 1]) < d) { top[pos] = top[pos - 1]; pos--; }
        top[pos] = e;
        if (cnt < K) cnt++;
    }
    printf("top_terms_by_df\n");
    for (size_t i = 0; i < cnt; i++)
        printf("%.*s\t%u\n", static_cast<int>(ix.term_len(top[i])), ix.term(top[i]), ix.df(top[i]));
    return 0;
}

static int cmd_verify(int argc, char** argv) {
    IndexReader ix;
    if (!open_index(ix, argc, argv)) return 1;
    const char* corpus = arg(argc, argv, "--corpus", nullptr);
    if (!corpus) return usage();
    uint64_t sample = strtoull(arg(argc, argv, "--sample", "1000"), nullptr, 10);
    uint64_t step = sample ? (ix.ndocs() / sample > 0 ? ix.ndocs() / sample : 1) : 1;
    VerifyReport r;
    bool ok1 = verify_structure(ix, r);
    printf("structure\t%s\t(lists %llu, postings %llu)\n", ok1 ? "OK" : "FAIL", (unsigned long long)r.lists,
           (unsigned long long)r.postings);
    bool ok2 = verify_sample(corpus, ix, step, r);
    printf("sample\t%s\t(docs %llu, terms %llu, missing %llu, title mismatches %llu, "
           "url mismatches %llu, source mismatches %llu)\n", ok2 ? "OK" : "FAIL",
           (unsigned long long)r.docs_sampled, (unsigned long long)r.terms_checked, (unsigned long long)r.missing,
           (unsigned long long)r.title_mismatch, (unsigned long long)r.url_mismatch,
           (unsigned long long)r.source_mismatch);
    bool ok3 = true;
    if (flag(argc, argv, "--full")) {
        uint64_t pairs = 0;
        ok3 = count_pairs(corpus, ix.stemmed(), ix.ndocs(), pairs) && pairs == ix.npostings();
        printf("full_count\t%s\t(corpus pairs %llu, index postings %llu)\n", ok3 ? "OK" : "FAIL",
               (unsigned long long)pairs, (unsigned long long)ix.npostings());
    }
    if (r.first_error[0]) printf("first_error\t%s\n", r.first_error);
    return (ok1 && ok2 && ok3) ? 0 : 1;
}

static int cmd_serve(int argc, char** argv) {
    IndexReader ix;
    if (!open_index(ix, argc, argv)) return 1;
    int port = atoi(arg(argc, argv, "--port", "8080")), bound = 0;
    int fd = listen_on(arg(argc, argv, "--host", "127.0.0.1"), port, &bound);
    if (fd < 0) { fprintf(stderr, "error: cannot listen on port %d\n", port); return 1; }
    fprintf(stderr, "listening on port %d\n", bound);
    serve_loop(fd, ix, 0);
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    if (!strcmp(argv[1], "build")) return cmd_build(argc, argv);
    if (!strcmp(argv[1], "postings")) return cmd_postings(argc, argv);
    if (!strcmp(argv[1], "stats")) return cmd_stats(argc, argv);
    if (!strcmp(argv[1], "verify")) return cmd_verify(argc, argv);
    if (!strcmp(argv[1], "serve")) return cmd_serve(argc, argv);
    return usage();
}
