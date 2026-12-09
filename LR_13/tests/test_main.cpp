// C++ unit and integration tests for LR13.
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "web.h"
#include "unittest.h"

#ifndef LR13_BIN
#define LR13_BIN "./lr13"
#endif

using namespace lab;
using namespace lab13;

struct TemporaryDirectory {
    char path[80];
    TemporaryDirectory() {
        strcpy(path, "/tmp/lr13_test_XXXXXX");
        if (!mkdtemp(path)) die("mkdtemp failed");
    }
    ~TemporaryDirectory() {
        char command[160];
        snprintf(command, sizeof command, "rm -rf '%s'", path);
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

static const char* CORPUS =
    "Alpha Beta\thttps://example.test/wiki/alpha-beta\truwiki\talpha alpha beta common\n"
    "Alpha Gamma\thttps://example.test/wiki/alpha-gamma\truwiki\talpha gamma common\n"
    "Beta Gamma\thttps://lenta.test/beta-gamma\tlenta\tbeta beta gamma common\n"
    "Delta\thttps://lenta.test/delta\tlenta\tdelta common\n";

struct Fixture {
    TemporaryDirectory temp;
    char corpus[160], index[160];
    Fixture() {
        temp.child(corpus, sizeof corpus, "corpus.tsv");
        temp.child(index, sizeof index, "index");
        if (mkdir(index, 0755) != 0) die("mkdir failed");
        write_text(corpus, CORPUS);
        BuildStats build;
        if (!build_index(corpus, index, false, 0, 2, &build)) die("build failed");
        NormStats norms;
        if (!build_norms(index, norms)) die("norms failed");
    }
};

static int run_command(const char* command, Vec<char>& output) {
    output.clear();
    FILE* pipe = popen(command, "r");
    if (!pipe) return -1;
    char buffer[2048];
    size_t n;
    while ((n = fread(buffer, 1, sizeof buffer, pipe)) > 0) output.append(buffer, n);
    output.push(0);
    int status = pclose(pipe);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

TEST(Formula, InverseDocumentFrequency) {
    ASSERT_NEAR(Index::inverse_document_frequency(1000, 10), 2.0, 1e-12);
    ASSERT_NEAR(Index::inverse_document_frequency(1000, 1000), 0.0, 1e-12);
    ASSERT_NEAR(Index::inverse_document_frequency(0, 1), 0.0, 1e-12);
    ASSERT_NEAR(Index::inverse_document_frequency(10, 0), 0.0, 1e-12);
}

TEST(Index, NormsHaveOneDoublePerDocument) {
    Fixture fixture;
    char path[256];
    snprintf(path, sizeof path, "%s/norms.bin", fixture.index);
    struct stat info;
    ASSERT_EQ(stat(path, &info), 0);
    ASSERT_EQ(info.st_size, 4 * static_cast<long>(sizeof(double)));
}

TEST(Index, DictionaryAndPostingsRead) {
    Fixture fixture;
    Index index;
    ASSERT_TRUE(index.open(fixture.index));
    long entry = index.lookup("alpha", 5);
    ASSERT_TRUE(entry >= 0);
    ASSERT_EQ(index.df(static_cast<size_t>(entry)), 2);
    Vec<uint32_t> pairs;
    ASSERT_TRUE(index.read_postings(static_cast<size_t>(entry), pairs));
    ASSERT_EQ(pairs.size(), 4);
    ASSERT_EQ(pairs[0], 0);
    ASSERT_EQ(pairs[1], 2);
    ASSERT_EQ(pairs[2], 1);
    ASSERT_EQ(pairs[3], 1);
}

TEST(Search, BestCosineDocumentFirst) {
    Fixture fixture;
    Index index;
    ASSERT_TRUE(index.open(fixture.index));
    Hit hits[4];
    SearchStats stats;
    size_t count = index.search("alpha beta", 10, 4, hits, &stats);
    ASSERT_EQ(count, 3);
    ASSERT_EQ(hits[0].doc, 0);
    ASSERT_TRUE(hits[0].score > hits[1].score);
    ASSERT_EQ(stats.dictionary_lookups, 2);
    ASSERT_EQ(stats.lists_read, 2);
    ASSERT_EQ(stats.postings_read, 4);
}

TEST(Search, RepeatedQueryTermChangesWeights) {
    Fixture fixture;
    Index index;
    ASSERT_TRUE(index.open(fixture.index));
    Hit hits[4];
    ASSERT_TRUE(index.search("alpha alpha gamma", 17, 4, hits) >= 2);
    ASSERT_EQ(hits[0].doc, 1);
}

TEST(Search, MissingTermReturnsNoHits) {
    Fixture fixture;
    Index index;
    ASSERT_TRUE(index.open(fixture.index));
    Hit hits[2];
    ASSERT_EQ(index.search("missing", 7, 2, hits), 0);
}

TEST(Search, CorpusWideTermHasZeroIdf) {
    Fixture fixture;
    Index index;
    ASSERT_TRUE(index.open(fixture.index));
    Hit hits[4];
    ASSERT_EQ(index.search("common", 6, 4, hits), 0);
}

TEST(Search, TitleIsReturned) {
    Fixture fixture;
    Index index;
    ASSERT_TRUE(index.open(fixture.index));
    char title[64];
    ASSERT_EQ(index.title(2, title, sizeof title), 10);
    ASSERT_STREQ(title, "Beta Gamma");
}

TEST(Index, UrlAndSourceAreReturned) {
    Fixture fixture;
    Index index;
    ASSERT_TRUE(index.open(fixture.index));
    char value[128];
    ASSERT_EQ(index.url(2, value, sizeof value), 29);
    ASSERT_STREQ(value, "https://lenta.test/beta-gamma");
    ASSERT_EQ(index.source(2, value, sizeof value), 5);
    ASSERT_STREQ(value, "lenta");
}

TEST(Index, MissingNormsRejectedForSearch) {
    Fixture fixture;
    char path[256];
    snprintf(path, sizeof path, "%s/norms.bin", fixture.index);
    ASSERT_EQ(unlink(path), 0);
    Index index;
    ASSERT_FALSE(index.open(fixture.index, true));
    ASSERT_TRUE(index.open(fixture.index, false));
}

TEST(Index, TruncatedNormsRejected) {
    Fixture fixture;
    char path[256];
    snprintf(path, sizeof path, "%s/norms.bin", fixture.index);
    ASSERT_EQ(truncate(path, sizeof(double)), 0);
    Index index;
    ASSERT_FALSE(index.open(fixture.index, true));
}

TEST(Cli, SearchReadsStdinAndPrintsScores) {
    Fixture fixture;
    char command[700];
    snprintf(command, sizeof command, "printf 'alpha beta\\n' | %s search --index '%s' --k 3", LR13_BIN, fixture.index);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 0);
    ASSERT_TRUE(strstr(output.data(), "STATUS\tOK") != nullptr);
    ASSERT_TRUE(strstr(output.data(), "DOC\t1\t0\t") != nullptr);
    ASSERT_TRUE(strstr(output.data(), "\truwiki\tAlpha Beta\thttps://example.test/wiki/alpha-beta") != nullptr);
    ASSERT_TRUE(strstr(output.data(), "Alpha Beta") != nullptr);
}

TEST(Cli, NormsCommandIsRepeatable) {
    Fixture fixture;
    char command[500];
    snprintf(command, sizeof command, "%s norms --index '%s'", LR13_BIN, fixture.index);
    Vec<char> output;
    ASSERT_EQ(run_command(command, output), 0);
    ASSERT_TRUE(strstr(output.data(), "docs\t4") != nullptr);
    ASSERT_TRUE(strstr(output.data(), "norms_bytes\t32") != nullptr);
}

TEST(Web, HtmlContainsQueryAndRankedResult) {
    Fixture fixture;
    Index index;
    ASSERT_TRUE(index.open(fixture.index));
    Vec<char> html;
    render_page(index, "alpha beta", 10, html);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "TF-IDF") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "alpha beta") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "Alpha Beta") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "cosine") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "href=\"https://example.test/wiki/alpha-beta\"") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "[ruwiki]") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "target=\"_blank\"") != nullptr);
}

TEST(Web, UsesStoredLentaUrl) {
    Fixture fixture;
    Index index;
    ASSERT_TRUE(index.open(fixture.index));
    Vec<char> html;
    render_page(index, "beta gamma", 10, html);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "href=\"https://lenta.test/beta-gamma\"") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "[lenta]") != nullptr);
}

int main(int argc, char** argv) {
    return ut::run_all(argc > 1 ? argv[1] : nullptr);
}
