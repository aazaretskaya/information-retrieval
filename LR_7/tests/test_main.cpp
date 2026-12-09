// Модульные и интеграционные тесты ЛР №7 (C++, собственный фреймворк unittest.h).
// Главный приём: индекс, построенный на диске блочными алгоритмами (SPIMI/BSBI), сравнивается с
// простым независимым эталоном (Oracle) — словарь и списки в памяти, без блоков и диска.
// Тесты уровня CLI запускают собранную утилиту (путь в макросе LR7_BIN).
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "index_builder.h"
#include "unittest.h"
#include "verify.h"
#include "web.h"

#ifndef LR7_BIN
#define LR7_BIN "./lr7"
#endif

using namespace lab;

// ------------------------------------------------------------------ помощники
struct Collect {
    char out[8192];
    size_t len = 0, count = 0, max_bytes = 0;
    Collect() { out[0] = 0; }
    void operator()(const char* t, size_t n, size_t) {
        if (len) out[len++] = '|';
        memcpy(out + len, t, n);
        len += n;
        out[len] = 0;
        count++;
        if (n > max_bytes) max_bytes = n;
    }
};
static const char* toks(const char* s) {
    static Collect c;
    c = Collect();
    tokenize(s, strlen(s), c);
    return c.out;
}
static const char* stemmed(const char* s) {  // кольцо буферов: можно вызывать дважды в одном выражении
    static char ring[8][512];
    static int idx = 0;
    char* out = ring[idx++ & 7];
    size_t n = stem_token(s, strlen(s), out);
    out[n] = 0;
    return out;
}

struct TmpDir {
    char path[64];
    TmpDir() {
        strcpy(path, "/tmp/lr7_test_XXXXXX");
        if (!mkdtemp(path)) die("mkdtemp failed");
    }
    ~TmpDir() {
        char cmd[128];
        snprintf(cmd, sizeof cmd, "rm -rf %s", path);
        if (system(cmd)) {}
    }
    void file(char* out, size_t cap, const char* name) const { snprintf(out, cap, "%s/%s", path, name); }
};

static void write_file(const char* path, const char* content) {
    FILE* f = fopen(path, "wb");
    if (!f) die("cannot write test file");
    fwrite(content, 1, strlen(content), f);
    fclose(f);
}
static bool read_file(const char* path, Vec<char>& out) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    out.clear();
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f);
    out.push(0);
    return true;
}
static int run_cmd(const char* cmd, Vec<char>& out) {
    out.clear();
    FILE* p = popen(cmd, "r");
    if (!p) return -1;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
    out.push(0);
    int st = pclose(p);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static bool contains_str(const Vec<char>& v, const char* s) { return strstr(v.data(), s) != nullptr; }

// ---- эталон: наивный индекс «терм -> список документов» целиком в памяти
struct Oracle {
    StrMap terms;
    Vec<Vec<uint32_t>*> lists;
    uint64_t postings = 0;
    ~Oracle() { for (size_t i = 0; i < lists.size(); i++) delete lists[i]; }
    void add_corpus(const char* corpus_path, bool stem) {
        LineReader r(corpus_path);
        const char* line;
        size_t len;
        uint32_t doc = 0;
        while (r.next(line, len)) {
            const char *ti, *tx;
            size_t tl, xl;
            split_doc(line, len, ti, tl, tx, xl);
            struct Em {
                Oracle* o; uint32_t doc; bool stem;
                void operator()(const char* t, size_t n, size_t) {
                    char term[MAX_TOKEN_BYTES + 16];
                    size_t l = make_term(t, n, stem, term);
                    if (!l) return;
                    bool added;
                    uint32_t id = o->terms.get_or_add(term, l, &added);
                    if (added) o->lists.push(new Vec<uint32_t>());
                    Vec<uint32_t>& v = *o->lists[id];
                    if (v.empty() || v.back() != doc) { v.push(doc); o->postings++; }
                }
            } em{this, doc, stem};
            tokenize(tx, xl, em);
            doc++;
        }
    }
};

// Сравнение индекса на диске с эталоном. Возвращает true, если совпадают словарь и все списки.
static bool same_as_oracle(const IndexReader& ix, const Oracle& o) {
    if (ix.nterms() != o.terms.size()) return false;
    if (ix.npostings() != o.postings) return false;
    for (size_t e = 1; e < ix.nterms(); e++)
        if (bytes_cmp(ix.term(e - 1), ix.term_len(e - 1), ix.term(e), ix.term_len(e)) >= 0) return false;
    Vec<uint32_t> got;
    for (uint32_t id = 0; id < o.terms.size(); id++) {
        long e = ix.lookup(o.terms.key(id), o.terms.keylen(id));
        if (e < 0) return false;
        if (ix.df(static_cast<size_t>(e)) != o.lists[id]->size()) return false;
        if (!ix.read_postings(static_cast<size_t>(e), got)) return false;
        for (size_t i = 0; i < got.size(); i++)
            if (got[i] != (*o.lists[id])[i]) return false;
    }
    return true;
}

// Каталог с корпусом и индексом
struct Fixture {
    TmpDir dir;
    char corpus[256], idx[256];
    BuildStats bs;
    bool built = false;
    explicit Fixture(const char* text) {
        dir.file(corpus, sizeof corpus, "corpus.tsv");
        dir.file(idx, sizeof idx, "idx");
        char cmd[600];
        snprintf(cmd, sizeof cmd, "mkdir -p %s", idx);
        if (system(cmd)) {}
        write_file(corpus, text);
    }
    bool build(bool stem, Algo algo, size_t block, uint64_t max_docs = 0) {
        built = build_index(corpus, idx, stem, algo, max_docs, block, &bs);
        return built;
    }
};

static const char* CORPUS =
    "Кошка\thttps://ru.wikipedia.org/wiki/Cat\truwiki\tкошка спит. кошка кошка ест\n"
    "Собака\thttps://lenta.ru/news/dog\tlenta\tсобака и кошки играют\n"
    "Пустой\t\truwiki\t\n"
    "просто текст без заголовка\n"
    "Машинное обучение\thttps://ru.wikipedia.org/wiki/ML\truwiki\tмашинное обучение это раздел\n"
    "Обучение\thttps://lenta.ru/news/learning\tlenta\tобучения обучению обучение\n";

// Случайный корпус (детерминированный): документы разной длины, включая пустые.
static void make_random_corpus(const char* path, int docs, uint32_t seed) {
    static const char* words[] = {"кошка", "кошки", "кошку", "собака", "собаки", "обучение", "обучения", "поиск",
                                  "поиска", "индекс", "индексы", "cars", "car", "running", "c++", "3.14", "ёлка",
                                  "елка", "Москва", "москвы", "и", "в", "на", "слово", "слова", "текст", "тексты"};
    const int nw = sizeof words / sizeof words[0];
    FILE* f = fopen(path, "wb");
    uint32_t x = seed;
    auto rnd = [&]() { x = x * 1664525u + 1013904223u; return x >> 8; };
    for (int d = 0; d < docs; d++) {
        fprintf(f, "Doc%d\t", d);
        int len = rnd() % 4 == 0 ? 0 : static_cast<int>(rnd() % 30);
        for (int i = 0; i < len; i++) fprintf(f, "%s ", words[rnd() % nw]);
        fputc('\n', f);
    }
    fclose(f);
}

// ------------------------------------------------------------------ UTF-8 и токенизатор
TEST(Utf8, DecodeEncodeRoundTrip) {
    const uint32_t cps[] = {0x41, 0x44F, 0x4E16, 0x1F600, 0x7F, 0x80, 0x7FF, 0x800, 0xFFFF};
    for (size_t i = 0; i < sizeof cps / sizeof cps[0]; i++) {
        char b[8];
        size_t l = utf8_encode(cps[i], b);
        uint32_t back = 0;
        ASSERT_EQ(utf8_decode(b, l, back), l);
        ASSERT_EQ(back, cps[i]);
    }
}
TEST(Utf8, InvalidBytesBecomeReplacement) {
    uint32_t cp = 0;
    ASSERT_EQ(utf8_decode("\xFF", 1, cp), 1);
    ASSERT_EQ(cp, 0xFFFD);
    ASSERT_EQ(utf8_decode("\xD0", 1, cp), 1);
    ASSERT_EQ(cp, 0xFFFD);
}
TEST(Tokenizer, BasicAndCase) { ASSERT_STREQ(toks("Привет, МИР! ЁЖ"), "привет|мир|еж"); }
TEST(Tokenizer, HyphenSplitsAndNumbers) { ASSERT_STREQ(toks("кто-то 3.14 C++"), "кто|то|3.14|c++"); }
TEST(Tokenizer, EmptyAndPunctuationOnly) {
    ASSERT_STREQ(toks(""), "");
    ASSERT_STREQ(toks("... --- !!!"), "");
}
TEST(Tokenizer, InvalidUtf8IsSeparator) { ASSERT_STREQ(toks("ab\xFF\xFE" "cd"), "ab|cd"); }
TEST(Tokenizer, LongTokenIsSplit) {
    char big[501];
    memset(big, 'a', 500);
    big[500] = 0;
    Collect c;
    tokenize(big, 500, c);
    ASSERT_EQ(c.count, 3);
    EXPECT_TRUE(c.max_bytes <= MAX_TOKEN_BYTES);
}
TEST(Stemmer, RussianFormsCollapse) {
    ASSERT_STREQ(stemmed("машинного"), stemmed("машинное"));
    ASSERT_STREQ(stemmed("кошка"), stemmed("кошки"));
    EXPECT_TRUE(strcmp(stemmed("кошка"), stemmed("собака")) != 0);
}
TEST(Stemmer, EnglishAndNonWords) {
    ASSERT_STREQ(stemmed("cars"), "car");
    ASSERT_STREQ(stemmed("running"), "run");
    ASSERT_STREQ(stemmed("c++"), "c++");
    ASSERT_STREQ(stemmed("2024"), "2024");
}

// ------------------------------------------------------------------ структуры данных
TEST(DataStructures, VecPushAppendResize) {
    Vec<int> v;
    for (int i = 0; i < 100000; i++) v.push(i);
    ASSERT_EQ(v.size(), 100000);
    ASSERT_EQ(v[99999], 99999);
    int extra[3] = {7, 8, 9};
    v.append(extra, 3);
    ASSERT_EQ(v.back(), 9);
    v.resize(100010);
    ASSERT_EQ(v[100009], 0);
    v.clear();
    ASSERT_TRUE(v.empty());
}
TEST(DataStructures, StrMapInsertFindClear) {
    StrMap m;
    char key[32];
    for (int i = 0; i < 100000; i++) {
        snprintf(key, sizeof key, "key%d", i);
        bool added = false;
        uint32_t id = m.get_or_add(key, strlen(key), &added);
        ASSERT_TRUE(added);
        ASSERT_EQ(id, i);
    }
    for (int i = 0; i < 100000; i += 997) {
        snprintf(key, sizeof key, "key%d", i);
        ASSERT_EQ(m.find(key, strlen(key)), i);
    }
    ASSERT_EQ(m.find("nokey", 5), StrMap::NONE);
    bool added;
    ASSERT_EQ(m.get_or_add("key5", 4, &added), 5);
    ASSERT_FALSE(added);
    m.clear();
    ASSERT_EQ(m.size(), 0);
    ASSERT_EQ(m.find("key5", 4), StrMap::NONE);
}
TEST(DataStructures, SortVariants) {
    Vec<uint64_t> v;
    uint64_t x = 88172645463325252ULL;
    for (int i = 0; i < 100000; i++) {
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        v.push(x % 1000003);
    }
    sort(v.data(), v.size(), [](uint64_t a, uint64_t b) { return a < b; });
    for (size_t i = 1; i < v.size(); i++) ASSERT_TRUE(v[i - 1] <= v[i]);
    Vec<int> e;  // пустой, один, одинаковые, по убыванию
    sort(e.data(), 0, [](int a, int b) { return a < b; });
    Vec<int> w;
    for (int i = 0; i < 5000; i++) w.push(4999 - i);
    sort(w.data(), w.size(), [](int a, int b) { return a < b; });
    for (int i = 0; i < 5000; i++) ASSERT_EQ(w[i], i);
    Vec<int> d;
    for (int i = 0; i < 20000; i++) d.push(i % 3);
    sort(d.data(), d.size(), [](int a, int b) { return a < b; });
    for (size_t i = 1; i < d.size(); i++) ASSERT_TRUE(d[i - 1] <= d[i]);
}
TEST(DataStructures, BytesCmpOrder) {
    ASSERT_TRUE(bytes_cmp("ab", 2, "abc", 3) < 0);
    ASSERT_TRUE(bytes_cmp("b", 1, "abc", 3) > 0);
    ASSERT_EQ(bytes_cmp("", 0, "", 0), 0);
    ASSERT_TRUE(bytes_cmp("\xD0\xB0", 2, "z", 1) > 0);  // сравнение как беззнаковых байтов
}

// ------------------------------------------------------------------ чтение корпуса
TEST(LineReader, CrLfAndNoTrailingNewline) {
    TmpDir d;
    char p[128];
    d.file(p, sizeof p, "a.txt");
    write_file(p, "a\r\nb\n\nc\r");
    LineReader r(p);
    ASSERT_TRUE(r.ok());
    const char* l;
    size_t n;
    ASSERT_TRUE(r.next(l, n)); ASSERT_EQ(n, 1); ASSERT_EQ(l[0], 'a');
    ASSERT_TRUE(r.next(l, n)); ASSERT_EQ(n, 1); ASSERT_EQ(l[0], 'b');
    ASSERT_TRUE(r.next(l, n)); ASSERT_EQ(n, 0);
    ASSERT_TRUE(r.next(l, n)); ASSERT_EQ(n, 1); ASSERT_EQ(l[0], 'c');
    ASSERT_FALSE(r.next(l, n));
}
TEST(LineReader, VeryLongLine) {
    TmpDir d;
    char p[128];
    d.file(p, sizeof p, "long.txt");
    FILE* f = fopen(p, "wb");
    for (int i = 0; i < 3000000; i++) fputc('x', f);
    fputs("\nshort\n", f);
    fclose(f);
    LineReader r(p);
    const char* l;
    size_t n;
    ASSERT_TRUE(r.next(l, n));
    ASSERT_EQ(n, 3000000);
    ASSERT_TRUE(r.next(l, n));
    ASSERT_EQ(n, 5);
    ASSERT_FALSE(r.next(l, n));
}
TEST(LineReader, MissingFileAndEmptyFile) {
    LineReader r("/nonexistent/file");
    ASSERT_FALSE(r.ok());
    TmpDir d;
    char p[128];
    d.file(p, sizeof p, "empty");
    write_file(p, "");
    LineReader e(p);
    const char* l;
    size_t n;
    ASSERT_TRUE(e.ok());
    ASSERT_FALSE(e.next(l, n));
}
TEST(LineReader, SplitDoc) {
    const char *t, *x;
    size_t tl, xl;
    split_doc("Заг\tтекст\tещё", strlen("Заг\tтекст\tещё"), t, tl, x, xl);
    ASSERT_EQ(tl, strlen("Заг"));
    ASSERT_EQ(xl, strlen("текст\tещё"));
    split_doc("без таба", 8, t, tl, x, xl);
    ASSERT_EQ(tl, 0);
    ASSERT_EQ(xl, 8);
    DocFields f = split_doc_fields("Заг\thttps://example.test\tlenta\tосновной текст",
                                   strlen("Заг\thttps://example.test\tlenta\tосновной текст"));
    ASSERT_EQ(f.tlen, strlen("Заг"));
    ASSERT_EQ(f.ulen, strlen("https://example.test"));
    ASSERT_EQ(f.slen, strlen("lenta"));
    ASSERT_EQ(f.xlen, strlen("основной текст"));
}

// ------------------------------------------------------------------ построение индекса: сравнение с эталоном
static void check_all_configs(const char* text, const char* name) {
    static const size_t blocks[] = {1, 2, 5, 50, 100000000};
    for (int a = 0; a < 2; a++)
        for (int stem = 0; stem < 2; stem++)
            for (size_t b = 0; b < sizeof blocks / sizeof blocks[0]; b++) {
                Fixture f(text);
                bool ok = f.build(stem != 0, a == 0 ? ALGO_SPIMI : ALGO_BSBI, blocks[b]);
                IndexReader ix;
                Oracle o;
                o.add_corpus(f.corpus, stem != 0);
                bool same = ok && ix.open(f.idx) && same_as_oracle(ix, o);
                if (!same) printf("    config: %s algo=%d stem=%d block=%zu\n", name, a, stem, blocks[b]);
                EXPECT_TRUE(same);
            }
}

TEST(Index, FixedCorpusMatchesOracleAllConfigs) { check_all_configs(CORPUS, "fixed"); }

TEST(Index, RandomCorpusMatchesOracleAllConfigs) {
    TmpDir d;
    char p[128];
    d.file(p, sizeof p, "r.tsv");
    for (uint32_t seed = 1; seed <= 3; seed++) {
        make_random_corpus(p, 150, seed);
        Vec<char> text;
        ASSERT_TRUE(read_file(p, text));
        check_all_configs(text.data(), "random");
    }
}

TEST(Index, SpimiAndBsbiGiveSamePostings) {
    TmpDir d;
    char p[128];
    d.file(p, sizeof p, "r.tsv");
    make_random_corpus(p, 400, 7);
    Vec<char> text;
    ASSERT_TRUE(read_file(p, text));
    Fixture a(text.data()), b(text.data());
    ASSERT_TRUE(a.build(true, ALGO_SPIMI, 40));
    ASSERT_TRUE(b.build(true, ALGO_BSBI, 40));
    ASSERT_EQ(a.bs.terms, b.bs.terms);
    ASSERT_EQ(a.bs.postings, b.bs.postings);
    ASSERT_EQ(a.bs.tokens, b.bs.tokens);
    IndexReader ia, ib;
    ASSERT_TRUE(ia.open(a.idx));
    ASSERT_TRUE(ib.open(b.idx));
    Vec<uint32_t> la, lb;
    for (size_t e = 0; e < ia.nterms(); e++) {
        ASSERT_EQ(ia.term_len(e), ib.term_len(e));
        ASSERT_EQ(memcmp(ia.term(e), ib.term(e), ia.term_len(e)), 0);
        ia.read_postings(e, la);
        ib.read_postings(e, lb);
        ASSERT_EQ(la.size(), lb.size());
        ASSERT_EQ(memcmp(la.data(), lb.data(), la.size() * 4), 0);
    }
}

TEST(Index, BlockCountDependsOnLimit) {
    TmpDir d;
    char p[128];
    d.file(p, sizeof p, "r.tsv");
    make_random_corpus(p, 300, 11);
    Vec<char> text;
    ASSERT_TRUE(read_file(p, text));
    Fixture many(text.data()), one(text.data());
    ASSERT_TRUE(many.build(true, ALGO_SPIMI, 20));
    ASSERT_TRUE(one.build(true, ALGO_SPIMI, 100000000));
    EXPECT_TRUE(many.bs.blocks > 5);
    ASSERT_EQ(one.bs.blocks, 1);
    ASSERT_EQ(many.bs.postings, one.bs.postings);
}

TEST(Index, RepeatedTermInDocumentCountedOnce) {
    Fixture f("A\tкот кот кот кот\nB\tкот\n");
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    ASSERT_EQ(f.bs.postings, 2);
    ASSERT_EQ(f.bs.tokens, 5);
    Fixture g("A\tкот кот кот кот\nB\tкот\n");
    ASSERT_TRUE(g.build(false, ALGO_BSBI, 100));
    ASSERT_EQ(g.bs.postings, 2);
}

TEST(Index, StemMergesWordFormsIntoOneList) {
    Fixture f("A\tкошка\nB\tкошки\nC\tсобака\n");
    ASSERT_TRUE(f.build(true, ALGO_SPIMI, 100));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    ASSERT_TRUE(ix.stemmed());
    char t[64];
    size_t tl = stem_token("кошка", strlen("кошка"), t);
    long e = ix.lookup(t, tl);
    ASSERT_TRUE(e >= 0);
    ASSERT_EQ(ix.df(static_cast<size_t>(e)), 2);
    Fixture g("A\tкошка\nB\tкошки\nC\tсобака\n");
    ASSERT_TRUE(g.build(false, ALGO_SPIMI, 100));
    IndexReader iy;
    ASSERT_TRUE(iy.open(g.idx));
    ASSERT_FALSE(iy.stemmed());
    ASSERT_EQ(iy.nterms(), 3);
}

TEST(Index, UnicodeAndMixedTerms) {
    Fixture f("A\tЁлка Ёлка C++ 3.14 日本 Ελλάδα\nB\tелка\n");
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 3));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    long e = ix.lookup("елка", strlen("елка"));  // ё свёрнуто в е, регистр понижен
    ASSERT_TRUE(e >= 0);
    ASSERT_EQ(ix.df(static_cast<size_t>(e)), 2);
    ASSERT_TRUE(ix.lookup("c++", 3) >= 0);
    ASSERT_TRUE(ix.lookup("3.14", 4) >= 0);
    ASSERT_TRUE(ix.lookup("日本", strlen("日本")) >= 0);
}

TEST(Index, ListsAreStrictlyIncreasing) {
    TmpDir d;
    char p[128];
    d.file(p, sizeof p, "r.tsv");
    make_random_corpus(p, 500, 5);
    Vec<char> text;
    ASSERT_TRUE(read_file(p, text));
    Fixture f(text.data());
    ASSERT_TRUE(f.build(true, ALGO_BSBI, 30));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    VerifyReport r;
    ASSERT_TRUE(verify_structure(ix, r));
    ASSERT_EQ(r.bad_structure, 0);
}

TEST(Index, EmptyCorpus) {
    for (int a = 0; a < 2; a++) {
        Fixture f("");
        ASSERT_TRUE(f.build(true, a == 0 ? ALGO_SPIMI : ALGO_BSBI, 10));
        IndexReader ix;
        ASSERT_TRUE(ix.open(f.idx));
        ASSERT_EQ(ix.ndocs(), 0);
        ASSERT_EQ(ix.nterms(), 0);
        ASSERT_EQ(ix.lookup("a", 1), -1);
    }
}
TEST(Index, OnlyEmptyDocuments) {
    Fixture f("A\t\nB\t...\nC\t\n");
    ASSERT_TRUE(f.build(true, ALGO_SPIMI, 10));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    ASSERT_EQ(ix.ndocs(), 3);
    ASSERT_EQ(ix.nterms(), 0);
    ASSERT_EQ(ix.npostings(), 0);
}
TEST(Index, LineWithoutTabIsDocumentWithEmptyTitle) {
    Fixture f("просто текст без заголовка\n");
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 10));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    ASSERT_EQ(ix.ndocs(), 1);
    ASSERT_EQ(ix.nterms(), 4);
    char t[64];
    ix.title(0, t, sizeof t);
    ASSERT_STREQ(t, "");
}
TEST(Index, CrLfAndNoFinalNewline) {
    Fixture f("A\tкот\r\nB\tпёс");
    ASSERT_TRUE(f.build(false, ALGO_BSBI, 10));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    ASSERT_EQ(ix.ndocs(), 2);
    ASSERT_TRUE(ix.lookup("пес", strlen("пес")) >= 0);
}
TEST(Index, MaxDocsLimit) {
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100, 2));
    ASSERT_EQ(f.bs.docs, 2);
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    ASSERT_EQ(ix.ndocs(), 2);
}
TEST(Index, MissingCorpusAndMissingDirFail) {
    BuildStats bs;
    ASSERT_FALSE(build_index("/nonexistent/corpus.tsv", "/tmp", false, ALGO_SPIMI, 0, 100, &bs));
    TmpDir d;
    char corpus[128];
    d.file(corpus, sizeof corpus, "c.tsv");
    write_file(corpus, "A\tтекст\n");
    ASSERT_FALSE(build_index(corpus, "/nonexistent/dir", false, ALGO_BSBI, 0, 100, &bs));
}
TEST(Index, TemporaryBlockFilesAreRemoved) {
    for (int a = 0; a < 2; a++) {
        Fixture f(CORPUS);
        ASSERT_TRUE(f.build(true, a == 0 ? ALGO_SPIMI : ALGO_BSBI, 1));
        char cmd[400];
        Vec<char> out;
        snprintf(cmd, sizeof cmd, "ls %s | grep -c tmp", f.idx);
        run_cmd(cmd, out);
        ASSERT_EQ(atoi(out.data()), 0);
    }
}
TEST(Index, MetaRecordsAlgorithm) {
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(true, ALGO_BSBI, 10));
    char p[400];
    snprintf(p, sizeof p, "%s/meta.txt", f.idx);
    Vec<char> m;
    ASSERT_TRUE(read_file(p, m));
    EXPECT_TRUE(strstr(m.data(), "algo bsbi") != nullptr);
    EXPECT_TRUE(strstr(m.data(), "ndocs 6") != nullptr);
    EXPECT_TRUE(strstr(m.data(), "stem 1") != nullptr);
}
TEST(Index, CorpusStatsFixedCorpus) {
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    ASSERT_EQ(f.bs.docs, 6);
    ASSERT_EQ(f.bs.tokens, 20);
    ASSERT_EQ(f.bs.terms, 17);  // уникальные словоформы корпуса
}

// ------------------------------------------------------------------ чтение индекса
TEST(Reader, LookupContainsAndPostings) {
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    long e = ix.lookup("кошка", strlen("кошка"));
    ASSERT_TRUE(e >= 0);
    Vec<uint32_t> l;
    ASSERT_TRUE(ix.read_postings(static_cast<size_t>(e), l));
    ASSERT_EQ(l.size(), 1);
    ASSERT_EQ(l[0], 0);
    e = ix.lookup("обучение", strlen("обучение"));
    ASSERT_TRUE(e >= 0);
    ASSERT_TRUE(ix.read_postings(static_cast<size_t>(e), l));
    ASSERT_EQ(l.size(), 2);
    ASSERT_EQ(l[0], 4);
    ASSERT_EQ(l[1], 5);
    for (uint32_t d = 0; d < 6; d++) ASSERT_EQ(ix.contains(static_cast<size_t>(e), d), d == 4 || d == 5);
    ASSERT_EQ(ix.lookup("нет", 3), -1);
    ASSERT_EQ(ix.lookup("", 0), -1);
}
TEST(Reader, Titles) {
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    char b[128];
    ix.title(4, b, sizeof b);
    ASSERT_STREQ(b, "Машинное обучение");
    ix.title(0, b, 4);  // обрезка по границе UTF-8: помещается только «К»
    ASSERT_EQ(strlen(b), strlen("К"));
    ASSERT_STREQ(b, "К");
    ix.title(999, b, sizeof b);
    ASSERT_STREQ(b, "");
    ix.url(0, b, sizeof b);
    ASSERT_STREQ(b, "https://ru.wikipedia.org/wiki/Cat");
    ix.source(0, b, sizeof b);
    ASSERT_STREQ(b, "ruwiki");
    ix.source(1, b, sizeof b);
    ASSERT_STREQ(b, "lenta");
    ix.url(3, b, sizeof b);  // прежний формат без метаданных
    ASSERT_STREQ(b, "");

    Fixture utf8("ЖЖЖ\tтекст\n");
    ASSERT_TRUE(utf8.build(false, ALGO_SPIMI, 100));
    IndexReader iu;
    ASSERT_TRUE(iu.open(utf8.idx));
    char short_buf[4];  // помещается одна буква «Ж», но не полторы UTF-8-последовательности
    ASSERT_EQ(iu.title(0, short_buf, sizeof short_buf), strlen("Ж"));
    ASSERT_STREQ(short_buf, "Ж");
}
TEST(Reader, OpenFailures) {
    IndexReader a;
    ASSERT_FALSE(a.open("/nonexistent/index"));
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    char p[400];
    snprintf(p, sizeof p, "%s/meta.txt", f.idx);
    write_file(p, "мусор");
    IndexReader b;
    ASSERT_FALSE(b.open(f.idx));
}
TEST(Reader, TruncatedDictionaryIsRejected) {
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    char p[400], cmd[900];
    snprintf(p, sizeof p, "%s/dict.bin", f.idx);
    snprintf(cmd, sizeof cmd, "truncate -s -3 %s", p);
    if (system(cmd)) {}
    IndexReader ix;
    ASSERT_FALSE(ix.open(f.idx));
}

// ------------------------------------------------------------------ проверка корректности (verify)
TEST(Verify, GoodIndexPasses) {
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(true, ALGO_SPIMI, 7));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    VerifyReport r;
    ASSERT_TRUE(verify_structure(ix, r));
    ASSERT_TRUE(verify_sample(f.corpus, ix, 1, r));
    ASSERT_EQ(r.docs_sampled, 6);
    ASSERT_EQ(r.missing, 0);
    ASSERT_EQ(r.url_mismatch, 0);
    ASSERT_EQ(r.source_mismatch, 0);
    uint64_t pairs = 0;
    ASSERT_TRUE(count_pairs(f.corpus, true, 0, pairs));
    ASSERT_EQ(pairs, ix.npostings());
}
TEST(Verify, SampleStepSkipsDocuments) {
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(false, ALGO_BSBI, 7));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    VerifyReport r;
    ASSERT_TRUE(verify_sample(f.corpus, ix, 2, r));
    ASSERT_EQ(r.docs_sampled, 3);
}
TEST(Verify, DetectsCorruptedPostings) {
    Fixture f("A\tкот пес\nB\tкот\nC\tкот\n");
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    char p[400];
    snprintf(p, sizeof p, "%s/post.bin", f.idx);
    FILE* fp = fopen(p, "r+b");
    ASSERT_TRUE(fp != nullptr);
    uint32_t bad = 77;  // docID за пределами корпуса
    fwrite(&bad, 4, 1, fp);
    fclose(fp);
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    VerifyReport r;
    ASSERT_FALSE(verify_structure(ix, r));
    EXPECT_TRUE(r.first_error[0] != 0);

    Fixture offsets("A\tкот пес\nB\tкот мышь\n");
    ASSERT_TRUE(offsets.build(false, ALGO_SPIMI, 100));
    snprintf(p, sizeof p, "%s/dict.bin", offsets.idx);
    fp = fopen(p, "r+b");
    ASSERT_TRUE(fp != nullptr);
    uint16_t tl = 0;
    ASSERT_EQ(fread(&tl, 2, 1, fp), 1);
    ASSERT_EQ(fseek(fp, static_cast<long>(tl) + 12, SEEK_CUR), 0);
    ASSERT_EQ(fread(&tl, 2, 1, fp), 1);
    ASSERT_EQ(fseek(fp, static_cast<long>(tl) + 4, SEEK_CUR), 0);
    uint64_t bad_offset = 0;
    ASSERT_EQ(fwrite(&bad_offset, 8, 1, fp), 1);
    fclose(fp);
    IndexReader io;
    ASSERT_TRUE(io.open(offsets.idx));
    VerifyReport ro;
    ASSERT_FALSE(verify_structure(io, ro));
    EXPECT_TRUE(ro.first_error[0] != 0);
}
TEST(Verify, DetectsUnsortedPostings) {
    Fixture f("A\tкот\nB\tкот\nC\tкот\n");
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    char p[400];
    snprintf(p, sizeof p, "%s/post.bin", f.idx);
    FILE* fp = fopen(p, "wb");
    uint32_t v[3] = {2, 1, 0};
    fwrite(v, 4, 3, fp);
    fclose(fp);
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    VerifyReport r;
    ASSERT_FALSE(verify_structure(ix, r));
}
TEST(Verify, DetectsMissingTermsAgainstOtherCorpus) {
    Fixture f("A\tкот\nB\tпес\n");
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    char other[400];
    snprintf(other, sizeof other, "%s/other.tsv", f.dir.path);
    write_file(other, "A\tкот\nB\tхомяк\n");
    VerifyReport r;
    ASSERT_FALSE(verify_sample(other, ix, 1, r));
    ASSERT_TRUE(r.missing >= 1);

    char shorter[400];
    snprintf(shorter, sizeof shorter, "%s/shorter.tsv", f.dir.path);
    write_file(shorter, "A\tкот\n");
    VerifyReport short_report;
    ASSERT_FALSE(verify_sample(shorter, ix, 1, short_report));
    EXPECT_TRUE(strstr(short_report.first_error, "shorter") != nullptr);
}
TEST(Verify, FullCountDiffersForDifferentCorpus) {
    Fixture f("A\tкот пес\n");
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    char other[400];
    snprintf(other, sizeof other, "%s/other.tsv", f.dir.path);
    write_file(other, "A\tкот пес мышь\n");
    uint64_t pairs = 0;
    ASSERT_TRUE(count_pairs(other, false, 0, pairs));
    ASSERT_TRUE(pairs != ix.npostings());
}

// ------------------------------------------------------------------ веб
TEST(Web, UrlDecodeEscapeAndParams) {
    Vec<char> o;
    const char* s = "%D0%BA%D0%BE%D1%88%D0%BA%D0%B0+x%zz%4";
    url_decode(s, strlen(s), o);
    o.push(0);
    ASSERT_STREQ(o.data(), "кошка x%zz%4");
    Vec<char> h;
    const char* t = "<a href=\"x\">&'</a>";
    html_escape(t, strlen(t), h);
    h.push(0);
    ASSERT_STREQ(h.data(), "&lt;a href=&quot;x&quot;&gt;&amp;&#39;&lt;/a&gt;");
    Vec<char> q;
    const char* qs = "mode=1&q=%D0%BA&x=1";
    ASSERT_TRUE(query_param(qs, strlen(qs), "q", q));
    q.push(0);
    ASSERT_STREQ(q.data(), "к");
    Vec<char> n;
    ASSERT_FALSE(query_param("qq=1", 4, "q", n));
}

static void http_get(int port, const char* request, Vec<char>& resp) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    resp.clear();
    if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
        send_all(fd, request, strlen(request));
        char buf[4096];
        ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0) resp.append(buf, static_cast<size_t>(n));
    }
    resp.push(0);
    close(fd);
}

TEST(Web, ServerEndToEnd) {
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(true, ALGO_SPIMI, 10));
    IndexReader ix;
    ASSERT_TRUE(ix.open(f.idx));
    int port = 0;
    int lfd = listen_on("127.0.0.1", 0, &port);
    ASSERT_TRUE(lfd >= 0);
    pid_t pid = fork();
    ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        serve_loop(lfd, ix, 5);
        _exit(0);
    }
    Vec<char> r;
    http_get(port, "GET /?q=%D0%BA%D0%BE%D1%88%D0%BA%D0%B8 HTTP/1.1\r\nHost: x\r\n\r\n", r);
    EXPECT_TRUE(strstr(r.data(), "200 OK") != nullptr);
    EXPECT_TRUE(strstr(r.data(), "charset=utf-8") != nullptr);
    EXPECT_TRUE(strstr(r.data(), "Собака") != nullptr);  // «кошки» -> та же основа, что и «кошка»
    EXPECT_TRUE(strstr(r.data(), "Кошка") != nullptr);
    EXPECT_TRUE(strstr(r.data(), "https://lenta.ru/news/dog") != nullptr);
    EXPECT_TRUE(strstr(r.data(), "[lenta]") != nullptr);
    http_get(port, "GET /?q=%D0%BD%D0%B5%D1%82%D1%83 HTTP/1.1\r\n\r\n", r);
    EXPECT_TRUE(strstr(r.data(), "не найден") != nullptr);
    http_get(port, "GET /?q=%3Cscript%3E HTTP/1.1\r\n\r\n", r);  // XSS
    EXPECT_TRUE(strstr(r.data(), "<script>") == nullptr);
    http_get(port, "GET /nope HTTP/1.1\r\n\r\n", r);
    EXPECT_TRUE(strstr(r.data(), "404") != nullptr);
    http_get(port, "POST / HTTP/1.1\r\n\r\n", r);
    EXPECT_TRUE(strstr(r.data(), "405") != nullptr);
    int st = 0;
    waitpid(pid, &st, 0);
    close(lfd);
    ASSERT_TRUE(WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

// ------------------------------------------------------------------ CLI
TEST(Cli, BuildPostingsStatsVerifyPipeline) {
    TmpDir d;
    char corpus[128], idx[128], q[128], cmd[1024];
    d.file(corpus, sizeof corpus, "corpus.tsv");
    d.file(idx, sizeof idx, "idx");
    d.file(q, sizeof q, "terms.txt");
    write_file(corpus, CORPUS);
    write_file(q, "кошки\n\nмашинного обучения\nнесуществующее\n");
    Vec<char> out;
    snprintf(cmd, sizeof cmd, "mkdir -p %s", idx);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    snprintf(cmd, sizeof cmd, "%s build --corpus %s --out %s --stem 1 --algo spimi --block-postings 5", LR7_BIN, corpus, idx);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(contains_str(out, "docs\t6"));
    EXPECT_TRUE(contains_str(out, "algo\tspimi"));

    snprintf(cmd, sizeof cmd, "%s postings --index %s < %s", LR7_BIN, idx, q);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(contains_str(out, "\t2\n0\truwiki\tКошка\thttps://ru.wikipedia.org/wiki/Cat\n"
                                  "1\tlenta\tСобака\thttps://lenta.ru/news/dog\n"));
    EXPECT_TRUE(contains_str(out, "Машинное обучение"));
    EXPECT_TRUE(contains_str(out, "# несуществ\t0"));  // выводится нормализованный терм (основа)

    snprintf(cmd, sizeof cmd, "%s postings --index %s --limit 1 < %s", LR7_BIN, idx, q);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_FALSE(contains_str(out, "1\tlenta\tСобака"));

    snprintf(cmd, sizeof cmd, "%s stats --index %s", LR7_BIN, idx);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(contains_str(out, "documents\t6"));
    EXPECT_TRUE(contains_str(out, "bytes_per_posting\t4.000"));
    EXPECT_TRUE(contains_str(out, "top_terms_by_df"));

    snprintf(cmd, sizeof cmd, "%s verify --index %s --corpus %s --sample 6 --full", LR7_BIN, idx, corpus);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(contains_str(out, "structure\tOK"));
    EXPECT_TRUE(contains_str(out, "sample\tOK"));
    EXPECT_TRUE(contains_str(out, "full_count\tOK"));
}
TEST(Cli, BsbiViaCli) {
    TmpDir d;
    char corpus[128], idx[128], cmd[1024];
    d.file(corpus, sizeof corpus, "corpus.tsv");
    d.file(idx, sizeof idx, "idx");
    write_file(corpus, CORPUS);
    Vec<char> out;
    snprintf(cmd, sizeof cmd, "mkdir -p %s", idx);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    snprintf(cmd, sizeof cmd, "%s build --corpus %s --out %s --algo bsbi --block-postings 3", LR7_BIN, corpus, idx);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(contains_str(out, "algo\tbsbi"));
    snprintf(cmd, sizeof cmd, "%s verify --index %s --corpus %s --full", LR7_BIN, idx, corpus);
    ASSERT_EQ(run_cmd(cmd, out), 0);
}
TEST(Cli, ErrorsReturnNonZero) {
    Vec<char> out;
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "%s >/dev/null 2>&1", LR7_BIN);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
    snprintf(cmd, sizeof cmd, "%s frobnicate >/dev/null 2>&1", LR7_BIN);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
    snprintf(cmd, sizeof cmd, "%s build --corpus /nonexistent --out /tmp >/dev/null 2>&1", LR7_BIN);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
    snprintf(cmd, sizeof cmd, "%s build --corpus /dev/null --out /tmp --algo xxx >/dev/null 2>&1", LR7_BIN);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
    snprintf(cmd, sizeof cmd, "echo x | %s postings --index /nonexistent >/dev/null 2>&1", LR7_BIN);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
    snprintf(cmd, sizeof cmd, "%s stats >/dev/null 2>&1", LR7_BIN);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
}
TEST(Cli, VerifyReturnsNonZeroOnCorruption) {
    Fixture f("A\tкот\nB\tкот\n");
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    char p[400], cmd[1024];
    snprintf(p, sizeof p, "%s/post.bin", f.idx);
    FILE* fp = fopen(p, "wb");
    uint32_t v[2] = {1, 0};
    fwrite(v, 4, 2, fp);
    fclose(fp);
    Vec<char> out;
    snprintf(cmd, sizeof cmd, "%s verify --index %s --corpus %s >/dev/null 2>&1", LR7_BIN, f.idx, f.corpus);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
}
TEST(Cli, Utf8StdinStdoutIndependentOfLocale) {
    Fixture f(CORPUS);
    ASSERT_TRUE(f.build(false, ALGO_SPIMI, 100));
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "printf 'ЁЛКА кошка\\n' | LC_ALL=C %s postings --index %s", LR7_BIN, f.idx);
    Vec<char> out;
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(contains_str(out, "# елка\t0"));
    EXPECT_TRUE(contains_str(out, "0\truwiki\tКошка"));
}

int main(int argc, char** argv) { return ut::run_all(argc > 1 ? argv[1] : nullptr); }
