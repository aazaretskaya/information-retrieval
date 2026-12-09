// C++ unit- и интеграционные тесты ЛР №11.
#include <sys/wait.h>
#include <unistd.h>
#include "operations.h"
#include "boolean_search.h"
#include "web.h"
#include "unittest.h"

#ifndef LR11_BIN
#define LR11_BIN "./lr11"
#endif

using namespace lab;
using namespace lab11;

struct TemporaryDirectory {
    char path[64];
    TemporaryDirectory() {
        strcpy(path, "/tmp/lr11_test_XXXXXX");
        if (!mkdtemp(path)) lab::die("mkdtemp failed");
    }
    ~TemporaryDirectory() {
        char command[128];
        snprintf(command, sizeof command, "rm -rf '%s'", path);
        if (system(command)) {}
    }
    void child(char* out, size_t cap, const char* name) const { snprintf(out, cap, "%s/%s", path, name); }
};

static bool make_dir(const char* path) { return mkdir(path, 0755) == 0; }

static void write_text(const char* path, const char* text) {
    FILE* f = fopen(path, "wb");
    if (!f) lab::die("cannot create test file");
    fwrite(text, 1, strlen(text), f);
    fclose(f);
}

static void write_field(const char* dir, const char* name, const char* const* values, size_t count) {
    char path[192], data_name[64], offsets_name[64];
    snprintf(data_name, sizeof data_name, "%s.bin", name);
    snprintf(offsets_name, sizeof offsets_name, "%s.off", name);
    lab11::join_path(path, sizeof path, dir, data_name);
    FILE* data = fopen(path, "wb");
    lab11::join_path(path, sizeof path, dir, offsets_name);
    FILE* offsets = fopen(path, "wb");
    if (!data || !offsets) lab::die("cannot create metadata fields");
    uint64_t offset = 0;
    fwrite(&offset, 8, 1, offsets);
    for (size_t i = 0; i < count; i++) {
        size_t length = strlen(values[i]);
        fwrite(values[i], 1, length, data);
        offset += length;
        fwrite(&offset, 8, 1, offsets);
    }
    fclose(data);
    fclose(offsets);
}

struct SourceFixture {
    TemporaryDirectory temp;
    char source[128], compressed[128];
    SourceFixture() {
        temp.child(source, sizeof source, "source");
        temp.child(compressed, sizeof compressed, "compressed");
        if (!make_dir(source) || !make_dir(compressed)) lab::die("mkdir failed");
        create_source();
    }

    void create_source() {
        const char* terms[] = {"alpha", "alphabet", "beta", "delta", "epsilon", "zeta"};
        const uint32_t lists[][6] = {
            {0, 1, 4, 7, 10, 0}, {1, 7, 0, 0, 0, 0}, {1, 2, 4, 8, 0, 0},
            {3, 9, 11, 0, 0, 0}, {0, 11, 0, 0, 0, 0}, {5, 6, 7, 8, 9, 10}
        };
        const uint32_t sizes[] = {5, 2, 4, 3, 2, 6};
        char path[192];
        lab11::join_path(path, sizeof path, source, "meta.txt");
        write_text(path, "ndocs 12 nterms 6 postings 22 stem 0 algo spimi\n");
        lab11::join_path(path, sizeof path, source, "dict.bin");
        FILE* dict = fopen(path, "wb");
        lab11::join_path(path, sizeof path, source, "post.bin");
        FILE* post = fopen(path, "wb");
        uint64_t offset = 0;
        for (size_t i = 0; i < 6; i++) {
            uint16_t len = static_cast<uint16_t>(strlen(terms[i]));
            fwrite(&len, 2, 1, dict); fwrite(terms[i], 1, len, dict);
            fwrite(&sizes[i], 4, 1, dict); fwrite(&offset, 8, 1, dict);
            fwrite(lists[i], 4, sizes[i], post); offset += sizes[i] * 4;
        }
        fclose(dict); fclose(post);

        const char* titles[] = {"Zero", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine", "Ten", "Eleven"};
        const char* urls[] = {
            "https://ru.wikipedia.org/wiki/Zero", "https://ru.wikipedia.org/wiki/One",
            "https://ru.wikipedia.org/wiki/Two", "https://ru.wikipedia.org/wiki/Three",
            "https://ru.wikipedia.org/wiki/Four", "https://ru.wikipedia.org/wiki/Five",
            "https://lenta.ru/articles/six/", "https://lenta.ru/articles/seven/",
            "https://lenta.ru/articles/eight/", "https://lenta.ru/articles/nine/",
            "https://lenta.ru/articles/ten/", "https://lenta.ru/articles/eleven/"
        };
        const char* sources[] = {
            "ruwiki", "ruwiki", "ruwiki", "ruwiki", "ruwiki", "ruwiki",
            "lenta", "lenta", "lenta", "lenta", "lenta", "lenta"
        };
        write_field(source, "titles", titles, 12);
        write_field(source, "urls", urls, 12);
        write_field(source, "sources", sources, 12);
    }

    bool compress(Codec codec, uint32_t block = 4) {
        CompressionStats stats;
        return compress_index(source, compressed, codec, block, stats);
    }
};

static void assert_values(const Vec<uint32_t>& actual, const uint32_t* expected, size_t count) {
    ASSERT_EQ(actual.size(), count);
    for (size_t i = 0; i < count; i++) ASSERT_EQ(actual[i], expected[i]);
}

// ----------------------------- Variable Byte
TEST(VariableByte, KnownSingleByte) {
    Vec<unsigned char> encoded;
    vb_put(encoded, 5);
    ASSERT_EQ(encoded.size(), 1); ASSERT_EQ(encoded[0], 0x85);
}

TEST(VariableByte, KnownMultiByte) {
    Vec<unsigned char> encoded;
    vb_put(encoded, 824);
    ASSERT_EQ(encoded.size(), 2); ASSERT_EQ(encoded[0], 0x06); ASSERT_EQ(encoded[1], 0xB8);
}

TEST(VariableByte, BoundariesRoundTrip) {
    uint32_t values[] = {1, 2, 127, 128, 129, 16383, 16384, 0xFFFFFFFFu};
    Vec<unsigned char> encoded;
    for (size_t i = 0; i < 8; i++) vb_put(encoded, values[i]);
    const unsigned char* p = encoded.data(); const unsigned char* end = p + encoded.size();
    for (size_t i = 0; i < 8; i++) { uint32_t value = 0; ASSERT_TRUE(vb_get(p, end, value)); ASSERT_EQ(value, values[i]); }
    ASSERT_TRUE(p == end);
}

TEST(VariableByte, TruncatedRejected) {
    unsigned char data[] = {0x01}; const unsigned char* p = data; uint32_t value = 0;
    ASSERT_FALSE(vb_get(p, data + 1, value));
}

TEST(VariableByte, ZeroRejectedByDecoder) {
    unsigned char data[] = {0x80}; const unsigned char* p = data; uint32_t value = 7;
    ASSERT_FALSE(vb_get(p, data + 1, value));
}

// ----------------------------- gamma
TEST(Gamma, KnownThirteen) {
    BitWriter writer; gamma_put(writer, 13); ASSERT_EQ(writer.bits(), 7); writer.finish();
    ASSERT_EQ(writer.bytes().size(), 1); ASSERT_EQ(writer.bytes()[0], 0xEA);
}

TEST(Gamma, ValuesRoundTrip) {
    uint32_t values[] = {1, 2, 3, 4, 9, 13, 24, 511, 1025, 0xFFFFFFFFu};
    BitWriter writer;
    for (size_t i = 0; i < 10; i++) gamma_put(writer, values[i]);
    writer.finish(); BitReader reader(writer.bytes().data(), writer.bytes().size());
    for (size_t i = 0; i < 10; i++) { uint32_t value = 0; ASSERT_TRUE(gamma_get(reader, value)); ASSERT_EQ(value, values[i]); }
}

TEST(Gamma, EmptyInputRejected) {
    unsigned char data = 0; BitReader reader(&data, 0); uint32_t value = 0;
    ASSERT_FALSE(gamma_get(reader, value));
}

TEST(Gamma, ExcessiveUnaryPrefixRejected) {
    unsigned char data[4] = {0xFF, 0xFF, 0xFF, 0xFF}; BitReader reader(data, sizeof data); uint32_t value = 0;
    ASSERT_FALSE(gamma_get(reader, value));
}

// ----------------------------- d-gap
TEST(Gaps, VariableByteRoundTrip) {
    Vec<uint32_t> docs, decoded; uint32_t source[] = {0, 5, 824, 829, 215406}; docs.append(source, 5);
    Vec<unsigned char> encoded; ASSERT_TRUE(encode_postings(docs, CODEC_VB, encoded));
    ASSERT_TRUE(decode_postings(encoded.data(), encoded.size(), 5, CODEC_VB, decoded));
    assert_values(decoded, source, 5);
}

TEST(Gaps, GammaRoundTrip) {
    Vec<uint32_t> docs, decoded; uint32_t source[] = {0, 5, 824, 829, 215406}; docs.append(source, 5);
    Vec<unsigned char> encoded; ASSERT_TRUE(encode_postings(docs, CODEC_GAMMA, encoded));
    ASSERT_TRUE(decode_postings(encoded.data(), encoded.size(), 5, CODEC_GAMMA, decoded));
    assert_values(decoded, source, 5);
}

TEST(Gaps, DuplicateRejected) {
    Vec<uint32_t> docs; uint32_t source[] = {1, 1}; docs.append(source, 2); Vec<unsigned char> encoded;
    ASSERT_FALSE(encode_postings(docs, CODEC_VB, encoded));
}

TEST(Gaps, DescendingRejected) {
    Vec<uint32_t> docs; uint32_t source[] = {3, 2}; docs.append(source, 2); Vec<unsigned char> encoded;
    ASSERT_FALSE(encode_postings(docs, CODEC_GAMMA, encoded));
}

TEST(Gaps, MaximumFirstDocRejected) {
    Vec<uint32_t> docs; docs.push(0xFFFFFFFFu); Vec<unsigned char> encoded;
    ASSERT_FALSE(encode_postings(docs, CODEC_VB, encoded));
}

TEST(FrontCoding, CommonPrefix) {
    ASSERT_EQ(common_prefix("automata", 8, "automatic", 9), 7);
    ASSERT_EQ(common_prefix("alpha", 5, "beta", 4), 0);
}

// ----------------------------- индекс
TEST(Index, VariableByteCompressionAndVerify) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_VB));
    VerifyStats stats; const char* reason = nullptr;
    ASSERT_TRUE(verify_index(f.source, f.compressed, 0, true, stats, &reason));
    ASSERT_EQ(stats.checked_terms, 6); ASSERT_EQ(stats.checked_postings, 22);
    ASSERT_EQ(stats.checked_documents, 3);
}

TEST(Index, GammaCompressionAndVerify) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_GAMMA));
    VerifyStats stats; const char* reason = nullptr;
    ASSERT_TRUE(verify_index(f.source, f.compressed, 0, true, stats, &reason));
    ASSERT_EQ(stats.checked_terms, 6); ASSERT_EQ(stats.checked_postings, 22);
    ASSERT_EQ(stats.checked_documents, 3);
}

TEST(Index, BlockSizeOne) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_VB, 1));
    CompressedIndexReader index; ASSERT_TRUE(index.open(f.compressed));
    CompressedEntry entry; ASSERT_EQ(index.lookup("epsilon", 7, entry), 4); ASSERT_EQ(entry.df, 2);
}

TEST(Index, BlockSizeTwo) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_GAMMA, 2));
    CompressedIndexReader index; ASSERT_TRUE(index.open(f.compressed));
    CompressedEntry entry; ASSERT_EQ(index.lookup("zeta", 4, entry), 5); ASSERT_EQ(entry.df, 6);
}

TEST(Index, MissingTerm) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_VB));
    CompressedIndexReader index; ASSERT_TRUE(index.open(f.compressed));
    CompressedEntry entry; ASSERT_EQ(index.lookup("aardvark", 8, entry), -1); ASSERT_EQ(index.lookup("omega", 5, entry), -1);
}

TEST(Index, LookupInsideBlock) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_VB));
    CompressedIndexReader index; ASSERT_TRUE(index.open(f.compressed));
    CompressedEntry entry; ASSERT_EQ(index.lookup("alphabet", 8, entry), 1);
    Vec<uint32_t> docs; ASSERT_TRUE(index.read_postings(entry, docs)); uint32_t expected[] = {1, 7};
    assert_values(docs, expected, 2);
}

TEST(Index, DocumentMetadataCopied) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_GAMMA));
    CompressedIndexReader index; ASSERT_TRUE(index.open(f.compressed));
    char title[32], url[128], source[32];
    ASSERT_EQ(index.title(11, title, sizeof title), 6); ASSERT_STREQ(title, "Eleven");
    index.url(11, url, sizeof url); ASSERT_STREQ(url, "https://lenta.ru/articles/eleven/");
    index.source(11, source, sizeof source); ASSERT_STREQ(source, "lenta");
}

TEST(Index, BooleanSearchUnchanged) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_VB));
    lab::IndexReader index; ASSERT_TRUE(index.open(f.compressed));
    Vec<uint32_t> docs; QueryError error; QueryStats stats;
    ASSERT_TRUE(boolean_search(index, "alpha AND beta", 14, docs, error, stats));
    uint32_t expected[] = {1, 4}; assert_values(docs, expected, 2);
}

TEST(Index, InvalidBlockSizeRejected) {
    SourceFixture f; CompressionStats stats;
    ASSERT_FALSE(compress_index(f.source, f.compressed, CODEC_VB, 0, stats));
}

TEST(Index, CorruptedMagicRejected) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_VB));
    char path[192]; lab11::join_path(path, sizeof path, f.compressed, "dict.bin");
    FILE* file = fopen(path, "r+b"); unsigned char bad = 0; fwrite(&bad, 1, 1, file); fclose(file);
    CompressedIndexReader index; ASSERT_FALSE(index.open(f.compressed));
}

TEST(Index, TruncatedPostingsDetected) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_VB));
    char path[192]; lab11::join_path(path, sizeof path, f.compressed, "post.bin"); ASSERT_EQ(truncate(path, 1), 0);
    VerifyStats stats; const char* reason = nullptr;
    ASSERT_FALSE(verify_index(f.source, f.compressed, 0, true, stats, &reason));
}

TEST(Index, DictionaryIsSmallerOnSharedPrefixes) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_VB, 4));
    char second[128]; f.temp.child(second, sizeof second, "without_front_coding"); ASSERT_TRUE(make_dir(second));
    CompressionStats stats; ASSERT_TRUE(compress_index(f.source, second, CODEC_VB, 1, stats));
    char blocked[192], unblocked[192];
    lab11::join_path(blocked, sizeof blocked, f.compressed, "dict.bin");
    lab11::join_path(unblocked, sizeof unblocked, second, "dict.bin");
    ASSERT_TRUE(file_size(blocked) < file_size(unblocked));
}

TEST(Web, RendersClickableUrlAndSource) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_VB));
    lab::IndexReader index; ASSERT_TRUE(index.open(f.compressed));
    Vec<char> html;
    render_search_page(index, "alpha", 5, html);
    html.push(0);
    ASSERT_TRUE(strstr(html.data(), "href=\"https://ru.wikipedia.org/wiki/Zero\"") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "target=\"_blank\"") != nullptr);
    ASSERT_TRUE(strstr(html.data(), "[ruwiki]") != nullptr);
}

static int run_command(const char* command, Vec<char>& output) {
    output.clear(); FILE* pipe = popen(command, "r"); if (!pipe) return -1;
    char buffer[4096]; size_t got;
    while ((got = fread(buffer, 1, sizeof buffer, pipe)) > 0) output.append(buffer, got);
    output.push(0); int status = pclose(pipe);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

TEST(Cli, CompressStatsVerify) {
    SourceFixture f; char command[512]; Vec<char> output;
    snprintf(command, sizeof command, "%s compress --input '%s' --out '%s' --codec vb", LR11_BIN, f.source, f.compressed);
    ASSERT_EQ(run_command(command, output), 0); ASSERT_TRUE(strstr(output.data(), "codec\tvb") != nullptr);
    snprintf(command, sizeof command, "%s stats --original '%s' --index '%s'", LR11_BIN, f.source, f.compressed);
    ASSERT_EQ(run_command(command, output), 0); ASSERT_TRUE(strstr(output.data(), "bits_per_posting") != nullptr);
    snprintf(command, sizeof command, "%s verify --original '%s' --index '%s' --full", LR11_BIN, f.source, f.compressed);
    ASSERT_EQ(run_command(command, output), 0); ASSERT_TRUE(strstr(output.data(), "status\tOK") != nullptr);
}

TEST(Cli, SearchPrintsSourceTitleAndUrl) {
    SourceFixture f; ASSERT_TRUE(f.compress(CODEC_VB));
    char command[512]; Vec<char> output;
    snprintf(command, sizeof command, "printf 'alpha\\n' | %s search --index '%s' --limit 1", LR11_BIN, f.compressed);
    ASSERT_EQ(run_command(command, output), 0);
    ASSERT_TRUE(strstr(output.data(), "DOC\t0\truwiki\tZero\thttps://ru.wikipedia.org/wiki/Zero") != nullptr);
}

int main(int argc, char** argv) { return ut::run_all(argc > 1 ? argv[1] : nullptr); }

