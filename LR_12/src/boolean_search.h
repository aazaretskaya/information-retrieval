// Разбор и выполнение булевых запросов над дисковым инвертированным индексом.
//
// Грамматика:
//   expression := and_expr { OR and_expr }
//   and_expr   := unary { (AND | implicit_AND) unary }
//   unary      := NOT unary | '(' expression ')' | term
//
// Приоритеты: NOT > AND > OR. Поддерживаются английские и русские операторы.
// Все списки документов отсортированы; операции выполняются линейным слиянием.
#pragma once
#include "index_reader.h"

namespace lab {

enum QueryErrorCode {
    QERR_NONE = 0,
    QERR_EMPTY,
    QERR_EXPECTED_OPERAND,
    QERR_EXPECTED_RPAREN,
    QERR_UNEXPECTED_TOKEN,
    QERR_BAD_TERM,
    QERR_TOO_DEEP,
    QERR_READ_INDEX
};

struct QueryError {
    QueryErrorCode code = QERR_NONE;
    size_t position = 0;
    char message[160] = {0};
};

struct QueryStats {
    uint64_t dictionary_lookups = 0;
    uint64_t lists_read = 0;
    uint64_t postings_read = 0;
    uint64_t merge_operations = 0;
    uint64_t comparisons = 0;
    uint64_t linear_steps = 0;
    uint64_t skip_checks = 0;
    uint64_t skips_taken = 0;
    uint64_t postings_skipped = 0;
    uint64_t skip_links_read = 0;
};

enum SearchMode { SEARCH_LINEAR = 0, SEARCH_SKIPS = 1 };

inline const char* search_mode_name(SearchMode mode) {
    return mode == SEARCH_SKIPS ? "skip" : "linear";
}

inline bool parse_search_mode(const char* value, SearchMode& mode) {
    if (!strcmp(value, "skip") || !strcmp(value, "skips")) { mode = SEARCH_SKIPS; return true; }
    if (!strcmp(value, "linear")) { mode = SEARCH_LINEAR; return true; }
    return false;
}

inline void query_error(QueryError& e, QueryErrorCode code, size_t pos, const char* message) {
    if (e.code != QERR_NONE) return;
    e.code = code;
    e.position = pos;
    snprintf(e.message, sizeof e.message, "%s", message);
}

inline void set_intersection(const Vec<uint32_t>& a, const Vec<uint32_t>& b, Vec<uint32_t>& out) {
    out.clear();
    out.reserve(a.size() < b.size() ? a.size() : b.size());
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] < b[j]) i++;
        else if (b[j] < a[i]) j++;
        else { out.push(a[i]); i++; j++; }
    }
}

inline void posting_intersection_linear(const PostingList& a, const PostingList& b,
                                        PostingList& out, QueryStats& stats, bool make_output_skips) {
    out.clear();
    out.docs.reserve(a.docs.size() < b.docs.size() ? a.docs.size() : b.docs.size());
    size_t i = 0, j = 0;
    while (i < a.docs.size() && j < b.docs.size()) {
        stats.comparisons++;
        if (a.docs[i] < b.docs[j]) { i++; stats.linear_steps++; }
        else if (b.docs[j] < a.docs[i]) { j++; stats.linear_steps++; }
        else {
            out.docs.push(a.docs[i]);
            i++; j++;
            stats.linear_steps += 2;
        }
    }
    if (make_output_skips) out.rebuild_skips();
}

inline void posting_intersection_skips(const PostingList& a, const PostingList& b,
                                       PostingList& out, QueryStats& stats, bool make_output_skips = true) {
    out.clear();
    out.docs.reserve(a.docs.size() < b.docs.size() ? a.docs.size() : b.docs.size());
    size_t i = 0, j = 0;
    while (i < a.docs.size() && j < b.docs.size()) {
        stats.comparisons++;
        if (a.docs[i] == b.docs[j]) {
            out.docs.push(a.docs[i]);
            i++; j++;
            stats.linear_steps += 2;
            continue;
        }
        if (a.docs[i] < b.docs[j]) {
            bool jumped = false;
            SkipLink link;
            while (skip_from(a, i, link)) {
                stats.skip_checks++;
                if (link.target_doc > b.docs[j]) break;
                stats.skips_taken++;
                stats.postings_skipped += link.to_index - link.from_index;
                i = link.to_index;
                jumped = true;
            }
            if (!jumped) { i++; stats.linear_steps++; }
        } else {
            bool jumped = false;
            SkipLink link;
            while (skip_from(b, j, link)) {
                stats.skip_checks++;
                if (link.target_doc > a.docs[i]) break;
                stats.skips_taken++;
                stats.postings_skipped += link.to_index - link.from_index;
                j = link.to_index;
                jumped = true;
            }
            if (!jumped) { j++; stats.linear_steps++; }
        }
    }
    if (make_output_skips) out.rebuild_skips();
}

inline void set_union(const Vec<uint32_t>& a, const Vec<uint32_t>& b, Vec<uint32_t>& out) {
    out.clear();
    out.reserve(a.size() + b.size());
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        if (j == b.size() || (i < a.size() && a[i] < b[j])) out.push(a[i++]);
        else if (i == a.size() || b[j] < a[i]) out.push(b[j++]);
        else { out.push(a[i]); i++; j++; }
    }
}

inline void set_difference(const Vec<uint32_t>& a, const Vec<uint32_t>& b, Vec<uint32_t>& out) {
    out.clear();
    out.reserve(a.size());
    size_t i = 0, j = 0;
    while (i < a.size()) {
        while (j < b.size() && b[j] < a[i]) j++;
        if (j == b.size() || a[i] < b[j]) out.push(a[i]);
        i++;
    }
}

inline void set_complement(const Vec<uint32_t>& a, uint64_t ndocs, Vec<uint32_t>& out) {
    out.clear();
    if (ndocs > 0xFFFFFFFFULL) die("docID does not fit uint32");
    out.reserve(static_cast<size_t>(ndocs) - (a.size() < ndocs ? a.size() : static_cast<size_t>(ndocs)));
    size_t j = 0;
    for (uint32_t d = 0; static_cast<uint64_t>(d) < ndocs; d++) {
        while (j < a.size() && a[j] < d) j++;
        if (j == a.size() || a[j] != d) out.push(d);
    }
}

enum QueryTokenKind { QT_END, QT_TERM, QT_AND, QT_OR, QT_NOT, QT_LPAREN, QT_RPAREN };

struct QueryToken {
    QueryTokenKind kind = QT_END;
    size_t pos = 0;
    size_t len = 0;
};

inline bool ascii_ieq(const char* s, size_t n, const char* word) {
    size_t wn = strlen(word);
    if (n != wn) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char a = static_cast<unsigned char>(s[i]);
        unsigned char b = static_cast<unsigned char>(word[i]);
        if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a + ('a' - 'A'));
        if (a != b) return false;
    }
    return true;
}

inline bool bytes_eq(const char* s, size_t n, const char* word) {
    return n == strlen(word) && memcmp(s, word, n) == 0;
}

class QueryLexer {
public:
    QueryLexer(const char* query, size_t size) : q_(query), n_(size), pos_(0) {}

    QueryToken next() {
        while (pos_ < n_ && static_cast<unsigned char>(q_[pos_]) <= 0x20) pos_++;
        QueryToken t;
        t.pos = pos_;
        if (pos_ == n_) return t;
        if (q_[pos_] == '(') { pos_++; t.kind = QT_LPAREN; t.len = 1; return t; }
        if (q_[pos_] == ')') { pos_++; t.kind = QT_RPAREN; t.len = 1; return t; }
        size_t begin = pos_;
        while (pos_ < n_ && static_cast<unsigned char>(q_[pos_]) > 0x20 && q_[pos_] != '(' && q_[pos_] != ')') pos_++;
        t.pos = begin;
        t.len = pos_ - begin;
        const char* s = q_ + begin;
        if (ascii_ieq(s, t.len, "and") || bytes_eq(s, t.len, "и") || bytes_eq(s, t.len, "И")) t.kind = QT_AND;
        else if (ascii_ieq(s, t.len, "or") || bytes_eq(s, t.len, "или") || bytes_eq(s, t.len, "ИЛИ")) t.kind = QT_OR;
        else if (ascii_ieq(s, t.len, "not") || bytes_eq(s, t.len, "не") || bytes_eq(s, t.len, "НЕ")) t.kind = QT_NOT;
        else t.kind = QT_TERM;
        return t;
    }

private:
    const char* q_;
    size_t n_, pos_;
};

enum QueryNodeKind { QN_TERM, QN_AND, QN_OR, QN_NOT };

struct QueryNode {
    QueryNodeKind kind;
    int left;
    int right;
    size_t pos;
    size_t len;
};

class QueryParser {
public:
    QueryParser(const char* query, size_t size, QueryError& error)
        : lexer_(query, size), error_(error), depth_(0) { token_ = lexer_.next(); }

    int parse() {
        if (token_.kind == QT_END) {
            query_error(error_, QERR_EMPTY, 0, "пустой запрос");
            return -1;
        }
        int root = parse_or();
        if (root >= 0 && token_.kind != QT_END)
            query_error(error_, QERR_UNEXPECTED_TOKEN, token_.pos, "неожиданный элемент запроса");
        return error_.code == QERR_NONE ? root : -1;
    }

    const QueryNode& node(int i) const { return nodes_[static_cast<size_t>(i)]; }

private:
    int add(QueryNodeKind kind, int left, int right, size_t pos, size_t len) {
        QueryNode n{kind, left, right, pos, len};
        nodes_.push(n);
        return static_cast<int>(nodes_.size() - 1);
    }

    void consume() { token_ = lexer_.next(); }

    bool begins_unary(QueryTokenKind k) const { return k == QT_TERM || k == QT_NOT || k == QT_LPAREN; }

    int parse_or() {
        int left = parse_and();
        while (left >= 0 && token_.kind == QT_OR) {
            size_t p = token_.pos;
            consume();
            int right = parse_and();
            if (right < 0) return -1;
            left = add(QN_OR, left, right, p, 0);
        }
        return left;
    }

    int parse_and() {
        int left = parse_unary();
        while (left >= 0 && (token_.kind == QT_AND || begins_unary(token_.kind))) {
            size_t p = token_.pos;
            if (token_.kind == QT_AND) consume();
            int right = parse_unary();
            if (right < 0) return -1;
            left = add(QN_AND, left, right, p, 0);
        }
        return left;
    }

    int parse_unary() {
        if (++depth_ > 256) {
            query_error(error_, QERR_TOO_DEEP, token_.pos, "слишком большая глубина скобок или NOT");
            depth_--;
            return -1;
        }
        int result = -1;
        if (token_.kind == QT_NOT) {
            size_t p = token_.pos;
            consume();
            int child = parse_unary();
            if (child >= 0) result = add(QN_NOT, child, -1, p, 0);
        } else if (token_.kind == QT_LPAREN) {
            size_t p = token_.pos;
            consume();
            if (token_.kind == QT_RPAREN) query_error(error_, QERR_EXPECTED_OPERAND, token_.pos, "пустые скобки");
            else result = parse_or();
            if (error_.code == QERR_NONE) {
                if (token_.kind != QT_RPAREN) query_error(error_, QERR_EXPECTED_RPAREN, p, "нет закрывающей скобки");
                else consume();
            }
        } else if (token_.kind == QT_TERM) {
            QueryToken t = token_;
            consume();
            result = add(QN_TERM, -1, -1, t.pos, t.len);
        } else {
            query_error(error_, QERR_EXPECTED_OPERAND, token_.pos, "ожидался терм, NOT или открывающая скобка");
        }
        depth_--;
        return error_.code == QERR_NONE ? result : -1;
    }

    QueryLexer lexer_;
    QueryToken token_;
    QueryError& error_;
    Vec<QueryNode> nodes_;
    int depth_;
};

struct OneTermCollector {
    char term[MAX_TOKEN_BYTES + 16];
    size_t len = 0;
    size_t count = 0;
    bool stem = false;
    void operator()(const char* t, size_t n, size_t) {
        count++;
        if (count == 1) len = make_term(t, n, stem, term);
    }
};

class QueryEvaluator {
public:
    QueryEvaluator(const IndexReader& index, const char* query, QueryParser& parser,
                   QueryError& error, QueryStats& stats, SearchMode mode)
        : ix_(index), q_(query), parser_(parser), error_(error), stats_(stats), mode_(mode) {}

    bool evaluate(int root, PostingList& out) { return eval(root, out, 0, false); }

private:
    bool eval(int id, PostingList& out, int depth, bool want_output_skips) {
        if (depth > 512) {
            query_error(error_, QERR_TOO_DEEP, 0, "слишком сложный запрос");
            return false;
        }
        const QueryNode& n = parser_.node(id);
        if (n.kind == QN_TERM) return eval_term(n, out, want_output_skips);
        PostingList left, right, merged;
        if (n.kind == QN_NOT) {
            if (!eval(n.left, left, depth + 1, false)) return false;
            set_complement(left.docs, ix_.ndocs(), merged.docs);
            if (mode_ == SEARCH_SKIPS && want_output_skips) merged.rebuild_skips();
            stats_.merge_operations++;
            out.swap(merged);
            return true;
        }
        bool child_skips = mode_ == SEARCH_SKIPS && n.kind == QN_AND;
        if (!eval(n.left, left, depth + 1, child_skips)) return false;
        if (!eval(n.right, right, depth + 1, child_skips)) return false;
        if (n.kind == QN_AND) {
            if (mode_ == SEARCH_SKIPS)
                posting_intersection_skips(left, right, merged, stats_, want_output_skips);
            else posting_intersection_linear(left, right, merged, stats_, false);
        } else {
            set_union(left.docs, right.docs, merged.docs);
            if (mode_ == SEARCH_SKIPS && want_output_skips) merged.rebuild_skips();
        }
        stats_.merge_operations++;
        out.swap(merged);
        return true;
    }

    bool eval_term(const QueryNode& n, PostingList& out, bool want_skips) {
        OneTermCollector collector;
        collector.stem = ix_.stemmed();
        tokenize(q_ + n.pos, n.len, collector);
        if (collector.count != 1 || collector.len == 0) {
            query_error(error_, QERR_BAD_TERM, n.pos,
                        collector.count > 1 ? "терм распался на несколько токенов; соедините их оператором AND"
                                            : "элемент запроса не является индексируемым термом");
            return false;
        }
        stats_.dictionary_lookups++;
        long e = ix_.lookup(collector.term, collector.len);
        if (e < 0) { out.clear(); return true; }
        size_t entry = static_cast<size_t>(e);
        if (!ix_.read_posting_list(entry, out, mode_ == SEARCH_SKIPS && want_skips)) {
            query_error(error_, QERR_READ_INDEX, n.pos, "ошибка чтения списка документов");
            return false;
        }
        stats_.lists_read++;
        stats_.postings_read += ix_.df(entry);
        stats_.skip_links_read += out.skips.size();
        return true;
    }

    const IndexReader& ix_;
    const char* q_;
    QueryParser& parser_;
    QueryError& error_;
    QueryStats& stats_;
    SearchMode mode_;
};

inline bool boolean_search(const IndexReader& ix, const char* query, size_t size,
                           Vec<uint32_t>& result, QueryError& error, QueryStats& stats,
                           SearchMode mode = SEARCH_SKIPS) {
    result.clear();
    error = QueryError();
    stats = QueryStats();
    QueryParser parser(query, size, error);
    int root = parser.parse();
    if (root < 0) return false;
    QueryEvaluator evaluator(ix, query, parser, error, stats, mode);
    PostingList evaluated;
    if (!evaluator.evaluate(root, evaluated)) return false;
    result.swap(evaluated.docs);
    return true;
}

}  // namespace lab
