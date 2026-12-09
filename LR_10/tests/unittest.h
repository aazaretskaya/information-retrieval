// Минимальный фреймворк модульных тестов (в стиле Google Test), без STL.
// TEST(Набор, Имя) { ... }   ASSERT_* прерывает тест при ошибке, EXPECT_* — продолжает.
// Вывод каждого тест-кейса отделён строками [ RUN ] / [ OK ] или [ FAILED ].
// Запуск: ./test_lr10 [подстрока-фильтр]
#pragma once
#include <cmath>
#include <cstdio>
#include <cstring>

namespace ut {

struct Case {
    const char* suite;
    const char* name;
    void (*fn)();
    Case* next;
};
inline Case*& head() { static Case* h = nullptr; return h; }
inline Case*& tail() { static Case* t = nullptr; return t; }
inline int& failures_in_case() { static int f = 0; return f; }

struct Registrar {
    explicit Registrar(Case* c) {
        c->next = nullptr;
        if (tail()) tail()->next = c; else head() = c;
        tail() = c;
    }
};

inline void fail(const char* file, int line, const char* msg) {
    printf("    %s:%d: %s\n", file, line, msg);
    failures_in_case()++;
}

inline int run_all(const char* filter) {
    int total = 0, failed = 0;
    for (Case* c = head(); c; c = c->next) {
        char full[256];
        snprintf(full, sizeof full, "%s.%s", c->suite, c->name);
        if (filter && !strstr(full, filter)) continue;
        total++;
        failures_in_case() = 0;
        printf("[ RUN      ] %s\n", full);
        fflush(stdout);
        c->fn();
        if (failures_in_case()) { printf("[  FAILED  ] %s\n", full); failed++; }
        else printf("[       OK ] %s\n", full);
    }
    printf("\n[==========] %d test(s) ran\n", total);
    printf("[  PASSED  ] %d\n", total - failed);
    if (failed) printf("[  FAILED  ] %d\n", failed);
    return failed ? 1 : 0;
}

}  // namespace ut

#define TEST(suite, name)                                                        \
    static void ut_##suite##_##name();                                           \
    static ut::Case ut_case_##suite##_##name = {#suite, #name, ut_##suite##_##name, nullptr}; \
    static ut::Registrar ut_reg_##suite##_##name(&ut_case_##suite##_##name);     \
    static void ut_##suite##_##name()

#define UT_FAIL_(msg, ret) do { ut::fail(__FILE__, __LINE__, msg); ret; } while (0)
#define UT_NOP_ (void)0

#define ASSERT_TRUE(c) do { if (!(c)) UT_FAIL_("ASSERT_TRUE failed: " #c, return); } while (0)
#define ASSERT_FALSE(c) do { if (c) UT_FAIL_("ASSERT_FALSE failed: " #c, return); } while (0)
#define EXPECT_FALSE(c) do { if (c) UT_FAIL_("EXPECT_FALSE failed: " #c, UT_NOP_); } while (0)
#define EXPECT_TRUE(c) do { if (!(c)) UT_FAIL_("EXPECT_TRUE failed: " #c, UT_NOP_); } while (0)

#define ASSERT_EQ(a, b) do { long long ut_a = (long long)(a), ut_b = (long long)(b); \
    if (ut_a != ut_b) { char ut_m[256]; snprintf(ut_m, sizeof ut_m, "%s failed: %lld != %lld", "ASSERT_EQ(" #a ", " #b ")", ut_a, ut_b); \
        UT_FAIL_(ut_m, return); } } while (0)
#define EXPECT_EQ(a, b) do { long long ut_a = (long long)(a), ut_b = (long long)(b); \
    if (ut_a != ut_b) { char ut_m[256]; snprintf(ut_m, sizeof ut_m, "%s failed: %lld != %lld", "EXPECT_EQ(" #a ", " #b ")", ut_a, ut_b); \
        UT_FAIL_(ut_m, UT_NOP_); } } while (0)

#define ASSERT_STREQ(a, b) do { const char* ut_a = (a); const char* ut_b = (b); \
    if (strcmp(ut_a, ut_b) != 0) { char ut_m[1024]; snprintf(ut_m, sizeof ut_m, "%s failed: \"%s\" != \"%s\"", "ASSERT_STREQ(" #a ", " #b ")", ut_a, ut_b); \
        UT_FAIL_(ut_m, return); } } while (0)
#define EXPECT_STREQ(a, b) do { const char* ut_a = (a); const char* ut_b = (b); \
    if (strcmp(ut_a, ut_b) != 0) { char ut_m[1024]; snprintf(ut_m, sizeof ut_m, "%s failed: \"%s\" != \"%s\"", "EXPECT_STREQ(" #a ", " #b ")", ut_a, ut_b); \
        UT_FAIL_(ut_m, UT_NOP_); } } while (0)

#define ASSERT_NEAR(a, b, eps) do { double ut_a = (a), ut_b = (b); \
    if (!(std::fabs(ut_a - ut_b) <= (eps))) { char ut_m[256]; snprintf(ut_m, sizeof ut_m, "%s failed: %.9f vs %.9f", "ASSERT_NEAR(" #a ", " #b ")", ut_a, ut_b); \
        UT_FAIL_(ut_m, return); } } while (0)
