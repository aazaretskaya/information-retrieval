// Веб-интерфейс: минимальный однопоточный HTTP-сервер на сокетах POSIX (без STL).
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include "search.h"

namespace lab {

inline int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Декодирует %XX и '+' (пробел). Результат — в out (добавляется).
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

// Значение параметра name из строки запроса "a=1&b=2" (декодированное).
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

inline void render_page(Engine& e, const char* q, size_t qn, Mode mode, Vec<char>& html) {
    put_str(html, "<!doctype html><html lang=\"ru\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\">"
                  "<title>Лемматизация: сравнение режимов</title>"
                  "<style>body{font:16px system-ui;max-width:920px;margin:40px auto;padding:0 18px;color:#172033}"
                  "form{display:flex;gap:8px}input{flex:1;padding:11px}select,button{padding:10px}"
                  "li{margin:15px 0}.meta{color:#667085;font-size:.9em}a{color:#075985;text-decoration:none}a:hover{text-decoration:underline}</style>"
                  "</head><body><h1>Лемматизация: raw, stem и lemma</h1>"
                  "<form method=\"get\" action=\"/\"><input name=\"q\" size=\"60\" value=\"");
    html_escape(q, qn, html);
    put_str(html, "\"> <select name=\"mode\">");
    const Mode all[3] = {MODE_RAW, MODE_STEM, MODE_LEMMA};
    for (int i = 0; i < 3; i++) {
        if (!e.has(all[i])) continue;
        put_str(html, "<option value=\"");
        put_str(html, mode_name(all[i]));
        put_str(html, all[i] == mode ? "\" selected>" : "\">");
        put_str(html, mode_name(all[i]));
        put_str(html, "</option>");
    }
    put_str(html, "</select> <button>Искать</button></form>");
    if (qn > 0) {
        Hit hits[20];
        size_t cnt = e.search(q, qn, mode, 20, hits);
        char head[128];
        snprintf(head, sizeof head, "<p>Найдено показано: %zu</p><ol>", cnt);
        put_str(html, head);
        char title[2048], url[4096], source[128];
        for (size_t i = 0; i < cnt; i++) {
            size_t tl = e.title(hits[i].doc, title, sizeof title);
            size_t ul = e.url(hits[i].doc, url, sizeof url);
            size_t sl = e.source(hits[i].doc, source, sizeof source);
            put_str(html, "<li>");
            if (ul) {
                put_str(html, "<a href=\"");
                html_escape(url, ul, html);
                put_str(html, "\" target=\"_blank\" rel=\"noopener noreferrer\">");
            }
            html_escape(title, tl, html);
            if (ul) put_str(html, "</a>");
            put_str(html, "<div class=\"meta\">[");
            html_escape(source, sl, html);
            char tail[128];
            snprintf(tail, sizeof tail, "] doc %u, BM25 %.3f</div></li>", hits[i].doc,
                     static_cast<double>(hits[i].score));
            put_str(html, tail);
        }
        put_str(html, "</ol>");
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
inline void serve_loop(int lfd, Engine& e, Mode default_mode, int max_requests) {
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
                Vec<char> q, m;
                Mode mode = default_mode;
                if (qm) {
                    size_t ql = static_cast<size_t>(end - qm - 1);
                    query_param(qm + 1, ql, "q", q);
                    if (query_param(qm + 1, ql, "mode", m)) {
                        m.push(0);
                        Mode pm;
                        if (parse_mode(m.data(), pm) && e.has(pm)) mode = pm;
                    }
                }
                render_page(e, q.data(), q.size(), mode, body);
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
