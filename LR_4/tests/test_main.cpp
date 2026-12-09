#include "unittest.h"
#include "eval.h"
#include "stats.h"
#include "web.h"
#include <sys/stat.h>
#include <unistd.h>

using namespace lab;

static const char* TEST_DICT = "data/test_lemma_dictionary.bin";

struct Tokens {
    Vec<char> blob; Vec<size_t> off, len;
    void operator()(const char* s, size_t n, size_t) { off.push(blob.size()); len.push(n); blob.append(s, n); }
    bool equals(size_t i, const char* s) const { return i < off.size() && len[i] == strlen(s) && !memcmp(blob.data()+off[i], s, len[i]); }
};

struct Fixture {
    char root[256], corpus[300], raw[300], stem[300], lemma[300];
    Lemmatizer lem;
    Fixture() {
        strcpy(root, "/tmp/lr4_test_XXXXXX");
        if (!mkdtemp(root)) die("mkdtemp failed");
        snprintf(corpus, sizeof corpus, "%s/corpus.tsv", root);
        snprintf(raw, sizeof raw, "%s/raw", root); snprintf(stem, sizeof stem, "%s/stem", root);
        snprintf(lemma, sizeof lemma, "%s/lemma", root);
        mkdir(raw, 0700); mkdir(stem, 0700); mkdir(lemma, 0700);
        FILE* f = fopen(corpus, "wb");
        const char* data =
            "Кошка\thttps://example.test/wiki/cat\truwiki\tКошка любит молоко.\n"
            "Кошки\thttps://lenta.test/cats\tlenta\tКошки спят у окна.\n"
            "Книги\thttps://example.test/wiki/books\truwiki\tЯ читаю книгу и покупаю книги.\n"
            "Машинное обучение\thttps://example.test/wiki/ml\truwiki\tМетоды машинного обучения полезны.\n"
            "Сталь\thttps://lenta.test/steel\tlenta\tНержавеющая сталь и марки стали.\n"
            "Ухо\thttps://lenta.test/ear\tlenta\tУхо является органом слуха.\n";
        fwrite(data, 1, strlen(data), f); fclose(f);
        if (!lem.open(TEST_DICT)) die("test dictionary missing");
        BuildStats st;
        if (!build_index(corpus, raw, MODE_RAW, nullptr, 0, 3, &st)) die("raw build failed");
        if (!build_index(corpus, stem, MODE_STEM, nullptr, 0, 3, &st)) die("stem build failed");
        if (!build_index(corpus, lemma, MODE_LEMMA, &lem, 0, 3, &st)) die("lemma build failed");
    }
    ~Fixture() { char cmd[400]; snprintf(cmd, sizeof cmd, "rm -rf %s", root); (void)system(cmd); }
};

static Fixture& fx() { static Fixture f; return f; }
static size_t ids(Engine& e, const char* q, Mode m, Vec<uint32_t>& out, size_t k=20) {
    Hit h[20]; size_t n=e.search(q,strlen(q),m,k,h); out.clear();
    for(size_t i=0;i<n;i++) out.push(h[i].doc); return n;
}

TEST(Tokenizer, LowercaseAndYo) {
    Tokens t; const char* s="Ёлка КНИГИ"; tokenize(s,strlen(s),t);
    ASSERT_EQ(t.off.size(),2); ASSERT_TRUE(t.equals(0,"елка")); ASSERT_TRUE(t.equals(1,"книги"));
}
TEST(Tokenizer, PunctuationRules) {
    Tokens t; const char* s="кто-то c++ 3.14"; tokenize(s,strlen(s),t);
    ASSERT_EQ(t.off.size(),4); EXPECT_TRUE(t.equals(0,"кто")); EXPECT_TRUE(t.equals(1,"то"));
    EXPECT_TRUE(t.equals(2,"c++")); EXPECT_TRUE(t.equals(3,"3.14"));
}
TEST(Stemmer, RussianFormsShareStem) {
    char a[256], b[256];
    size_t na=stem_token("книга",strlen("книга"),a), nb=stem_token("книги",strlen("книги"),b);
    a[na]=0; b[nb]=0; ASSERT_STREQ(a,"книг"); ASSERT_STREQ(a,b);
}
TEST(Stemmer, ReturnsNonDictionaryBase) {
    char out[256]; size_t n=stem_token("машинного",strlen("машинного"),out); out[n]=0;
    ASSERT_STREQ(out,"машин");
}
TEST(Stemmer, EnglishForms) {
    char out[256]; size_t n=stem_token("running",strlen("running"),out); out[n]=0;
    ASSERT_STREQ(out,"run");
}
TEST(Lemmatizer, LoadsDictionary) { Lemmatizer l; ASSERT_TRUE(l.open(TEST_DICT)); ASSERT_EQ(l.size(),20); }
TEST(Lemmatizer, NounForms) {
    Lemmatizer l; ASSERT_TRUE(l.open(TEST_DICT)); char out[256]; bool found=false;
    size_t n=l.lemmatize("книгой",strlen("книгой"),out,&found); out[n]=0;
    ASSERT_TRUE(found); ASSERT_STREQ(out,"книга");
}
TEST(Lemmatizer, AdjectiveForms) {
    Lemmatizer l; ASSERT_TRUE(l.open(TEST_DICT)); char out[256];
    size_t n=l.lemmatize("машинного",strlen("машинного"),out); out[n]=0; ASSERT_STREQ(out,"машинный");
}
TEST(Lemmatizer, VerbForms) {
    Lemmatizer l; ASSERT_TRUE(l.open(TEST_DICT)); char out[256];
    size_t n=l.lemmatize("бежали",strlen("бежали"),out); out[n]=0; ASSERT_STREQ(out,"бежать");
}
TEST(Lemmatizer, UnknownUnchanged) {
    Lemmatizer l; ASSERT_TRUE(l.open(TEST_DICT)); char out[256]; bool found=true;
    const char* x="неологизм42"; size_t n=l.lemmatize(x,strlen(x),out,&found); out[n]=0;
    ASSERT_FALSE(found); ASSERT_STREQ(out,x);
}
TEST(Lemmatizer, MissingFileRejected) { Lemmatizer l; ASSERT_FALSE(l.open("/no/such/dictionary.bin")); }
TEST(Lemmatizer, TruncatedFileRejected) {
    char p[]="/tmp/lr4_bad_XXXXXX"; int fd=mkstemp(p); ASSERT_TRUE(fd>=0);
    write(fd,"LR4LEM1",7); close(fd); Lemmatizer l; ASSERT_FALSE(l.open(p)); unlink(p);
}
TEST(Lemmatizer, ReloadClearsOldState) {
    Lemmatizer l; ASSERT_TRUE(l.open(TEST_DICT)); ASSERT_FALSE(l.open("/no/such/file")); ASSERT_FALSE(l.loaded()); ASSERT_EQ(l.size(),0);
}

TEST(Index, BuildStatsAndMeta) {
    Fixture& f=fx(); Searcher r, s, l;
    ASSERT_TRUE(r.open(f.raw,nullptr)); ASSERT_TRUE(s.open(f.stem,nullptr)); ASSERT_TRUE(l.open(f.lemma,&f.lem));
    ASSERT_EQ(r.ndocs(),6); ASSERT_EQ(l.ndocs(),6);
    ASSERT_EQ(r.normalized_mode(),MODE_RAW); ASSERT_EQ(s.normalized_mode(),MODE_STEM); ASSERT_EQ(l.normalized_mode(),MODE_LEMMA);
    EXPECT_TRUE(l.nterms() < r.nterms());
}
TEST(Index, DocumentUrlAndSource) {
    Fixture& f=fx(); Searcher index; ASSERT_TRUE(index.open(f.raw,nullptr));
    char value[128];
    ASSERT_EQ(index.url(1,value,sizeof value),23); ASSERT_STREQ(value,"https://lenta.test/cats");
    ASSERT_EQ(index.source(1,value,sizeof value),5); ASSERT_STREQ(value,"lenta");
}
TEST(Index, LemmaBuildNeedsDictionary) {
    char d[]="/tmp/lr4_empty_XXXXXX"; ASSERT_TRUE(mkdtemp(d)!=nullptr); BuildStats st;
    ASSERT_FALSE(build_index(fx().corpus,d,MODE_LEMMA,nullptr,1,10,&st)); rmdir(d);
}
TEST(Index, MaxDocuments) {
    char d[]="/tmp/lr4_max_XXXXXX"; ASSERT_TRUE(mkdtemp(d)!=nullptr); BuildStats st;
    ASSERT_TRUE(build_index(fx().corpus,d,MODE_RAW,nullptr,2,10,&st)); ASSERT_EQ(st.docs,2);
    char cmd[300]; snprintf(cmd,sizeof cmd,"rm -rf %s",d); (void)system(cmd);
}
TEST(Search, RawDoesNotMergeForms) {
    Fixture& f=fx(); Engine e; ASSERT_TRUE(e.open(f.raw,f.stem,f.lemma,&f.lem)); Vec<uint32_t> out;
    ASSERT_EQ(ids(e,"кошка",MODE_RAW,out),1); ASSERT_EQ(out[0],0);
}
TEST(Search, LemmaMergesForms) {
    Fixture& f=fx(); Engine e; ASSERT_TRUE(e.open(f.raw,f.stem,f.lemma,&f.lem)); Vec<uint32_t> out;
    ASSERT_EQ(ids(e,"кошка",MODE_LEMMA,out),2); EXPECT_TRUE((out[0]==0||out[0]==1)); EXPECT_TRUE((out[1]==0||out[1]==1));
}
TEST(Search, StemMergesForms) {
    Fixture& f=fx(); Engine e; ASSERT_TRUE(e.open(f.raw,f.stem,f.lemma,&f.lem)); Vec<uint32_t> out;
    ASSERT_EQ(ids(e,"кошка",MODE_STEM,out),2);
}
TEST(Search, StemAndLemmaAreDifferentTerms) {
    char stem[256], lemma[256]; size_t sn=stem_token("машинного",strlen("машинного"),stem);
    size_t ln=fx().lem.lemmatize("машинного",strlen("машинного"),lemma); stem[sn]=0; lemma[ln]=0;
    ASSERT_STREQ(stem,"машин"); ASSERT_STREQ(lemma,"машинный");
}
TEST(Search, QueryIsLemmatized) {
    Fixture& f=fx(); Engine e; ASSERT_TRUE(e.open(f.raw,f.stem,f.lemma,&f.lem)); Vec<uint32_t> a,b;
    ASSERT_EQ(ids(e,"машинного",MODE_LEMMA,a),1); ASSERT_EQ(ids(e,"машинный",MODE_LEMMA,b),1); ASSERT_EQ(a[0],b[0]);
}
TEST(Search, UnknownTokenStillSearchable) {
    Fixture& f=fx(); Engine e; ASSERT_TRUE(e.open(nullptr,nullptr,f.lemma,&f.lem)); Vec<uint32_t> out;
    ASSERT_EQ(ids(e,"молоко",MODE_LEMMA,out),1); ASSERT_EQ(out[0],0);
}
TEST(Search, EmptyQuery) {
    Fixture& f=fx(); Engine e; ASSERT_TRUE(e.open(f.raw,f.stem,f.lemma,&f.lem)); Vec<uint32_t> out;
    ASSERT_EQ(ids(e,"...",MODE_LEMMA,out),0);
}
TEST(Search, RepeatedQueryTermNotDoubleCounted) {
    Fixture& f=fx(); Engine e; ASSERT_TRUE(e.open(f.raw,f.stem,f.lemma,&f.lem)); Hit a[5],b[5];
    size_t na=e.search("кошка",strlen("кошка"),MODE_LEMMA,5,a);
    size_t nb=e.search("кошка кошка",strlen("кошка кошка"),MODE_LEMMA,5,b);
    ASSERT_EQ(na,nb); for(size_t i=0;i<na;i++){ EXPECT_EQ(a[i].doc,b[i].doc); ASSERT_NEAR(a[i].score,b[i].score,1e-6); }
}
TEST(Search, ParseModes) {
    Mode m; ASSERT_TRUE(parse_mode("raw",m)); ASSERT_EQ(m,MODE_RAW);
    ASSERT_TRUE(parse_mode("stem",m)); ASSERT_EQ(m,MODE_STEM);
    ASSERT_TRUE(parse_mode("lemma",m)); ASSERT_EQ(m,MODE_LEMMA); ASSERT_FALSE(parse_mode("mixed",m));
}

TEST(Metrics, Precision) { int g[]={3,0,1}; ASSERT_NEAR(precision_at(g,3,3),2.0/3.0,1e-12); }
TEST(Metrics, Dcg) { int g[]={3,1}; ASSERT_NEAR(dcg_at(g,2,2),7.0+1.0/std::log2(3.0),1e-12); }
TEST(Metrics, NdcgIdeal) { int g[]={3,2,1}; ASSERT_NEAR(ndcg_at(g,3,g,3,3),1.0,1e-12); }
TEST(Metrics, ErrRange) { int g[]={3,0,1}; double v=err_at(g,3,3,3); ASSERT_TRUE(v>0.0&&v<=1.0); }

TEST(Stats, CountsAllModeVocabularies) {
    Fixture& f=fx(); CorpusStats s; ASSERT_TRUE(compute_stats(f.corpus,&f.lem,0,nullptr,s));
    ASSERT_EQ(s.docs,6); ASSERT_TRUE(s.vocab_stem < s.vocab_raw); ASSERT_TRUE(s.vocab_lemma < s.vocab_raw);
}
TEST(Eval, QueryAndQrelsLoad) {
    char q[]="/tmp/lr4_q_XXXXXX", r[]="/tmp/lr4_r_XXXXXX"; int fq=mkstemp(q),fr=mkstemp(r);
    const char* qs="q1\tкошки\n", *rs="q1\t0\t3\nq1\t1\t2\n";
    write(fq,qs,strlen(qs)); write(fr,rs,strlen(rs)); close(fq); close(fr);
    QuerySet set; size_t skipped=0; ASSERT_TRUE(set.load_queries(q)); ASSERT_TRUE(set.load_qrels(r,&skipped));
    ASSERT_EQ(set.size(),1); ASSERT_EQ(set.grade(0,0),3); ASSERT_EQ(skipped,0); unlink(q); unlink(r);
}
TEST(Web, UrlDecodeAndEscape) {
    Vec<char> x; url_decode("%D0%BA%D0%BE%D1%88%D0%BA%D0%B0+test",40,x); x.push(0);
    ASSERT_TRUE(strstr(x.data(),"кошка test")!=nullptr);
    Vec<char> h; html_escape("<x&\"",4,h); h.push(0); ASSERT_STREQ(h.data(),"&lt;x&amp;&quot;");
}
TEST(Web, StoredLentaUrl) {
    Fixture& f=fx(); Engine e; ASSERT_TRUE(e.open(f.raw,f.stem,f.lemma,&f.lem)); Vec<char> h;
    render_page(e,"кошки",strlen("кошки"),MODE_RAW,h); h.push(0);
    ASSERT_TRUE(strstr(h.data(),"href=\"https://lenta.test/cats\"")!=nullptr);
    ASSERT_TRUE(strstr(h.data(),"[lenta]")!=nullptr);
}
TEST(Web, PageContainsAllModes) {
    Fixture& f=fx(); Engine e; ASSERT_TRUE(e.open(f.raw,f.stem,f.lemma,&f.lem)); Vec<char> h;
    render_page(e,"кошки",strlen("кошки"),MODE_LEMMA,h); h.push(0);
    ASSERT_TRUE(strstr(h.data(),"value=\"raw\"")!=nullptr);
    ASSERT_TRUE(strstr(h.data(),"value=\"stem\"")!=nullptr);
    ASSERT_TRUE(strstr(h.data(),"value=\"lemma\"")!=nullptr); ASSERT_TRUE(strstr(h.data(),"Кош")!=nullptr);
    ASSERT_TRUE(strstr(h.data(),"href=\"https://example.test/wiki/cat\"")!=nullptr);
    ASSERT_TRUE(strstr(h.data(),"[ruwiki]")!=nullptr);
    ASSERT_TRUE(strstr(h.data(),"target=\"_blank\"")!=nullptr);
}

TEST(CLI, SearchEndToEnd) {
    Fixture& f=fx(); char cmd[1200];
    snprintf(cmd,sizeof cmd,"printf 'кошки\\n' | %s search --raw %s --stem %s --lemma %s --lemma-dict %s --mode lemma --k 3 2>/dev/null",
             LR4_BIN,f.raw,f.stem,f.lemma,TEST_DICT);
    FILE* p=popen(cmd,"r"); ASSERT_TRUE(p!=nullptr); char out[4096]={0}; fread(out,1,sizeof(out)-1,p); int rc=pclose(p);
    ASSERT_EQ(rc,0); ASSERT_TRUE(strstr(out,"Кошка")!=nullptr); ASSERT_TRUE(strstr(out,"Кошки")!=nullptr);
    ASSERT_TRUE(strstr(out,"https://lenta.test/cats")!=nullptr); ASSERT_TRUE(strstr(out,"\tlenta\t")!=nullptr);
}

int main(int argc,char** argv){ return ut::run_all(argc>1?argv[1]:nullptr); }
