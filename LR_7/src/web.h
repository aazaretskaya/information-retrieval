// Веб-интерфейс просмотра булева индекса: форма ввода слов -> для каждого терма число документов (df)
// и первые документы из его списка. Однопоточный HTTP-сервер на сокетах POSIX (без STL).
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include "index_reader.h"

namespace lab {

inline int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Декодирует %XX и '+' (пробел); результат добавляется в out.
inline void url_decode(const char* s, size_t n, Vec<char>& out) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '+') out.push(' ');
        else if (s[i] == '%' && i + 2 < n && hex_val(s[i + 1]) >= 0 && hex_val(s[i + 2]) >= 0) {
            out.push(static_cast<char>(hex_val(s[i + 1]) * 16 + hex_val(s[i + 2])));
            i += 2;
        } else out.push(s[i]);
    }
}

inline void put_str(Vec<char>& out, const char* s) { out.append(s, strlen(s)); }

inline void html_escape(const char* s, size_t n, Vec<char>& out) {
    for (size_t i = 0; i < n; i++) {
        switch (s[i]) {
            case '&': put_str(out, "&amp;"); break;
            case '<': put_str(out, "&lt;"); break;
            case '>': put_str(out, "&gt;"); break;
            case '"': put_str(out, "&quot;"); break;
            case '\'': put_str(out, "&#39;"); break;
            default: out.push(s[i]);
        }
    }
}

inline bool query_param(const char* qs, size_t n, const char* name, Vec<char>& out) {
    size_t nl = strlen(name), i = 0;
    while (i < n) {
        size_t j = i;
        while (j < n && qs[j] != '&') j++;
        if (j - i > nl && memcmp(qs + i, name, nl) == 0 && qs[i + nl] == '=') {
            url_decode(qs + i + nl + 1, j - i - nl - 1, out);
            return true;
        }
        i = j + 1;
    }
    return false;
}

const size_t WEB_SHOW_DOCS = 50;

inline void render_page(const IndexReader& ix, const char* q, size_t qn, Vec<char>& html) {
    put_str(html, "<!doctype html><html lang=\"ru\"><head><meta charset=\"utf-8\">"
                  "<title>Булев индекс</title></head><body><h1>Булев индекс</h1>"
                  "<form method=\"get\" action=\"/\"><input name=\"q\" size=\"50\" value=\"");
    html_escape(q, qn, html);
    put_str(html, "\"> <button>Показать списки документов</button></form>");
    char buf[256];
    snprintf(buf, sizeof buf, "<p><small>документов: %llu, термов: %llu, постингов: %llu, стемминг: %s</small></p>",
             static_cast<unsigned long long>(ix.ndocs()), static_cast<unsigned long long>(ix.nterms()),
             static_cast<unsigned long long>(ix.npostings()), ix.stemmed() ? "да" : "нет");
    put_str(html, buf);
    if (qn > 0) {
        StrMap seen;
        struct Em {
            const IndexReader* ix;
            StrMap* seen;
            Vec<char>* html;
            void operator()(const char* t, size_t n, size_t) {
                char term[MAX_TOKEN_BYTES + 16];
                size_t tl = make_term(t, n, ix->stemmed(), term);
                if (tl == 0) return;
                bool added;
                seen->get_or_add(term, tl, &added);
                if (!added) return;
                put_str(*html, "<h3>");
                html_escape(term, tl, *html);
                long e = ix->lookup(term, tl);
                if (e < 0) { put_str(*html, " — не найден в индексе</h3>"); return; }
                char b[96];
                snprintf(b, sizeof b, " — документов: %u</h3><ol>", ix->df(static_cast<size_t>(e)));
                put_str(*html, b);
                Vec<uint32_t> list;
                ix->read_postings(static_cast<size_t>(e), list);
                char title[1024], url[2048], source[64];
                for (size_t i = 0; i < list.size() && i < WEB_SHOW_DOCS; i++) {
                    size_t l = ix->title(list[i], title, sizeof title);
                    size_t ul = ix->url(list[i], url, sizeof url);
                    size_t sl = ix->source(list[i], source, sizeof source);
                    snprintf(b, sizeof b, "<li>[%u] ", list[i]);
                    put_str(*html, b);
                    if (ul > 0) {
                        put_str(*html, "<a href=\"");
                        html_escape(url, ul, *html);
                        put_str(*html, "\" target=\"_blank\" rel=\"noopener noreferrer\">");
                    }
                    html_escape(title, l, *html);
                    if (ul > 0) put_str(*html, "</a>");
                    if (sl > 0) {
                        put_str(*html, " <small>[");
                        html_escape(source, sl, *html);
                        put_str(*html, "]</small>");
                    }
                    put_str(*html, "</li>");
                }
                put_str(*html, "</ol>");
            }
        } em{&ix, &seen, &html};
        tokenize(q, qn, em);
    }
    put_str(html, "</body></html>");
}

// Создаёт слушающий сокет. port == 0 — выбрать свободный (реальный порт — в *bound).
inline int listen_on(const char* host, int port, int* bound) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, host, &a.sin_addr) != 1) { close(fd); return -1; }
    if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) < 0 || listen(fd, 16) < 0) {
        close(fd);
        return -1;
    }
    socklen_t sl = sizeof a;
    getsockname(fd, reinterpret_cast<sockaddr*>(&a), &sl);
    if (bound) *bound = ntohs(a.sin_port);
    return fd;
}

inline void send_all(int fd, const char* p, size_t n) {
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w <= 0) return;
        p += w;
        n -= static_cast<size_t>(w);
    }
}

// Обслуживает запросы; max_requests == 0 — бесконечно.
inline void serve_loop(int lfd, const IndexReader& ix, int max_requests) {
    for (int served = 0; max_requests == 0 || served < max_requests; served++) {
        int c = accept(lfd, nullptr, nullptr);
        if (c < 0) continue;
        char req[8192];
        size_t got = 0;
        while (got < sizeof req - 1) {
            ssize_t r = read(c, req + got, sizeof req - 1 - got);
            if (r <= 0) break;
            got += static_cast<size_t>(r);
            req[got] = 0;
            if (strstr(req, "\r\n\r\n") || strstr(req, "\n\n")) break;
        }
        req[got] = 0;
        Vec<char> body, resp;
        const char* status = "200 OK";
        if (strncmp(req, "GET /", 5) != 0) {
            status = "405 Method Not Allowed";
            put_str(body, "<!doctype html><meta charset=\"utf-8\">405");
        } else {
            const char* path = req + 4;
            const char* end = path;
            while (*end && *end != ' ' && *end != '\r' && *end != '\n') end++;
            const char* qm = static_cast<const char*>(memchr(path, '?', static_cast<size_t>(end - path)));
            size_t pathlen = static_cast<size_t>((qm ? qm : end) - path);
            if (pathlen != 1) {
                status = "404 Not Found";
                put_str(body, "<!doctype html><meta charset=\"utf-8\">404");
            } else {
                Vec<char> q;
                if (qm) query_param(qm + 1, static_cast<size_t>(end - qm - 1), "q", q);
                render_page(ix, q.data(), q.size(), body);
            }
        }
        char head[256];
        snprintf(head, sizeof head,
                 "HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\n"
                 "Connection: close\r\n\r\n", status, body.size());
        put_str(resp, head);
        resp.append(body.data(), body.size());
        send_all(c, resp.data(), resp.size());
        close(c);
    }
}

}  // namespace lab
