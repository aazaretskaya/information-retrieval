// Модульные и интеграционные тесты ЛР №9. Все тесты написаны на C++.
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "index_builder.h"
#include "unittest.h"
#include "web.h"

#ifndef LR9_BIN
#define LR9_BIN "./lr9"
#endif

using namespace lab;

struct TemporaryDirectory {
    char path[64];
    TemporaryDirectory() {
        strcpy(path, "/tmp/lr9_test_XXXXXX");
        if (!mkdtemp(path)) die("mkdtemp failed");
    }
    ~TemporaryDirectory() {
        char command[128];
        snprintf(command, sizeof command, "rm -rf %s", path);
        if (system(command)) {}
    }
    void child(char* out, size_t cap, const char* name) const { snprintf(out, cap, "%s/%s", path, name); }
};

static void write_text(const char* path, const char* text) {
    FILE* file = fopen(path, "wb");
    if (!file) die("cannot create test file");
    fwrite(text, 1, strlen(text), file);
    fclose(file);
}

static int run_command(const char* command, Vec<char>& output) {
    output.clear();
    FILE* pipe = popen(command, "r");
    if (!pipe) return -1;
    char buffer[4096];
    size_t got;
    while ((got = fread(buffer, 1, sizeof buffer, pipe)) > 0) output.append(buffer, got);
    output.push(0);
    int status = pclose(pipe);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static bool contains(const Vec<char>& text, const char* fragment) {
    return text.data() && strstr(text.data(), fragment) != nullptr;
}

static const char* TEST_CORPUS =
    "Булев поиск\thttps://ru.wikipedia.org/wiki/Булев_поиск\truwiki\tбулев поиск индекс запрос\n"
    "Поисковый индекс\thttps://ru.wikipedia.org/wiki/Поисковый_индекс\truwiki\tпоиск индекс документ\n"
    "Логика\thttps://ru.wikipedia.org/wiki/Логика\truwiki\tбулева логика оператор\n"
    "Машинное обучение\thttps://ru.wikipedia.org/wiki/Машинное_обучение\truwiki\tмашинное обучение модель\n"
    "Поиск и обучение\thttps://lenta.ru/articles/search-learning/\tlenta\tпоиск обучение документ\n"
    "Программирование\thttps://lenta.ru/articles/programming/\tlenta\tc++ алгоритм индекс\n"
    "Пустой документ\thttps://example.test/empty\truwiki\t\n";

struct SearchFixture {
    TemporaryDirectory temporary;
    char corpus[128], index_dir[128];
    IndexReader index;
    explicit SearchFixture(bool stem = false) {
        temporary.child(corpus, sizeof corpus, "corpus.tsv");
        temporary.child(index_dir, sizeof index_dir, "index");
        ASSERT_DIRECTORY();
        write_text(corpus, TEST_CORPUS);
        BuildStats stats;
        if (!build_index(corpus, index_dir, stem, ALGO_SPIMI, 0, 3, &stats)) die("test index build failed");
        if (!index.open(index_dir)) die("test index open failed");
    }
private:
    void ASSERT_DIRECTORY() {
        char command[192];
        snprintf(command, sizeof command, "mkdir %s", index_dir);
        if (system(command)) die("test mkdir failed");
    }
};

static bool search(const IndexReader& index, const char* query, Vec<uint32_t>& docs,
                   QueryError* returned_error = nullptr, QueryStats* returned_stats = nullptr,
                   const SynonymDictionary* synonyms = nullptr, Vec<char>* trace = nullptr) {
    QueryError error;
    QueryStats stats;
    bool ok = boolean_search(index, query, strlen(query), docs, error, stats, synonyms, trace);
    if (returned_error) *returned_error = error;
    if (returned_stats) *returned_stats = stats;
    return ok;
}

static void assert_docs(const Vec<uint32_t>& docs, const uint32_t* expected, size_t count) {
    ASSERT_EQ(docs.size(), count);
    for (size_t i = 0; i < count; i++) ASSERT_EQ(docs[i], expected[i]);
}

TEST(IndexMetadata, ReadsTitleUrlAndSource) {
    SearchFixture fixture;
    char title[128], url[256], source[32];
    ASSERT_EQ(fixture.index.title(0, title, sizeof title), strlen("Булев поиск"));
    fixture.index.url(0, url, sizeof url);
    fixture.index.source(0, source, sizeof source);
    ASSERT_STREQ(title, "Булев поиск");
    ASSERT_STREQ(url, "https://ru.wikipedia.org/wiki/Булев_поиск");
    ASSERT_STREQ(source, "ruwiki");
    fixture.index.source(5, source, sizeof source);
    ASSERT_STREQ(source, "lenta");
}

// ------------------------------------------------------------------ операции над множествами
TEST(SetOperations, Intersection) {
    Vec<uint32_t> a, b, out;
    uint32_t av[] = {1, 2, 4, 8}, bv[] = {0, 2, 3, 8, 9};
    a.append(av, 4); b.append(bv, 5);
    set_intersection(a, b, out);
    uint32_t expected[] = {2, 8};
    assert_docs(out, expected, 2);
}

TEST(SetOperations, Union) {
    Vec<uint32_t> a, b, out;
    uint32_t av[] = {1, 2, 8}, bv[] = {0, 2, 3, 8, 9};
    a.append(av, 3); b.append(bv, 5);
    set_union(a, b, out);
    uint32_t expected[] = {0, 1, 2, 3, 8, 9};
    assert_docs(out, expected, 6);
}

TEST(SetOperations, Difference) {
    Vec<uint32_t> a, b, out;
    uint32_t av[] = {1, 2, 4, 8}, bv[] = {0, 2, 3, 8, 9};
    a.append(av, 4); b.append(bv, 5);
    set_difference(a, b, out);
    uint32_t expected[] = {1, 4};
    assert_docs(out, expected, 2);
}

TEST(SetOperations, Complement) {
    Vec<uint32_t> a, out;
    uint32_t av[] = {1, 3, 6};
    a.append(av, 3);
    set_complement(a, 8, out);
    uint32_t expected[] = {0, 2, 4, 5, 7};
    assert_docs(out, expected, 5);
}

TEST(SetOperations, EmptyInputs) {
    Vec<uint32_t> a, b, out;
    set_intersection(a, b, out); ASSERT_TRUE(out.empty());
    set_union(a, b, out); ASSERT_TRUE(out.empty());
    set_difference(a, b, out); ASSERT_TRUE(out.empty());
    set_complement(a, 3, out);
    uint32_t expected[] = {0, 1, 2};
    assert_docs(out, expected, 3);
}

TEST(SetOperations, LargeLinearMerge) {
    Vec<uint32_t> even, thirds, out;
    for (uint32_t i = 0; i < 200000; i++) {
        if (i % 2 == 0) even.push(i);
        if (i % 3 == 0) thirds.push(i);
    }
    set_intersection(even, thirds, out);
    ASSERT_EQ(out.size(), 33334);
    ASSERT_EQ(out[0], 0);
    ASSERT_EQ(out.back(), 199998);
}

// ------------------------------------------------------------------ лексический анализ и синтаксис
TEST(Lexer, EnglishOperatorsIgnoreCase) {
    const char* query = "a aNd b OR NoT c";
    QueryLexer lexer(query, strlen(query));
    ASSERT_EQ(lexer.next().kind, QT_TERM);
    ASSERT_EQ(lexer.next().kind, QT_AND);
    ASSERT_EQ(lexer.next().kind, QT_TERM);
    ASSERT_EQ(lexer.next().kind, QT_OR);
    ASSERT_EQ(lexer.next().kind, QT_NOT);
    ASSERT_EQ(lexer.next().kind, QT_TERM);
    ASSERT_EQ(lexer.next().kind, QT_END);
}

TEST(Lexer, RussianOperators) {
    const char* query = "поиск И индекс ИЛИ НЕ документ";
    QueryLexer lexer(query, strlen(query));
    ASSERT_EQ(lexer.next().kind, QT_TERM);
    ASSERT_EQ(lexer.next().kind, QT_AND);
    ASSERT_EQ(lexer.next().kind, QT_TERM);
    ASSERT_EQ(lexer.next().kind, QT_OR);
    ASSERT_EQ(lexer.next().kind, QT_NOT);
    ASSERT_EQ(lexer.next().kind, QT_TERM);
}

TEST(Lexer, ParenthesesWithoutSpaces) {
    QueryLexer lexer("(a OR b)AND(c)", 15);
    ASSERT_EQ(lexer.next().kind, QT_LPAREN);
    ASSERT_EQ(lexer.next().kind, QT_TERM);
    ASSERT_EQ(lexer.next().kind, QT_OR);
    ASSERT_EQ(lexer.next().kind, QT_TERM);
    ASSERT_EQ(lexer.next().kind, QT_RPAREN);
    ASSERT_EQ(lexer.next().kind, QT_AND);
    ASSERT_EQ(lexer.next().kind, QT_LPAREN);
}

TEST(Parser, EmptyQueryRejected) {
    QueryError error;
    QueryParser parser("   ", 3, error);
    ASSERT_EQ(parser.parse(), -1);
    ASSERT_EQ(error.code, QERR_EMPTY);
}

TEST(Parser, MissingOperandRejected) {
    QueryError error;
    QueryParser parser("a AND OR b", 10, error);
    ASSERT_EQ(parser.parse(), -1);
    ASSERT_EQ(error.code, QERR_EXPECTED_OPERAND);
}

TEST(Parser, MissingClosingParenthesisRejected) {
    QueryError error;
    QueryParser parser("(a OR b", 7, error);
    ASSERT_EQ(parser.parse(), -1);
    ASSERT_EQ(error.code, QERR_EXPECTED_RPAREN);
}

TEST(Parser, EmptyParenthesesRejected) {
    QueryError error;
    QueryParser parser("()", 2, error);
    ASSERT_EQ(parser.parse(), -1);
    ASSERT_EQ(error.code, QERR_EXPECTED_OPERAND);
}

TEST(Parser, ExtraClosingParenthesisRejected) {
    QueryError error;
    QueryParser parser("a)", 2, error);
    ASSERT_EQ(parser.parse(), -1);
    ASSERT_EQ(error.code, QERR_UNEXPECTED_TOKEN);
}

// ------------------------------------------------------------------ семантика поиска
TEST(Search, SingleTerm) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "поиск", docs));
    uint32_t expected[] = {0, 1, 4};
    assert_docs(docs, expected, 3);
}

TEST(Search, And) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "поиск AND индекс", docs));
    uint32_t expected[] = {0, 1};
    assert_docs(docs, expected, 2);
}

TEST(Search, Or) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "поиск OR обучение", docs));
    uint32_t expected[] = {0, 1, 3, 4};
    assert_docs(docs, expected, 4);
}

TEST(Search, Not) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "NOT поиск", docs));
    uint32_t expected[] = {2, 3, 5, 6};
    assert_docs(docs, expected, 4);
}

TEST(Search, AndNot) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "поиск AND NOT индекс", docs));
    uint32_t expected[] = {4};
    assert_docs(docs, expected, 1);
}

TEST(Search, OperatorPrecedence) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "поиск OR индекс AND c++", docs));
    uint32_t expected[] = {0, 1, 4, 5};
    assert_docs(docs, expected, 4);
}

TEST(Search, ParenthesesOverridePrecedence) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "(поиск OR индекс) AND c++", docs));
    uint32_t expected[] = {5};
    assert_docs(docs, expected, 1);
}

TEST(Search, ImplicitAnd) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "поиск индекс", docs));
    uint32_t expected[] = {0, 1};
    assert_docs(docs, expected, 2);
}

TEST(Search, RussianOperatorsEvaluate) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "поиск И НЕ индекс", docs));
    uint32_t expected[] = {4};
    assert_docs(docs, expected, 1);
}

TEST(Search, UnknownTermIsEmptySet) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "несуществующий AND поиск", docs));
    ASSERT_TRUE(docs.empty());
}

TEST(Search, UnknownOrKnown) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "несуществующий OR c++", docs));
    uint32_t expected[] = {5};
    assert_docs(docs, expected, 1);
}

TEST(Search, DoubleNot) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "NOT NOT поиск", docs));
    uint32_t expected[] = {0, 1, 4};
    assert_docs(docs, expected, 3);
}

TEST(Search, EmptyResult) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "поиск AND логика", docs));
    ASSERT_TRUE(docs.empty());
}

TEST(Search, BadCompoundTermRejected) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    QueryError error;
    ASSERT_FALSE(search(fixture.index, "машинное-обучение", docs, &error));
    ASSERT_EQ(error.code, QERR_BAD_TERM);
}

TEST(Search, StemmedIndexUsesSameNormalization) {
    SearchFixture fixture(true);
    Vec<uint32_t> one, two;
    ASSERT_TRUE(search(fixture.index, "поиск", one));
    ASSERT_TRUE(search(fixture.index, "поиска", two));
    ASSERT_EQ(one.size(), two.size());
    for (size_t i = 0; i < one.size(); i++) ASSERT_EQ(one[i], two[i]);
}

TEST(Search, StatisticsCountListsAndMerges) {
    SearchFixture fixture;
    Vec<uint32_t> docs;
    QueryStats stats;
    ASSERT_TRUE(search(fixture.index, "поиск AND индекс OR c++", docs, nullptr, &stats));
    ASSERT_EQ(stats.dictionary_lookups, 3);
    ASSERT_EQ(stats.lists_read, 3);
    ASSERT_EQ(stats.merge_operations, 2);
    ASSERT_EQ(stats.postings_read, 7);
}

// ------------------------------------------------------------------ словарь синонимов и поисковый менеджер
static bool load_test_synonyms(const TemporaryDirectory& temporary, bool stem,
                               SynonymDictionary& dictionary, char* path, size_t cap) {
    temporary.child(path, cap, "synonyms.tsv");
    write_text(path,
        "# одна группа на строку\n"
        "поиск\tрозыск\tмодель\n"
        "обучение\tучеба\n"
        "врач\tдоктор\n");
    SynonymLoadError error;
    return dictionary.load(path, stem, error);
}

TEST(Synonyms, LoadsGroupsAndTerms) {
    TemporaryDirectory temporary;
    SynonymDictionary dictionary;
    char path[128];
    ASSERT_TRUE(load_test_synonyms(temporary, false, dictionary, path, sizeof path));
    ASSERT_EQ(dictionary.group_count(), 3);
    ASSERT_EQ(dictionary.term_count(), 7);
}

TEST(Synonyms, ExpansionIsSymmetric) {
    SearchFixture fixture;
    SynonymDictionary dictionary;
    char path[128];
    ASSERT_TRUE(load_test_synonyms(fixture.temporary, false, dictionary, path, sizeof path));
    Vec<uint32_t> from_search, from_model;
    ASSERT_TRUE(search(fixture.index, "поиск", from_search, nullptr, nullptr, &dictionary));
    ASSERT_TRUE(search(fixture.index, "модель", from_model, nullptr, nullptr, &dictionary));
    uint32_t expected[] = {0, 1, 3, 4};
    assert_docs(from_search, expected, 4);
    assert_docs(from_model, expected, 4);
}

TEST(Synonyms, ExpansionRespectsBooleanAnd) {
    SearchFixture fixture;
    SynonymDictionary dictionary;
    char path[128];
    ASSERT_TRUE(load_test_synonyms(fixture.temporary, false, dictionary, path, sizeof path));
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "поиск AND обучение", docs, nullptr, nullptr, &dictionary));
    uint32_t expected[] = {3, 4};
    assert_docs(docs, expected, 2);
}

TEST(Synonyms, ExpansionUnderNotExcludesWholeGroup) {
    SearchFixture fixture;
    SynonymDictionary dictionary;
    char path[128];
    ASSERT_TRUE(load_test_synonyms(fixture.temporary, false, dictionary, path, sizeof path));
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "NOT поиск", docs, nullptr, nullptr, &dictionary));
    uint32_t expected[] = {2, 5, 6};
    assert_docs(docs, expected, 3);
}

TEST(Synonyms, ReportsExpansionAndStatistics) {
    SearchFixture fixture;
    SynonymDictionary dictionary;
    char path[128];
    ASSERT_TRUE(load_test_synonyms(fixture.temporary, false, dictionary, path, sizeof path));
    Vec<uint32_t> docs;
    Vec<char> trace;
    QueryStats stats;
    ASSERT_TRUE(search(fixture.index, "поиск", docs, nullptr, &stats, &dictionary, &trace));
    trace.push(0);
    ASSERT_STREQ(trace.data(), "поиск -> (поиск OR розыск OR модель)");
    ASSERT_EQ(stats.expanded_terms, 1);
    ASSERT_EQ(stats.synonyms_added, 2);
    ASSERT_EQ(stats.dictionary_lookups, 3);
}

TEST(Synonyms, RejectsPhraseAsDictionaryElement) {
    TemporaryDirectory temporary;
    char path[128];
    temporary.child(path, sizeof path, "bad.tsv");
    write_text(path, "поиск информации\tрозыск\n");
    SynonymDictionary dictionary;
    SynonymLoadError error;
    ASSERT_FALSE(dictionary.load(path, false, error));
    ASSERT_EQ(error.line, 1);
}

TEST(Synonyms, StemmedDictionaryUsesIndexNormalization) {
    SearchFixture fixture(true);
    char path[128];
    fixture.temporary.child(path, sizeof path, "stemmed.tsv");
    write_text(path, "поиск\tмодель\n");
    SynonymDictionary dictionary;
    SynonymLoadError error;
    ASSERT_TRUE(dictionary.load(path, true, error));
    Vec<uint32_t> docs;
    ASSERT_TRUE(search(fixture.index, "поиска", docs, nullptr, nullptr, &dictionary));
    uint32_t expected[] = {0, 1, 3, 4};
    assert_docs(docs, expected, 4);
}

TEST(Synonyms, FullDictionaryHasExpectedSizeAfterStemming) {
    SynonymDictionary dictionary;
    SynonymLoadError error;
    ASSERT_TRUE(dictionary.load("data/synonyms.tsv", true, error));
    ASSERT_EQ(dictionary.group_count(), 100);
    ASSERT_EQ(dictionary.term_count(), 297);
}

// ------------------------------------------------------------------ HTML и HTTP
TEST(Web, EscapesQueryAndTitles) {
    SearchFixture fixture;
    Vec<char> html;
    const char* query = "поиск OR <script>";
    render_search_page(fixture.index, query, strlen(query), html);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "&lt;script&gt;") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "<script>") == nullptr);
}

TEST(Web, RendersSearchResults) {
    SearchFixture fixture;
    Vec<char> html;
    const char* query = "поиск AND индекс";
    render_search_page(fixture.index, query, strlen(query), html);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "Найдено: 2") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "Булев поиск") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "Поисковый индекс") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "href=\"https://ru.wikipedia.org/wiki/Булев_поиск\"") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "target=\"_blank\"") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "Wikipedia") != nullptr);
}

TEST(Web, SynonymModeShowsComparisonForSameQuery) {
    SearchFixture fixture;
    SynonymDictionary dictionary;
    char path[128];
    ASSERT_TRUE(load_test_synonyms(fixture.temporary, false, dictionary, path, sizeof path));
    Vec<char> html;
    const char* query = "поиск";
    render_search_page(fixture.index, query, strlen(query), html, &dictionary, WEB_SYNONYMS);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "value=\"synonyms\" checked") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "value=\"baseline\"") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "поиск -&gt; (поиск OR розыск OR модель)") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "<span class=\"stat-value\">3</span><span class=\"stat-label\">без синонимов") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "<span class=\"stat-value\">4</span><span class=\"stat-label\">с синонимами") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "<strong>+1</strong>") != nullptr);
}

TEST(Web, BaselineModeShowsBaselineResultsAndComparison) {
    SearchFixture fixture;
    SynonymDictionary dictionary;
    char path[128];
    ASSERT_TRUE(load_test_synonyms(fixture.temporary, false, dictionary, path, sizeof path));
    Vec<char> html;
    const char* query = "поиск";
    render_search_page(fixture.index, query, strlen(query), html, &dictionary, WEB_BASELINE);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "value=\"baseline\" checked") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "Найдено: 3") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "<span class=\"stat-value\">4</span><span class=\"stat-label\">с синонимами") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "<div class=\"expansion\">") == nullptr);
}

TEST(Web, RendersSyntaxError) {
    SearchFixture fixture;
    Vec<char> html;
    const char* query = "поиск AND";
    render_search_page(fixture.index, query, strlen(query), html);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "Ошибка в позиции") != nullptr);
}

TEST(Web, UrlDecodeUtf8) {
    Vec<char> decoded;
    url_decode("%D0%BF%D0%BE%D0%B8%D1%81%D0%BA+AND+index", 44, decoded);
    decoded.push(0);
    ASSERT_STREQ(decoded.data(), "поиск AND index");
}

TEST(Web, QueryParameterSelection) {
    Vec<char> value;
    const char* text = "x=1&q=a%20AND%20b&z=2";
    ASSERT_TRUE(query_parameter(text, strlen(text), "q", value));
    value.push(0);
    ASSERT_STREQ(value.data(), "a AND b");
}

// ------------------------------------------------------------------ интерфейс командной строки
TEST(Cli, SearchFromStandardInput) {
    SearchFixture fixture;
    char command[512];
    snprintf(command, sizeof command, "printf 'поиск AND индекс\\n' | %s search --index %s --expand 0 --limit 10", LR9_BIN, fixture.index_dir);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 0);
    ASSERT_TRUE(contains(output, "STATUS\tOK"));
    ASSERT_TRUE(contains(output, "MATCHES\t2"));
    ASSERT_TRUE(contains(output, "DOC\t0\truwiki\tБулев поиск\thttps://ru.wikipedia.org/wiki/Булев_поиск"));
    ASSERT_TRUE(contains(output, "DOC\t1\truwiki\tПоисковый индекс\thttps://ru.wikipedia.org/wiki/Поисковый_индекс"));
}

TEST(Cli, MultipleQueriesAreSeparated) {
    SearchFixture fixture;
    char command[512];
    snprintf(command, sizeof command, "printf 'поиск\\nлогика\\n' | %s search --index %s --expand 0 --limit 1", LR9_BIN, fixture.index_dir);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 0);
    const char* first = strstr(output.data(), "QUERY\tпоиск");
    const char* second = strstr(output.data(), "QUERY\tлогика");
    ASSERT_TRUE(first != nullptr && second != nullptr && first < second);
}

TEST(Cli, InvalidQueryReturnsCodeTwo) {
    SearchFixture fixture;
    char command[512];
    snprintf(command, sizeof command, "printf 'поиск AND\\n' | %s search --index %s --expand 0 2>/dev/null", LR9_BIN, fixture.index_dir);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 2);
    ASSERT_TRUE(contains(output, "STATUS\tERROR"));
    ASSERT_TRUE(contains(output, "ERROR_POSITION"));
}

TEST(Cli, LimitAndTruncation) {
    SearchFixture fixture;
    char command[512];
    snprintf(command, sizeof command, "printf 'NOT несуществующий\\n' | %s search --index %s --expand 0 --limit 2", LR9_BIN, fixture.index_dir);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 0);
    ASSERT_TRUE(contains(output, "MATCHES\t7"));
    ASSERT_TRUE(contains(output, "TRUNCATED\t5"));
}

TEST(Cli, BenchmarkProducesTsv) {
    SearchFixture fixture;
    char queries[128];
    fixture.temporary.child(queries, sizeof queries, "queries.txt");
    write_text(queries, "поиск\nпоиск AND индекс\n");
    char command[640];
    snprintf(command, sizeof command, "%s benchmark --index %s --queries %s --expand 0 --repeat 2 2>/dev/null", LR9_BIN, fixture.index_dir, queries);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 0);
    ASSERT_TRUE(contains(output, "query\tmatches\tavg_ms"));
    ASSERT_TRUE(contains(output, "поиск AND индекс\t2"));
}

int main(int argc, char** argv) {
    return ut::run_all(argc > 1 ? argv[1] : nullptr);
}
