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
#include "synonym_manager.h"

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
    uint64_t expanded_terms = 0;
    uint64_t synonyms_added = 0;
};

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
                   QueryError& error, QueryStats& stats,
                   const SynonymDictionary* synonyms, Vec<char>* expansion_trace)
        : ix_(index), q_(query), parser_(parser), error_(error), stats_(stats),
          synonyms_(synonyms), trace_(expansion_trace) {}

    bool evaluate(int root, Vec<uint32_t>& out) { return eval(root, out, 0); }

private:
    bool eval(int id, Vec<uint32_t>& out, int depth) {
        if (depth > 512) {
            query_error(error_, QERR_TOO_DEEP, 0, "слишком сложный запрос");
            return false;
        }
        const QueryNode& n = parser_.node(id);
        if (n.kind == QN_TERM) return eval_term(n, out);
        Vec<uint32_t> left, right, merged;
        if (!eval(n.left, left, depth + 1)) return false;
        if (n.kind == QN_NOT) {
            set_complement(left, ix_.ndocs(), merged);
            stats_.merge_operations++;
            out.swap(merged);
            return true;
        }
        if (!eval(n.right, right, depth + 1)) return false;
        if (n.kind == QN_AND) set_intersection(left, right, merged);
        else set_union(left, right, merged);
        stats_.merge_operations++;
        out.swap(merged);
        return true;
    }

    bool eval_term(const QueryNode& n, Vec<uint32_t>& out) {
        OneTermCollector collector;
        collector.stem = ix_.stemmed();
        tokenize(q_ + n.pos, n.len, collector);
        if (collector.count != 1 || collector.len == 0) {
            query_error(error_, QERR_BAD_TERM, n.pos,
                        collector.count > 1 ? "терм распался на несколько токенов; соедините их оператором AND"
                                            : "элемент запроса не является индексируемым термом");
            return false;
        }
        const SynonymGroup* group = nullptr;
        if (!synonyms_ || !synonyms_->group_for(collector.term, collector.len, group))
            return read_one_term(collector.term, collector.len, n.pos, out);

        stats_.expanded_terms++;
        if (group->count > 0) stats_.synonyms_added += group->count - 1;
        append_trace(collector.term, collector.len, *group);
        out.clear();
        Vec<uint32_t> current, merged;
        for (size_t i = 0; i < group->count; i++) {
            const char* term = synonyms_->member_term(*group, i);
            size_t size = synonyms_->member_length(*group, i);
            if (!read_one_term(term, size, n.pos, current)) return false;
            if (out.empty()) out.swap(current);
            else if (!current.empty()) {
                set_union(out, current, merged);
                stats_.merge_operations++;
                out.swap(merged);
            }
        }
        return true;
    }

    bool read_one_term(const char* term, size_t size, size_t position, Vec<uint32_t>& out) {
        stats_.dictionary_lookups++;
        long found = ix_.lookup(term, size);
        if (found < 0) { out.clear(); return true; }
        size_t entry = static_cast<size_t>(found);
        if (!ix_.read_postings(entry, out)) {
            query_error(error_, QERR_READ_INDEX, position, "ошибка чтения списка документов");
            return false;
        }
        stats_.lists_read++;
        stats_.postings_read += ix_.df(entry);
        return true;
    }

    void append_trace(const char* original, size_t original_size, const SynonymGroup& group) {
        if (!trace_) return;
        if (!trace_->empty()) trace_append_cstr(trace_, "; ");
        trace_append(trace_, original, original_size);
        trace_append_cstr(trace_, " -> (");
        for (size_t i = 0; i < group.count; i++) {
            if (i) trace_append_cstr(trace_, " OR ");
            trace_append(trace_, synonyms_->member_term(group, i), synonyms_->member_length(group, i));
        }
        trace_append_cstr(trace_, ")");
    }

    const IndexReader& ix_;
    const char* q_;
    QueryParser& parser_;
    QueryError& error_;
    QueryStats& stats_;
    const SynonymDictionary* synonyms_;
    Vec<char>* trace_;
};

inline bool boolean_search(const IndexReader& ix, const char* query, size_t size,
                           Vec<uint32_t>& result, QueryError& error, QueryStats& stats,
                           const SynonymDictionary* synonyms = nullptr,
                           Vec<char>* expansion_trace = nullptr) {
    result.clear();
    error = QueryError();
    stats = QueryStats();
    QueryParser parser(query, size, error);
    int root = parser.parse();
    if (root < 0) return false;
    if (expansion_trace) expansion_trace->clear();
    QueryEvaluator evaluator(ix, query, parser, error, stats, synonyms, expansion_trace);
    return evaluator.evaluate(root, result);
}

}  // namespace lab
