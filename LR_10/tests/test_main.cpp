// Модульные и интеграционные тесты ЛР №10. Все тесты написаны на C++.
#include <sys/wait.h>
#include <unistd.h>

#include "index_builder.h"
#include "unittest.h"
#include "web.h"

#ifndef LR10_BIN
#define LR10_BIN "./lr10"
#endif

using namespace lab;

struct TemporaryDirectory {
    char path[64];
    TemporaryDirectory() {
        strcpy(path, "/tmp/lr10_test_XXXXXX");
        if (!mkdtemp(path)) die("mkdtemp failed");
    }
    ~TemporaryDirectory() {
        char command[128];
        snprintf(command, sizeof command, "rm -rf %s", path);
        if (system(command)) {}
    }
    void child(char* output, size_t capacity, const char* name) const {
        snprintf(output, capacity, "%s/%s", path, name);
    }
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
    size_t count;
    while ((count = fread(buffer, 1, sizeof buffer, pipe)) > 0) output.append(buffer, count);
    output.push(0);
    int status = pclose(pipe);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static bool contains(const Vec<char>& text, const char* fragment) {
    return text.data() && strstr(text.data(), fragment) != nullptr;
}

static const char* TEST_CORPUS =
    "Информационный поиск\thttps://ru.wikipedia.org/wiki/Information_retrieval\truwiki\tинформационный поиск использует обратный индекс информационный поиск\n"
    "Обратный порядок\thttps://lenta.ru/articles/reverse/\tlenta\tпоиск информационный и затем индекс\n"
    "Запрос с промежутком\thttps://lenta.ru/articles/gap/\tlenta\tинформационный быстрый полнотекстовый поиск\n"
    "Координатный индекс\thttps://ru.wikipedia.org/wiki/Index\truwiki\tкоординатный индекс хранит позиции терминов в документе\n"
    "Близкие слова\thttps://lenta.ru/articles/near/\tlenta\tиндекс хранит координаты и ускоряет поиск\n"
    "Программирование\thttps://ru.wikipedia.org/wiki/C%2B%2B\truwiki\tc++ использует индекс для быстрого поиска\n"
    "Морфология\thttps://lenta.ru/articles/morphology/\tlenta\tпоисковые системы улучшают поиск документов\n"
    "История\thttps://ru.wikipedia.org/wiki/History\truwiki\tвеликая отечественная война изменила историю\n"
    "Пунктуация\thttps://lenta.ru/articles/punctuation/\tlenta\tинформационный, поиск работает\n"
    "Повтор\thttps://ru.wikipedia.org/wiki/Repeat\truwiki\tочень очень важный очень важный\n"
    "Пустой документ\thttps://lenta.ru/articles/empty/\tlenta\t\n";

struct SearchFixture {
    TemporaryDirectory temporary;
    char corpus[128], index_directory[128];
    PositionalIndexReader index;
    BuildStats stats;

    explicit SearchFixture(bool stem = false, size_t block = 3) {
        temporary.child(corpus, sizeof corpus, "corpus.tsv");
        temporary.child(index_directory, sizeof index_directory, "index");
        write_text(corpus, TEST_CORPUS);
        if (mkdir(index_directory, 0755) != 0) die("test mkdir failed");
        if (!build_positional_index(corpus, index_directory, stem, 0, block, &stats))
            die("test index build failed");
        if (!index.open(index_directory)) die("test index open failed");
    }
};

static bool search(const PositionalIndexReader& index, const char* query, Vec<SearchMatch>& matches,
                   QueryError* returned_error = nullptr, SearchStats* returned_stats = nullptr) {
    QueryError error;
    SearchStats stats;
    bool result = phrase_search(index, query, strlen(query), matches, error, stats);
    if (returned_error) *returned_error = error;
    if (returned_stats) *returned_stats = stats;
    return result;
}

static bool has_doc(const Vec<SearchMatch>& matches, uint32_t doc) {
    for (size_t i = 0; i < matches.size(); i++) if (matches[i].doc == doc) return true;
    return false;
}

// ------------------------------------------------------------------ построение и формат индекса
TEST(IndexBuild, Statistics) {
    SearchFixture fixture;
    ASSERT_EQ(fixture.stats.docs, 11);
    ASSERT_EQ(fixture.index.ndocs(), 11);
    ASSERT_EQ(fixture.stats.tokens, fixture.index.coordinates());
    ASSERT_TRUE(fixture.stats.terms > 10);
    ASSERT_TRUE(fixture.stats.blocks > 2);
}

TEST(IndexBuild, EmptyDocumentIsPreserved) {
    SearchFixture fixture;
    char title[128];
    fixture.index.title(10, title, sizeof title);
    ASSERT_STREQ(title, "Пустой документ");
}

TEST(IndexBuild, DocumentMetadataIsPreserved) {
    SearchFixture fixture;
    char url[256], source[32];
    fixture.index.url(1, url, sizeof url);
    fixture.index.source(1, source, sizeof source);
    ASSERT_STREQ(url, "https://lenta.ru/articles/reverse/");
    ASSERT_STREQ(source, "lenta");
}

TEST(IndexBuild, MultipleBlocksMergeWithoutDuplicates) {
    SearchFixture fixture(false, 2);
    long entry = fixture.index.lookup("поиск", strlen("поиск"));
    ASSERT_TRUE(entry >= 0);
    PositionalList list;
    ASSERT_TRUE(fixture.index.read_postings(static_cast<size_t>(entry), list));
    ASSERT_EQ(list.docs.size(), 6);
    ASSERT_EQ(list.positions.size(), 7);
}

TEST(IndexBuild, PositionsAreDecodedExactly) {
    SearchFixture fixture;
    long entry = fixture.index.lookup("поиск", strlen("поиск"));
    ASSERT_TRUE(entry >= 0);
    PositionalList list;
    ASSERT_TRUE(fixture.index.read_postings(static_cast<size_t>(entry), list));
    ASSERT_EQ(list.docs[0], 0);
    ASSERT_EQ(list.offsets[0], 0);
    ASSERT_EQ(list.offsets[1], 2);
    ASSERT_EQ(list.positions[0], 1);
    ASSERT_EQ(list.positions[1], 6);
}

TEST(IndexBuild, DictionaryIsLexicographicallySorted) {
    SearchFixture fixture;
    for (size_t i = 1; i < fixture.index.nterms(); i++) {
        ASSERT_TRUE(bytes_cmp(fixture.index.term(i - 1), fixture.index.term_length(i - 1),
                              fixture.index.term(i), fixture.index.term_length(i)) < 0);
    }
}

TEST(IndexBuild, UnknownTermLookup) {
    SearchFixture fixture;
    ASSERT_EQ(fixture.index.lookup("неттакоготерма", strlen("неттакоготерма")), -1);
}

TEST(IndexBuild, TinyAndLargeBlocksGiveSameSearch) {
    SearchFixture one(false, 1), two(false, 100000);
    Vec<SearchMatch> left, right;
    ASSERT_TRUE(search(one.index, "информационный поиск", left));
    ASSERT_TRUE(search(two.index, "информационный поиск", right));
    ASSERT_EQ(left.size(), right.size());
    for (size_t i = 0; i < left.size(); i++) ASSERT_EQ(left[i].doc, right[i].doc);
}

// ------------------------------------------------------------------ парсер запросов
TEST(QueryParser, QuotedPhrase) {
    ParsedQuery query;
    QueryError error;
    ASSERT_TRUE(parse_query("\"Информационный поиск\"", strlen("\"Информационный поиск\""), false, query, error));
    ASSERT_EQ(query.kind, QUERY_PHRASE);
    ASSERT_EQ(query.distance, 1);
    ASSERT_EQ(query.size(), 2);
}

TEST(QueryParser, UnquotedPhrase) {
    ParsedQuery query;
    QueryError error;
    ASSERT_TRUE(parse_query("информационный поиск", strlen("информационный поиск"), false, query, error));
    ASSERT_EQ(query.size(), 2);
    ASSERT_EQ(query.distance, 1);
}

TEST(QueryParser, PhraseSlop) {
    ParsedQuery query;
    QueryError error;
    const char* text = "\"информационный поиск\"~2";
    ASSERT_TRUE(parse_query(text, strlen(text), false, query, error));
    ASSERT_EQ(query.distance, 3);
}

TEST(QueryParser, NearEnglish) {
    ParsedQuery query;
    QueryError error;
    const char* text = "поиск NEAR/5 индекс";
    ASSERT_TRUE(parse_query(text, strlen(text), false, query, error));
    ASSERT_EQ(query.kind, QUERY_NEAR);
    ASSERT_EQ(query.distance, 5);
    ASSERT_EQ(query.size(), 2);
}

TEST(QueryParser, NearShortSyntax) {
    ParsedQuery query;
    QueryError error;
    const char* text = "поиск /5 индекс";
    ASSERT_TRUE(parse_query(text, strlen(text), false, query, error));
    ASSERT_EQ(query.kind, QUERY_NEAR);
    ASSERT_EQ(query.distance, 5);
}

TEST(QueryParser, EmptyRejected) {
    ParsedQuery query;
    QueryError error;
    ASSERT_FALSE(parse_query("   ", 3, false, query, error));
    ASSERT_EQ(error.code, QUERY_EMPTY);
}

TEST(QueryParser, UnclosedQuoteRejected) {
    ParsedQuery query;
    QueryError error;
    ASSERT_FALSE(parse_query("\"два слова", strlen("\"два слова"), false, query, error));
    ASSERT_EQ(error.code, QUERY_UNCLOSED_QUOTE);
}

TEST(QueryParser, BadSuffixRejected) {
    ParsedQuery query;
    QueryError error;
    const char* text = "\"два слова\"abc";
    ASSERT_FALSE(parse_query(text, strlen(text), false, query, error));
    ASSERT_EQ(error.code, QUERY_BAD_SUFFIX);
}

TEST(QueryParser, SingleTermRejected) {
    ParsedQuery query;
    QueryError error;
    ASSERT_FALSE(parse_query("слово", strlen("слово"), false, query, error));
    ASSERT_EQ(error.code, QUERY_TOO_SHORT);
}

TEST(QueryParser, NearRequiresTwoTerms) {
    ParsedQuery query;
    QueryError error;
    const char* text = "два левых NEAR/4 правый";
    ASSERT_FALSE(parse_query(text, strlen(text), false, query, error));
    ASSERT_EQ(error.code, QUERY_BAD_NEAR);
}

TEST(QueryParser, BadNearDistanceRejected) {
    ParsedQuery query;
    QueryError error;
    const char* text = "левый NEAR/0 правый";
    ASSERT_FALSE(parse_query(text, strlen(text), false, query, error));
    ASSERT_EQ(error.code, QUERY_BAD_NEAR);
}

// ------------------------------------------------------------------ семантика поиска
TEST(Search, ExactPhrase) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "\"информационный поиск\"", matches));
    ASSERT_EQ(matches.size(), 2);
    ASSERT_EQ(matches[0].doc, 0);
    ASSERT_TRUE(has_doc(matches, 8));
}

TEST(Search, PunctuationDoesNotBreakPhrase) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "информационный поиск", matches));
    ASSERT_TRUE(has_doc(matches, 8));
}

TEST(Search, OrderMatters) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "поиск информационный", matches));
    ASSERT_EQ(matches.size(), 1);
    ASSERT_EQ(matches[0].doc, 1);
}

TEST(Search, ExactPhraseRejectsGap) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "информационный поиск", matches));
    ASSERT_FALSE(has_doc(matches, 2));
}

TEST(Search, SlopAllowsGap) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "\"информационный поиск\"~2", matches));
    ASSERT_TRUE(has_doc(matches, 2));
    ASSERT_EQ(matches.size(), 3);
}

TEST(Search, NearIsUnordered) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "поиск NEAR/5 индекс", matches));
    ASSERT_TRUE(has_doc(matches, 0));
    ASSERT_TRUE(has_doc(matches, 1));
    ASSERT_TRUE(has_doc(matches, 4));
    ASSERT_EQ(matches.size(), 3);
}

TEST(Search, NearDistanceIsEnforced) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "поиск NEAR/1 индекс", matches));
    ASSERT_EQ(matches.size(), 0);
}

TEST(Search, ThreeTermPhrase) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "великая отечественная война", matches));
    ASSERT_EQ(matches.size(), 1);
    ASSERT_EQ(matches[0].doc, 7);
    ASSERT_EQ(matches[0].span, 2);
}

TEST(Search, RepeatedTermIsHandled) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "очень очень", matches));
    ASSERT_EQ(matches.size(), 1);
    ASSERT_EQ(matches[0].doc, 9);
}

TEST(Search, MultipleOccurrencesAffectRanking) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "информационный поиск", matches));
    ASSERT_EQ(matches[0].doc, 0);
    ASSERT_EQ(matches[0].occurrences, 2);
}

TEST(Search, UnknownTermReturnsEmptySet) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    ASSERT_TRUE(search(fixture.index, "неттакого терма", matches));
    ASSERT_TRUE(matches.empty());
}

TEST(Search, StatisticsAreCollected) {
    SearchFixture fixture;
    Vec<SearchMatch> matches;
    SearchStats stats;
    ASSERT_TRUE(search(fixture.index, "информационный поиск", matches, nullptr, &stats));
    ASSERT_EQ(stats.dictionary_lookups, 2);
    ASSERT_EQ(stats.lists_read, 2);
    ASSERT_TRUE(stats.candidate_docs >= matches.size());
    ASSERT_TRUE(stats.position_comparisons > 0);
}

TEST(Search, StemmedIndexUsesSameNormalization) {
    SearchFixture fixture(true);
    Vec<SearchMatch> first, second;
    ASSERT_TRUE(search(fixture.index, "поисковые системы", first));
    ASSERT_TRUE(search(fixture.index, "поисковая система", second));
    ASSERT_EQ(first.size(), second.size());
    ASSERT_EQ(first[0].doc, 6);
    ASSERT_EQ(second[0].doc, 6);
}

// ------------------------------------------------------------------ HTML
TEST(Web, EscapesQuery) {
    SearchFixture fixture;
    Vec<char> html;
    const char* query = "информационный <script>";
    render_search_page(fixture.index, query, strlen(query), html);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "&lt;script&gt;") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "<script>") == nullptr);
}

TEST(Web, RendersResultsAndLinks) {
    SearchFixture fixture;
    Vec<char> html;
    const char* query = "информационный поиск";
    render_search_page(fixture.index, query, strlen(query), html);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "Найдено: 2") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "https://ru.wikipedia.org/wiki/Information_retrieval") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "lenta") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "Информационный поиск") != nullptr);
}

TEST(Web, RendersQueryError) {
    SearchFixture fixture;
    Vec<char> html;
    const char* query = "\"незакрытая цитата";
    render_search_page(fixture.index, query, strlen(query), html);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "Ошибка в позиции") != nullptr);
}

TEST(Web, UrlDecodeUtf8) {
    Vec<char> output;
    url_decode("%D0%BF%D0%BE%D0%B8%D1%81%D0%BA+NEAR%2F5", 45, output);
    output.push(0);
    ASSERT_STREQ(output.data(), "поиск NEAR/5");
}

TEST(Web, StoredLentaUrlIsRendered) {
    SearchFixture fixture;
    Vec<char> html;
    const char* query = "поиск информационный";
    render_search_page(fixture.index, query, strlen(query), html);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "https://lenta.ru/articles/reverse/") != nullptr);
}

// ------------------------------------------------------------------ CLI
TEST(Cli, SearchFromStandardInput) {
    SearchFixture fixture;
    char command[640];
    snprintf(command, sizeof command,
             "printf '\"информационный поиск\"\\n' | %s search --index %s --limit 10",
             LR10_BIN, fixture.index_directory);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 0);
    ASSERT_TRUE(contains(output, "STATUS\tOK"));
    ASSERT_TRUE(contains(output, "MATCHES\t2"));
    ASSERT_TRUE(contains(output, "DOC\t0\t"));
}

TEST(Cli, InvalidQueryReturnsTwo) {
    SearchFixture fixture;
    char command[640];
    snprintf(command, sizeof command,
             "printf '\"незакрытая цитата\\n' | %s search --index %s 2>/dev/null",
             LR10_BIN, fixture.index_directory);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 2);
    ASSERT_TRUE(contains(output, "STATUS\tERROR"));
}

TEST(Cli, StatsReportsPositionalFormat) {
    SearchFixture fixture;
    char command[512];
    snprintf(command, sizeof command, "%s stats --index %s", LR10_BIN, fixture.index_directory);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 0);
    ASSERT_TRUE(contains(output, "format\tpositional-v2"));
    ASSERT_TRUE(contains(output, "coordinates\t"));
}

TEST(Cli, VerifyChecksIndex) {
    SearchFixture fixture;
    char command[512];
    snprintf(command, sizeof command, "%s verify --index %s --sample 5", LR10_BIN, fixture.index_directory);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 0);
    ASSERT_TRUE(contains(output, "STATUS\tOK"));
    ASSERT_TRUE(contains(output, "TERMS_VERIFIED\t5"));
}

TEST(Cli, MultipleQueriesAreSeparated) {
    SearchFixture fixture;
    char command[640];
    snprintf(command, sizeof command,
             "printf 'информационный поиск\\nвеликая отечественная война\\n' | "
             "%s search --index %s --limit 1", LR10_BIN, fixture.index_directory);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 0);
    const char* first = strstr(output.data(), "QUERY\tинформационный поиск");
    const char* second = strstr(output.data(), "QUERY\tвеликая отечественная война");
    ASSERT_TRUE(first && second && first < second);
}

int main(int argc, char** argv) {
    return ut::run_all(argc > 1 ? argv[1] : nullptr);
}
