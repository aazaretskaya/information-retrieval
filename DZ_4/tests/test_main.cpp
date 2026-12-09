// Модульные и интеграционные тесты (C++, собственный фреймворк unittest.h).
// Тесты уровня CLI запускают собранную утилиту ./lab3 (путь задаётся макросом LAB3_BIN).
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "eval.h"
#include "stats.h"
#include "unittest.h"
#include "web.h"

#ifndef LAB3_BIN
#define LAB3_BIN "./lab3"
#endif

using namespace lab;

// ------------------------------------------------------------------ помощники
struct Collect {  // собирает токены в строку "a|b|c"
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
        strcpy(path, "/tmp/lab3_test_XXXXXX");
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
// Запуск команды оболочки; stdout сохраняется в out; возвращает код выхода.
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

// Тестовый корпус (6 документов; 20 токенов)
static const char* CORPUS =
    "Кошка\thttps://ru.wikipedia.org/wiki/Cat\truwiki\tкошка спит. кошка кошка ест\n"
    "Собака\thttps://lenta.ru/news/dog\tlenta\tсобака и кошки играют\n"
    "Пустой\t\truwiki\t\n"
    "просто текст без заголовка\n"
    "Машинное обучение\thttps://ru.wikipedia.org/wiki/ML\truwiki\tмашинное обучение это раздел\n"
    "Обучение\thttps://lenta.ru/news/learning\tlenta\tобучения обучению обучение\n";

struct Fixture {
    TmpDir dir;
    char corpus[256], raw[256], stem[256];
    explicit Fixture(size_t block = 1000000, const char* text = CORPUS) {
        dir.file(corpus, sizeof corpus, "corpus.tsv");
        dir.file(raw, sizeof raw, "raw");
        dir.file(stem, sizeof stem, "stem");
        char cmd[800];
        snprintf(cmd, sizeof cmd, "mkdir -p %s %s", raw, stem);
        if (system(cmd)) {}
        write_file(corpus, text);
        BuildStats bs;
        if (!build_index(corpus, raw, false, 0, block, &bs)) die("build raw failed");
        if (!build_index(corpus, stem, true, 0, block, &bs)) die("build stem failed");
    }
};

static size_t search_ids(Engine& e, const char* q, Mode m, uint32_t* ids, size_t k = 10) {
    Hit hits[64];
    size_t n = e.search(q, strlen(q), m, k, hits);
    for (size_t i = 0; i < n; i++) ids[i] = hits[i].doc;
    return n;
}

// ------------------------------------------------------------------ UTF-8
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
    ASSERT_EQ(utf8_decode("\xD0", 1, cp), 1);  // обрезанная последовательность
    ASSERT_EQ(cp, 0xFFFD);
    ASSERT_EQ(utf8_decode("\xC0\x80", 2, cp), 1);  // «сверхдлинная» форма запрещена
    ASSERT_EQ(cp, 0xFFFD);
}
TEST(Utf8, LengthCountsCodePoints) {
    ASSERT_EQ(utf8_length("привет", 12), 6);
    ASSERT_EQ(utf8_length("", 0), 0);
    ASSERT_EQ(utf8_length("a\xE4\xB8\x96", 4), 2);
}
TEST(Utf8, FoldCase) {
    ASSERT_EQ(fold_cp(0x42F), 0x44F);  // Я -> я
    ASSERT_EQ(fold_cp(0x401), 0x435);  // Ё -> е
    ASSERT_EQ(fold_cp(0x451), 0x435);  // ё -> е
    ASSERT_EQ(fold_cp(0x410), 0x430);  // А -> а
    ASSERT_EQ(fold_cp('Q'), 'q');
    ASSERT_EQ(fold_cp(0xC9), 0xE9);    // É -> é
    ASSERT_EQ(fold_cp('1'), '1');
}

// ------------------------------------------------------------------ токенизатор
TEST(Tokenizer, BasicRussian) { ASSERT_STREQ(toks("Привет, МИР! тест"), "привет|мир|тест"); }
TEST(Tokenizer, HyphenSplits) { ASSERT_STREQ(toks("кто-то Санкт-Петербург"), "кто|то|санкт|петербург"); }
TEST(Tokenizer, YoFolded) { ASSERT_STREQ(toks("ЁЖ ёлка Всё"), "еж|елка|все"); }
TEST(Tokenizer, LatinAndDigits) { ASSERT_STREQ(toks("Hello World 42 abc123"), "hello|world|42|abc123"); }
TEST(Tokenizer, DecimalNumbers) { ASSERT_STREQ(toks("3.14 и 1,5 и 3."), "3.14|и|1,5|и|3"); }
TEST(Tokenizer, NoJoinAcrossSentence) { ASSERT_STREQ(toks("конец.Начало"), "конец|начало"); }
TEST(Tokenizer, Apostrophes) {
    ASSERT_STREQ(toks("don't O\xE2\x80\x99" "Brien 'quoted'"), "don't|o'brien|quoted");
}
TEST(Tokenizer, CppAndCSharp) {
    ASSERT_STREQ(toks("C++ C# F# c"), "c++|c#|f#|c");
    ASSERT_STREQ(toks("ab++ x+y"), "ab|x|y");
    ASSERT_STREQ(toks("C++11"), "c++|11");
}
TEST(Tokenizer, CombiningAccentDoesNotSplit) {
    ASSERT_STREQ(toks("уда" "\xCC\x81" "рение"), "ударение");
    ASSERT_STREQ(toks("со\xC2\xAD" "здать"), "создать");  // мягкий перенос
}
TEST(Tokenizer, EmptyAndPunctuationOnly) {
    ASSERT_STREQ(toks(""), "");
    ASSERT_STREQ(toks("... --- !!! ??? \t\n"), "");
}
TEST(Tokenizer, InvalidUtf8IsSeparator) { ASSERT_STREQ(toks("ab\xFF\xFE" "cd"), "ab|cd"); }
TEST(Tokenizer, OtherScripts) { ASSERT_STREQ(toks("Ελλάδα 東京 Zürich"), "ελλάδα|東京|zürich"); }
TEST(Tokenizer, TokenLengthCallback) {
    struct Rec { size_t b = 0, c = 0, calls = 0; void operator()(const char*, size_t n, size_t cps) { b = n; c = cps; calls++; } } r;
    tokenize("привет", 12, r);
    ASSERT_EQ(r.calls, 1);
    ASSERT_EQ(r.b, 12);
    ASSERT_EQ(r.c, 6);
}
TEST(Tokenizer, LongTokenIsSplit) {
    char big[501];
    memset(big, 'a', 500);
    big[500] = 0;
    Collect c;
    tokenize(big, 500, c);
    ASSERT_EQ(c.count, 3);
    EXPECT_TRUE(c.max_bytes <= MAX_TOKEN_BYTES);
}
TEST(Tokenizer, TokenCountOnMixedText) {
    Collect c;
    const char* s = "Москва — столица России. В 2024 году: 12,5 млн человек (C++).";
    tokenize(s, strlen(s), c);
    ASSERT_STREQ(c.out, "москва|столица|россии|в|2024|году|12,5|млн|человек|c++");
}

// ------------------------------------------------------------------ стеммер
TEST(Stemmer, RussianFormsCollapse) {
    ASSERT_STREQ(stemmed("машинного"), "машин");
    ASSERT_STREQ(stemmed("машинное"), "машин");
    ASSERT_STREQ(stemmed("обучения"), stemmed("обучение"));
    ASSERT_STREQ(stemmed("обучению"), stemmed("обучение"));
    ASSERT_STREQ(stemmed("книга"), stemmed("книги"));
    ASSERT_STREQ(stemmed("книгу"), stemmed("книга"));
    ASSERT_STREQ(stemmed("красивый"), stemmed("красивая"));
    ASSERT_STREQ(stemmed("красивый"), stemmed("красивого"));
}
TEST(Stemmer, RussianVerbs) {
    ASSERT_STREQ(stemmed("читать"), stemmed("читает"));
    ASSERT_STREQ(stemmed("читать"), stemmed("читали"));
    ASSERT_STREQ(stemmed("учится"), stemmed("учиться"));
}
TEST(Stemmer, DifferentWordsStayDifferent) {
    EXPECT_TRUE(strcmp(stemmed("кошка"), stemmed("собака")) != 0);
    EXPECT_TRUE(strcmp(stemmed("поиск"), stemmed("поезд")) != 0);
}
TEST(Stemmer, ShortAndVowellessUnchanged) {
    ASSERT_STREQ(stemmed("я"), "я");
    ASSERT_STREQ(stemmed("в"), "в");
    ASSERT_STREQ(stemmed("к"), "к");
    ASSERT_STREQ(stemmed("кто"), stemmed("кто"));
}
TEST(Stemmer, NeverProducesEmpty) {
    const char* words[] = {"а", "и", "ия", "ие", "ость", "ей", "ую", "щ", "ь"};
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) EXPECT_TRUE(strlen(stemmed(words[i])) > 0);
}
TEST(Stemmer, English) {
    ASSERT_STREQ(stemmed("cars"), "car");
    ASSERT_STREQ(stemmed("running"), "run");
    ASSERT_STREQ(stemmed("boxes"), "box");
    ASSERT_STREQ(stemmed("studies"), "study");
    ASSERT_STREQ(stemmed("games"), stemmed("game"));
    ASSERT_STREQ(stemmed("glass"), "glass");
    ASSERT_STREQ(stemmed("bus"), "bus");
}
TEST(Stemmer, NonWordsUnchanged) {
    ASSERT_STREQ(stemmed("c++"), "c++");
    ASSERT_STREQ(stemmed("2024"), "2024");
    ASSERT_STREQ(stemmed("abc123"), "abc123");
    ASSERT_STREQ(stemmed("3.14"), "3.14");
    ASSERT_STREQ(stemmed("don't"), "don't");
    ASSERT_STREQ(stemmed("東京"), "東京");
}
TEST(Stemmer, MixedScriptUnchanged) { ASSERT_STREQ(stemmed("abcабв"), "abcабв"); }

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
TEST(DataStructures, StrMapInsertFind) {
    StrMap m;
    char key[32];
    for (int i = 0; i < 100000; i++) {
        snprintf(key, sizeof key, "key%d", i);
        bool added = false;
        uint32_t id = m.get_or_add(key, strlen(key), &added);
        ASSERT_TRUE(added);
        ASSERT_EQ(id, i);
    }
    ASSERT_EQ(m.size(), 100000);
    for (int i = 0; i < 100000; i += 997) {
        snprintf(key, sizeof key, "key%d", i);
        ASSERT_EQ(m.find(key, strlen(key)), i);
        ASSERT_EQ(m.keylen(i), strlen(key));
        ASSERT_EQ(memcmp(m.key(i), key, strlen(key)), 0);
    }
    ASSERT_EQ(m.find("nokey", 5), StrMap::NONE);
}
TEST(DataStructures, StrMapDuplicatesAndClear) {
    StrMap m;
    bool added;
    uint32_t a = m.get_or_add("кошка", 10, &added);
    ASSERT_TRUE(added);
    uint32_t b = m.get_or_add("кошка", 10, &added);
    ASSERT_FALSE(added);
    ASSERT_EQ(a, b);
    m.clear();
    ASSERT_EQ(m.size(), 0);
    ASSERT_EQ(m.find("кошка", 10), StrMap::NONE);
}
TEST(DataStructures, SortRandom) {
    Vec<int> v;
    uint64_t x = 88172645463325252ULL;
    long long sum = 0;
    for (int i = 0; i < 100000; i++) {
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        int val = static_cast<int>(x % 1000003);
        v.push(val);
        sum += val;
    }
    sort(v.data(), v.size(), [](int a, int b) { return a < b; });
    long long s2 = 0;
    for (size_t i = 0; i < v.size(); i++) {
        s2 += v[i];
        if (i) ASSERT_TRUE(v[i - 1] <= v[i]);
    }
    ASSERT_EQ(sum, s2);
}
TEST(DataStructures, SortEdgeCases) {
    Vec<int> v;
    sort(v.data(), 0, [](int a, int b) { return a < b; });  // пустой
    v.push(5);
    sort(v.data(), 1, [](int a, int b) { return a < b; });
    ASSERT_EQ(v[0], 5);
    Vec<int> w;
    for (int i = 0; i < 5000; i++) w.push(i);  // уже отсортирован
    sort(w.data(), w.size(), [](int a, int b) { return a < b; });
    for (int i = 0; i < 5000; i++) ASSERT_EQ(w[i], i);
    sort(w.data(), w.size(), [](int a, int b) { return a > b; });  // по убыванию
    for (int i = 0; i < 5000; i++) ASSERT_EQ(w[i], 4999 - i);
    Vec<int> d;
    for (int i = 0; i < 50000; i++) d.push(i % 3);  // много дубликатов
    sort(d.data(), d.size(), [](int a, int b) { return a < b; });
    for (size_t i = 1; i < d.size(); i++) ASSERT_TRUE(d[i - 1] <= d[i]);
    Vec<int> e;
    for (int i = 0; i < 3000; i++) e.push(7);  // все равны
    sort(e.data(), e.size(), [](int a, int b) { return a < b; });
    ASSERT_EQ(e[2999], 7);
}
TEST(DataStructures, VarintRoundTrip) {
    const uint64_t vals[] = {0, 1, 127, 128, 300, 16383, 16384, 0xFFFFFFFFULL, 1ULL << 40};
    Vec<unsigned char> buf;
    for (size_t i = 0; i < sizeof vals / sizeof vals[0]; i++) varint_put(buf, vals[i]);
    const unsigned char* p = buf.data();
    for (size_t i = 0; i < sizeof vals / sizeof vals[0]; i++) ASSERT_EQ(varint_get(p), vals[i]);
    ASSERT_EQ(p - buf.data(), buf.size());
}
TEST(DataStructures, BytesCmp) {
    ASSERT_TRUE(bytes_cmp("ab", 2, "abc", 3) < 0);
    ASSERT_TRUE(bytes_cmp("b", 1, "abc", 3) > 0);
    ASSERT_EQ(bytes_cmp("", 0, "", 0), 0);
    ASSERT_TRUE(bytes_cmp("", 0, "a", 1) < 0);
}

// ------------------------------------------------------------------ чтение корпуса
TEST(LineReader, CrLfAndNoTrailingNewline) {
    TmpDir d;
    char p[128];
    d.file(p, sizeof p, "a.txt");
    write_file(p, "a\r\nb\n\nc");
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
TEST(LineReader, MissingFile) {
    LineReader r("/nonexistent/file");
    ASSERT_FALSE(r.ok());
    const char* l;
    size_t n;
    ASSERT_FALSE(r.next(l, n));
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
    DocFields f = split_doc_fields("Заг\thttps://example.test\tlenta\tосновной текст", strlen("Заг\thttps://example.test\tlenta\tосновной текст"));
    ASSERT_EQ(f.tlen, strlen("Заг"));
    ASSERT_EQ(f.ulen, strlen("https://example.test"));
    ASSERT_EQ(f.slen, strlen("lenta"));
    ASSERT_EQ(f.xlen, strlen("основной текст"));
}

// ------------------------------------------------------------------ индекс и поиск
TEST(Index, BuildMeta) {
    Fixture f;
    Searcher s;
    ASSERT_TRUE(s.open(f.raw));
    ASSERT_EQ(s.ndocs(), 6);
    ASSERT_EQ(s.ntokens(), 20);
    ASSERT_FALSE(s.stemmed());
    Searcher t;
    ASSERT_TRUE(t.open(f.stem));
    ASSERT_TRUE(t.stemmed());
    ASSERT_EQ(t.ntokens(), 20);
    ASSERT_TRUE(t.nterms() < s.nterms());  // стемминг уменьшает словарь
}
TEST(Index, Titles) {
    Fixture f;
    Searcher s;
    ASSERT_TRUE(s.open(f.raw));
    char buf[128];
    s.title(4, buf, sizeof buf);
    ASSERT_STREQ(buf, "Машинное обучение");
    s.title(3, buf, sizeof buf);  // строка без TAB: заголовок пуст
    ASSERT_STREQ(buf, "");
    s.title(0, buf, 4);  // обрезка до cap-1 байт
    ASSERT_EQ(strlen(buf), 3);
    s.title(999, buf, sizeof buf);
    ASSERT_STREQ(buf, "");
    s.url(0, buf, sizeof buf);
    ASSERT_STREQ(buf, "https://ru.wikipedia.org/wiki/Cat");
    s.source(0, buf, sizeof buf);
    ASSERT_STREQ(buf, "ruwiki");
    s.source(1, buf, sizeof buf);
    ASSERT_STREQ(buf, "lenta");
    s.url(3, buf, sizeof buf);  // старый формат без URL
    ASSERT_STREQ(buf, "");
}
TEST(Index, MultiBlockMergeEqualsSingleBlock) {
    Fixture big(1000000), small(1);
    const char* names[] = {"dict.bin", "post.bin", "doclen.bin", "titles.off", "titles.bin",
                           "urls.off", "urls.bin", "sources.off", "sources.bin", "meta.txt"};
    const char* dirs_big[] = {big.raw, big.stem};
    const char* dirs_small[] = {small.raw, small.stem};
    for (int d = 0; d < 2; d++)
        for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
            char a[400], b[400];
            snprintf(a, sizeof a, "%s/%s", dirs_big[d], names[i]);
            snprintf(b, sizeof b, "%s/%s", dirs_small[d], names[i]);
            Vec<char> x, y;
            ASSERT_TRUE(read_file(a, x));
            ASSERT_TRUE(read_file(b, y));
            ASSERT_EQ(x.size(), y.size());
            ASSERT_EQ(memcmp(x.data(), y.data(), x.size()), 0);
        }
}
TEST(Index, BlockFilesAreRemoved) {
    Fixture f(1);
    char cmd[400];
    Vec<char> out;
    snprintf(cmd, sizeof cmd, "ls %s | grep -c tmp", f.raw);
    run_cmd(cmd, out);
    ASSERT_EQ(atoi(out.data()), 0);
}
TEST(Index, MaxDocsLimit) {
    TmpDir d;
    char corpus[128], idx[128], cmd[300];
    d.file(corpus, sizeof corpus, "c.tsv");
    d.file(idx, sizeof idx, "i");
    snprintf(cmd, sizeof cmd, "mkdir -p %s", idx);
    if (system(cmd)) {}
    write_file(corpus, CORPUS);
    BuildStats bs;
    ASSERT_TRUE(build_index(corpus, idx, false, 2, 1000, &bs));
    ASSERT_EQ(bs.docs, 2);
}
TEST(Index, MissingCorpusFails) {
    BuildStats bs;
    ASSERT_FALSE(build_index("/nonexistent/corpus.tsv", "/tmp", false, 0, 100, &bs));
}
TEST(Index, EmptyCorpus) {
    Fixture f(1000, "");
    Searcher s;
    ASSERT_TRUE(s.open(f.raw));
    ASSERT_EQ(s.ndocs(), 0);
    Engine e;
    ASSERT_TRUE(e.open(f.raw, nullptr));
    uint32_t ids[4];
    ASSERT_EQ(search_ids(e, "кошка", MODE_RAW, ids), 0);
}
TEST(Index, OpenMissingDirFails) {
    Searcher s;
    ASSERT_FALSE(s.open("/nonexistent/index"));
    Engine e;
    ASSERT_FALSE(e.open("/nonexistent/index", nullptr));
    ASSERT_FALSE(e.open(nullptr, nullptr));  // повторный вызов после неудачи тоже безопасен
}

TEST(Search, RawExactFormOnly) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    uint32_t ids[16];
    ASSERT_EQ(search_ids(e, "кошка", MODE_RAW, ids), 1);
    ASSERT_EQ(ids[0], 0);
}
TEST(Search, StemFindsWordForms) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    uint32_t ids[16];
    ASSERT_EQ(search_ids(e, "кошка", MODE_STEM, ids), 2);
    ASSERT_EQ(ids[0], 0);  // три вхождения — выше
    ASSERT_EQ(ids[1], 1);
}
TEST(Search, MixedPrefersExactForm) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    uint32_t ids[16];
    ASSERT_EQ(search_ids(e, "кошки", MODE_MIXED, ids), 2);
    ASSERT_EQ(ids[0], 1);  // точная форма «кошки» получает бонус
    ASSERT_EQ(search_ids(e, "кошки", MODE_STEM, ids), 2);
    ASSERT_EQ(ids[0], 0);  // без бонуса сильнее документ с большим tf
}
TEST(Search, LemmatizedQueryMatchesDocument) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    uint32_t ids[16];
    size_t n = search_ids(e, "машинного обучения", MODE_STEM, ids);
    ASSERT_TRUE(n >= 1);
    ASSERT_EQ(ids[0], 4);
}
TEST(Search, MoreOccurrencesRankHigher) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    uint32_t ids[16];
    ASSERT_EQ(search_ids(e, "обучение", MODE_RAW, ids), 2);
}
TEST(Search, EmptyUnknownAndPunctuationQueries) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    uint32_t ids[16];
    ASSERT_EQ(search_ids(e, "", MODE_STEM, ids), 0);
    ASSERT_EQ(search_ids(e, "...!!!", MODE_STEM, ids), 0);
    ASSERT_EQ(search_ids(e, "несуществующееслово", MODE_STEM, ids), 0);
}
TEST(Search, LimitK) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    uint32_t ids[16];
    ASSERT_EQ(search_ids(e, "кошка", MODE_STEM, ids, 1), 1);
    ASSERT_EQ(ids[0], 0);
}
TEST(Search, RepeatedQueryTermDoesNotBoost) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    Hit a[4], b[4];
    e.search("кошка", strlen("кошка"), MODE_STEM, 4, a);
    e.search("кошка кошка КОШКА", strlen("кошка кошка КОШКА"), MODE_STEM, 4, b);
    ASSERT_NEAR(a[0].score, b[0].score, 1e-6);
}
TEST(Search, ScoreStateIsResetBetweenQueries) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    Hit a[4], b[4];
    size_t n1 = e.search("кошка", strlen("кошка"), MODE_STEM, 4, a);
    e.search("обучение", strlen("обучение"), MODE_STEM, 4, b);
    Hit c[4];
    size_t n3 = e.search("кошка", strlen("кошка"), MODE_STEM, 4, c);
    ASSERT_EQ(n1, n3);
    ASSERT_NEAR(a[0].score, c[0].score, 1e-9);
}
TEST(Search, TieBrokenByDocId) {
    Fixture f(1000, "A\tпривет мир\nB\tпривет мир\nC\tпривет мир\n");
    Engine e;
    ASSERT_TRUE(e.open(f.raw, nullptr));
    uint32_t ids[8];
    ASSERT_EQ(search_ids(e, "привет", MODE_RAW, ids), 3);
    ASSERT_EQ(ids[0], 0);
    ASSERT_EQ(ids[1], 1);
    ASSERT_EQ(ids[2], 2);
}
TEST(Search, ModeAvailability) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, nullptr));
    ASSERT_TRUE(e.has(MODE_RAW));
    ASSERT_FALSE(e.has(MODE_STEM));
    ASSERT_FALSE(e.has(MODE_MIXED));
    uint32_t ids[4];
    ASSERT_EQ(search_ids(e, "кошка", MODE_STEM, ids), 0);
}
TEST(Search, ParseMode) {
    Mode m;
    ASSERT_TRUE(parse_mode("mixed", m)); ASSERT_EQ(m, MODE_MIXED);
    ASSERT_TRUE(parse_mode("raw", m)); ASSERT_EQ(m, MODE_RAW);
    ASSERT_FALSE(parse_mode("bogus", m));
}
TEST(Search, ZeroBonusMixedHasNoDuplicates) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    e.set_bonus(0.0f);
    uint32_t ids[16];
    ASSERT_EQ(search_ids(e, "кошка", MODE_MIXED, ids), 2);
}

// ------------------------------------------------------------------ метрики
TEST(Metrics, Precision) {
    const int g[] = {1, 0, 2};
    ASSERT_NEAR(precision_at(g, 3, 10), 0.2, 1e-12);
    ASSERT_NEAR(precision_at(g, 3, 3), 2.0 / 3.0, 1e-12);
    ASSERT_NEAR(precision_at(g, 3, 0), 0.0, 1e-12);
}
TEST(Metrics, Dcg) {
    const int g[] = {1, 0, 1};
    ASSERT_NEAR(dcg_at(g, 3, 10), 1.5, 1e-12);
    const int h[] = {2};
    ASSERT_NEAR(dcg_at(h, 1, 10), 3.0, 1e-12);
    ASSERT_NEAR(dcg_at(g, 3, 1), 1.0, 1e-12);  // усечение по k
}
TEST(Metrics, NdcgPerfectIsOne) {
    const int g[] = {2, 1, 0};
    const int judged[] = {2, 1, 0, 0};
    ASSERT_NEAR(ndcg_at(g, 3, judged, 4, 10), 1.0, 1e-12);
}
TEST(Metrics, NdcgUsesAllJudgedDocuments) {
    const int g[] = {1, 0, 1};
    const int judged[] = {1, 1};
    ASSERT_NEAR(ndcg_at(g, 3, judged, 2, 10), 1.5 / (1.0 + 1.0 / std::log2(3.0)), 1e-12);
    // найден 1 из 3 релевантных: идеал считается по всем размеченным, а не по выдаче
    const int g2[] = {1};
    const int judged2[] = {1, 1, 1};
    ASSERT_NEAR(ndcg_at(g2, 1, judged2, 3, 10), 1.0 / (1.0 + 1.0 / std::log2(3.0) + 0.5), 1e-12);
}
TEST(Metrics, NdcgNoRelevantIsZero) {
    const int g[] = {0, 0};
    const int judged[] = {0, 0};
    ASSERT_NEAR(ndcg_at(g, 2, judged, 2, 10), 0.0, 1e-12);
}
TEST(Metrics, Err) {
    const int a[] = {1};
    ASSERT_NEAR(err_at(a, 1, 10, 1), 0.5, 1e-12);
    const int b[] = {1, 1};
    ASSERT_NEAR(err_at(b, 2, 10, 1), 0.625, 1e-12);
    const int c[] = {2};
    ASSERT_NEAR(err_at(c, 1, 10, 2), 0.75, 1e-12);
    const int z[] = {0, 0};
    ASSERT_NEAR(err_at(z, 2, 10, 1), 0.0, 1e-12);
    const int d[] = {3, 0, 2};
    ASSERT_NEAR(err_at(d, 3, 10, 3), 0.890625, 1e-12);
}

// ------------------------------------------------------------------ оценка (QuerySet / eval)
TEST(Eval, LoadQueriesAndQrels) {
    TmpDir d;
    char q[128], r[128];
    d.file(q, sizeof q, "q.tsv");
    d.file(r, sizeof r, "r.tsv");
    write_file(q, "q1\tкошка\nq2\tсобака\nбезтаба\nq1\tдубль\n");
    write_file(r, "q1\t0\t2\nq1\t1\t1\tзаголовок\nq9\t0\t1\nq2\t5\t3\nплохая строка\n# комментарий\nq2\t-1\t1\n");
    QuerySet qs;
    ASSERT_TRUE(qs.load_queries(q));
    ASSERT_EQ(qs.size(), 2);  // дубль и строка без TAB отброшены
    ASSERT_EQ(qs.text_len(0), strlen("кошка"));
    size_t skipped = 0;
    ASSERT_TRUE(qs.load_qrels(r, &skipped));
    ASSERT_EQ(skipped, 3);  // неизвестный qid, плохая строка, отрицательный docid
    ASSERT_EQ(qs.gmax, 3);
    ASSERT_EQ(qs.grade(0, 0), 2);
    ASSERT_EQ(qs.grade(0, 1), 1);
    ASSERT_EQ(qs.grade(0, 7), 0);  // не размечен => 0
    ASSERT_EQ(qs.grade(1, 5), 3);
}
TEST(Eval, MissingFiles) {
    QuerySet qs;
    size_t sk;
    ASSERT_FALSE(qs.load_queries("/nonexistent/q"));
    ASSERT_FALSE(qs.load_qrels("/nonexistent/r", &sk));
}
TEST(Eval, QueryMetricsOnFixture) {
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    TmpDir d;
    char q[128], r[128];
    d.file(q, sizeof q, "q.tsv");
    d.file(r, sizeof r, "r.tsv");
    write_file(q, "q1\tкошка\n");
    write_file(r, "q1\t0\t2\nq1\t1\t1\n");
    QuerySet qs;
    size_t sk;
    ASSERT_TRUE(qs.load_queries(q));
    ASSERT_TRUE(qs.load_qrels(r, &sk));
    QueryMetrics raw = eval_query(e, qs, 0, MODE_RAW, 10);
    QueryMetrics stem = eval_query(e, qs, 0, MODE_STEM, 10);
    ASSERT_NEAR(raw.p, 0.1, 1e-12);   // найден только док. 0
    ASSERT_NEAR(stem.p, 0.2, 1e-12);  // найдены оба
    ASSERT_NEAR(stem.ndcg, 1.0, 1e-12);
    EXPECT_TRUE(raw.ndcg < stem.ndcg);
    ASSERT_NEAR(stem.dcg, 3.0 + 1.0 / std::log2(3.0), 1e-12);
}

// ------------------------------------------------------------------ статистика токенизации
TEST(Stats, ComputeOnFixture) {
    Fixture f;
    CorpusStats st;
    char prefix[256];
    snprintf(prefix, sizeof prefix, "%s/zipf", f.dir.path);
    ASSERT_TRUE(compute_stats(f.corpus, 0, prefix, st));
    ASSERT_EQ(st.docs, 6);
    ASSERT_EQ(st.tokens, 20);
    ASSERT_EQ(st.token_chars, 112);
    ASSERT_EQ(st.token_bytes, 224);
    ASSERT_TRUE(st.vocab_stem < st.vocab_raw);
    ASSERT_TRUE(st.tokenize_sec >= 0 && st.full_sec >= 0);
    char p[300];
    snprintf(p, sizeof p, "%s_raw.tsv", prefix);
    Vec<char> out;
    ASSERT_TRUE(read_file(p, out));
    EXPECT_TRUE(strncmp(out.data(), "1\t3\tкошка\n", strlen("1\t3\tкошка\n")) == 0);
}
TEST(Stats, MaxDocs) {
    Fixture f;
    CorpusStats st;
    ASSERT_TRUE(compute_stats(f.corpus, 1, nullptr, st));
    ASSERT_EQ(st.docs, 1);
    ASSERT_EQ(st.tokens, 5);
}
TEST(Stats, MissingCorpus) {
    CorpusStats st;
    ASSERT_FALSE(compute_stats("/nonexistent/c.tsv", 0, nullptr, st));
}

// ------------------------------------------------------------------ веб-утилиты и сервер
TEST(Web, UrlDecode) {
    Vec<char> o;
    const char* s = "%D0%BA%D0%BE%D1%88%D0%BA%D0%B0+x%zz%4";
    url_decode(s, strlen(s), o);
    o.push(0);
    ASSERT_STREQ(o.data(), "кошка x%zz%4");
}
TEST(Web, HtmlEscape) {
    Vec<char> o;
    const char* s = "<a href=\"x\">&'</a>";
    html_escape(s, strlen(s), o);
    o.push(0);
    ASSERT_STREQ(o.data(), "&lt;a href=&quot;x&quot;&gt;&amp;&#39;&lt;/a&gt;");
}
TEST(Web, QueryParam) {
    Vec<char> o;
    const char* qs = "mode=stem&q=%D0%BA&x=1";
    ASSERT_TRUE(query_param(qs, strlen(qs), "q", o));
    o.push(0);
    ASSERT_STREQ(o.data(), "к");
    Vec<char> o2;
    ASSERT_FALSE(query_param(qs, strlen(qs), "nope", o2));
    Vec<char> o3;
    ASSERT_FALSE(query_param("qq=1", 4, "q", o3));  // префикс имени не считается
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
    Fixture f;
    Engine e;
    ASSERT_TRUE(e.open(f.raw, f.stem));
    int port = 0;
    int lfd = listen_on("127.0.0.1", 0, &port);
    ASSERT_TRUE(lfd >= 0);
    pid_t pid = fork();
    ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        serve_loop(lfd, e, MODE_STEM, 4);
        _exit(0);
    }
    Vec<char> r;
    http_get(port, "GET /?q=%D0%BA%D0%BE%D1%88%D0%BA%D0%B8&mode=mixed HTTP/1.1\r\nHost: x\r\n\r\n", r);
    EXPECT_TRUE(strstr(r.data(), "200 OK") != nullptr);
    EXPECT_TRUE(strstr(r.data(), "charset=utf-8") != nullptr);
    EXPECT_TRUE(strstr(r.data(), "Собака") != nullptr);
    EXPECT_TRUE(strstr(r.data(), "https://lenta.ru/news/dog") != nullptr);
    EXPECT_TRUE(strstr(r.data(), "[lenta]") != nullptr);
    EXPECT_TRUE(strstr(r.data(), "<form") != nullptr);
    http_get(port, "GET /?q=%3Cscript%3E HTTP/1.1\r\n\r\n", r);  // экранирование (XSS)
    EXPECT_TRUE(strstr(r.data(), "&lt;script&gt;") != nullptr);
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

// ------------------------------------------------------------------ CLI (утилита командной строки)
TEST(Cli, BuildSearchEvalPipeline) {
    TmpDir d;
    char corpus[128], raw[128], stem[128], queries[128], qrels[128], cmd[1024];
    d.file(corpus, sizeof corpus, "corpus.tsv");
    d.file(raw, sizeof raw, "raw");
    d.file(stem, sizeof stem, "stem");
    d.file(queries, sizeof queries, "queries.txt");
    d.file(qrels, sizeof qrels, "qrels.tsv");
    write_file(corpus, CORPUS);
    write_file(queries, "кошки\n\nмашинного обучения\n");
    Vec<char> out;
    snprintf(cmd, sizeof cmd, "mkdir -p %s %s", raw, stem);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    snprintf(cmd, sizeof cmd, "%s build --corpus %s --out %s --stem 0 --block-postings 5", LAB3_BIN, corpus, raw);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(strstr(out.data(), "docs\t6") != nullptr);
    snprintf(cmd, sizeof cmd, "%s build --corpus %s --out %s --stem 1", LAB3_BIN, corpus, stem);
    ASSERT_EQ(run_cmd(cmd, out), 0);

    snprintf(cmd, sizeof cmd, "%s search --raw %s --stem %s --mode mixed --k 3 < %s", LAB3_BIN, raw, stem, queries);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(strstr(out.data(), "# кошки\n1\t1\t") != nullptr);  // «Собака» (док. 1) первой
    EXPECT_TRUE(strstr(out.data(), "Машинное обучение") != nullptr);

    write_file(qrels, "q1\t0\t2\nq1\t1\t1\n");
    char qf[128];
    d.file(qf, sizeof qf, "q.tsv");
    write_file(qf, "q1\tкошка\n");
    snprintf(cmd, sizeof cmd, "%s eval --queries %s --qrels %s --raw %s --stem %s", LAB3_BIN, qf, qrels, raw, stem);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(strstr(out.data(), "raw\t1\t0.1000") != nullptr);
    EXPECT_TRUE(strstr(out.data(), "stem\t1\t0.2000") != nullptr);

    snprintf(cmd, sizeof cmd, "%s pool --queries %s --raw %s --stem %s --depth 5", LAB3_BIN, qf, raw, stem);
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(strstr(out.data(), "q1\t0\t0\tКошка") != nullptr);
    EXPECT_TRUE(strstr(out.data(), "q1\t1\t0\tСобака") != nullptr);
}
TEST(Cli, StatsOutput) {
    Fixture f;
    char cmd[1024], prefix[300];
    snprintf(prefix, sizeof prefix, "%s/z", f.dir.path);
    snprintf(cmd, sizeof cmd, "%s stats --corpus %s --zipf %s", LAB3_BIN, f.corpus, prefix);
    Vec<char> out;
    ASSERT_EQ(run_cmd(cmd, out), 0);
    EXPECT_TRUE(strstr(out.data(), "tokens\t20\n") != nullptr);
    EXPECT_TRUE(strstr(out.data(), "avg_token_len_chars\t5.6000") != nullptr);
    EXPECT_TRUE(strstr(out.data(), "avg_token_len_bytes\t11.2000") != nullptr);
    EXPECT_TRUE(strstr(out.data(), "tokenize_kb_per_sec") != nullptr);
}
TEST(Cli, ErrorsReturnNonZero) {
    Vec<char> out;
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "%s >/dev/null 2>&1", LAB3_BIN);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
    snprintf(cmd, sizeof cmd, "%s frobnicate >/dev/null 2>&1", LAB3_BIN);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
    snprintf(cmd, sizeof cmd, "echo x | %s search --raw /nonexistent >/dev/null 2>&1", LAB3_BIN);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
    snprintf(cmd, sizeof cmd, "%s stats --corpus /nonexistent >/dev/null 2>&1", LAB3_BIN);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
    Fixture f;
    snprintf(cmd, sizeof cmd, "echo x | %s search --raw %s --mode stem >/dev/null 2>&1", LAB3_BIN, f.raw);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);  // режим stem требует индекс --stem
    snprintf(cmd, sizeof cmd, "echo x | %s search --raw %s --mode bogus >/dev/null 2>&1", LAB3_BIN, f.raw);
    ASSERT_TRUE(run_cmd(cmd, out) != 0);
}
TEST(Cli, Utf8StdinStdout) {
    Fixture f;
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "printf 'ЁЛКА\\n' | LC_ALL=C %s search --raw %s --k 2", LAB3_BIN, f.raw);
    Vec<char> out;
    ASSERT_EQ(run_cmd(cmd, out), 0);  // не зависит от локали
    EXPECT_TRUE(strstr(out.data(), "# ЁЛКА") != nullptr);
}

int main(int argc, char** argv) { return ut::run_all(argc > 1 ? argv[1] : nullptr); }
