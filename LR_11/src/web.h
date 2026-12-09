// Однопоточный HTTP-интерфейс булева поиска на POSIX-сокетах.
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include "boolean_search.h"

namespace lab {

inline int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline void append_text(Vec<char>& out, const char* s) { out.append(s, strlen(s)); }

inline void url_decode(const char* s, size_t n, Vec<char>& out) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '+') out.push(' ');
        else if (s[i] == '%' && i + 2 < n && hex_value(s[i + 1]) >= 0 && hex_value(s[i + 2]) >= 0) {
            out.push(static_cast<char>(hex_value(s[i + 1]) * 16 + hex_value(s[i + 2])));
            i += 2;
        } else out.push(s[i]);
    }
}

inline void html_escape(const char* s, size_t n, Vec<char>& out) {
    for (size_t i = 0; i < n; i++) {
        switch (s[i]) {
            case '&': append_text(out, "&amp;"); break;
            case '<': append_text(out, "&lt;"); break;
            case '>': append_text(out, "&gt;"); break;
            case '"': append_text(out, "&quot;"); break;
            case '\'': append_text(out, "&#39;"); break;
            default: out.push(s[i]);
        }
    }
}

inline bool query_parameter(const char* qs, size_t n, const char* name, Vec<char>& out) {
    size_t name_len = strlen(name), i = 0;
    while (i < n) {
        size_t end = i;
        while (end < n && qs[end] != '&') end++;
        if (end - i > name_len && memcmp(qs + i, name, name_len) == 0 && qs[i + name_len] == '=') {
            url_decode(qs + i + name_len + 1, end - i - name_len - 1, out);
            return true;
        }
        i = end + 1;
    }
    return false;
}

inline void render_search_page(const IndexReader& ix, const char* query, size_t query_len, Vec<char>& html) {
    append_text(html,
        "<!doctype html><html lang=\"ru\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Поиск по сжатому индексу</title><style>body{font:16px system-ui;max-width:920px;margin:40px auto;padding:0 18px}"
        "input{width:min(680px,75%);padding:9px}button{padding:9px 16px}code{background:#f1f3f5;padding:2px 4px}"
        ".error{color:#9b1c1c}.meta{color:#555}.source{color:#667;font-size:.9em}li{margin:.55em 0}"
        "a{color:#075985;text-decoration:none}a:hover{text-decoration:underline}</style></head><body><h1>Поиск по сжатому индексу</h1>"
        "<form method=\"get\" action=\"/\"><input name=\"q\" autofocus value=\"");
    html_escape(query, query_len, html);
    append_text(html, "\" placeholder=\"(поиск AND индекс) OR запрос\"> <button>Найти</button></form>"
                      "<p class=\"meta\">Операторы: <code>NOT</code>, <code>AND</code>, <code>OR</code>; "
                      "приоритет именно в таком порядке. Допустимы скобки и русские И, ИЛИ, НЕ. "
                      "Пробел между термами означает AND.</p>");
    char buf[512];
    snprintf(buf, sizeof buf, "<p class=\"meta\">Индекс: документов — %llu, термов — %llu, стемминг — %s.</p>",
             static_cast<unsigned long long>(ix.ndocs()), static_cast<unsigned long long>(ix.nterms()),
             ix.stemmed() ? "да" : "нет");
    append_text(html, buf);

    if (query_len) {
        Vec<uint32_t> docs;
        QueryError error;
        QueryStats stats;
        double started = now_seconds();
        bool ok = boolean_search(ix, query, query_len, docs, error, stats);
        double elapsed_ms = (now_seconds() - started) * 1000.0;
        if (!ok) {
            snprintf(buf, sizeof buf, "<p class=\"error\"><b>Ошибка в позиции %zu:</b> ", error.position + 1);
            append_text(html, buf);
            html_escape(error.message, strlen(error.message), html);
            append_text(html, "</p>");
        } else {
            snprintf(buf, sizeof buf,
                     "<h2>Найдено: %zu</h2><p class=\"meta\">%.3f мс; прочитано списков: %llu; постингов: %llu</p><ol>",
                     docs.size(), elapsed_ms, static_cast<unsigned long long>(stats.lists_read),
                     static_cast<unsigned long long>(stats.postings_read));
            append_text(html, buf);
            char title[2048], url[4096], source[64];
            size_t show = docs.size() < 100 ? docs.size() : 100;
            for (size_t i = 0; i < show; i++) {
                size_t title_len = ix.title(docs[i], title, sizeof title);
                size_t url_len = ix.url(docs[i], url, sizeof url);
                size_t source_len = ix.source(docs[i], source, sizeof source);
                snprintf(buf, sizeof buf, "<li><span class=\"meta\">[%u]</span> ", docs[i]);
                append_text(html, buf);
                if (url_len) {
                    append_text(html, "<a href=\"");
                    html_escape(url, url_len, html);
                    append_text(html, "\" target=\"_blank\" rel=\"noopener noreferrer\">");
                }
                html_escape(title, title_len, html);
                if (url_len) append_text(html, "</a>");
                if (source_len) {
                    append_text(html, " <span class=\"source\">[");
                    html_escape(source, source_len, html);
                    append_text(html, "]</span>");
                }
                append_text(html, "</li>");
            }
            append_text(html, "</ol>");
            if (docs.size() > show) append_text(html, "<p class=\"meta\">Показаны первые 100 документов.</p>");
        }
    }
    append_text(html, "</body></html>");
}

inline int listen_http(const char* host, int port, int* actual_port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1 ||
        bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) < 0 || listen(fd, 16) < 0) {
        close(fd);
        return -1;
    }
    socklen_t size = sizeof address;
    getsockname(fd, reinterpret_cast<sockaddr*>(&address), &size);
    if (actual_port) *actual_port = ntohs(address.sin_port);
    return fd;
}

inline void socket_write_all(int fd, const char* data, size_t size) {
    while (size) {
        ssize_t written = write(fd, data, size);
        if (written <= 0) return;
        data += written;
        size -= static_cast<size_t>(written);
    }
}

// max_requests == 0 означает работу без ограничения числа запросов.
inline void serve_search(int listen_fd, const IndexReader& ix, int max_requests) {
    for (int served = 0; max_requests == 0 || served < max_requests; served++) {
        int client = accept(listen_fd, nullptr, nullptr);
        if (client < 0) continue;
        char request[16384];
        size_t used = 0;
        while (used < sizeof request - 1) {
            ssize_t got = read(client, request + used, sizeof request - 1 - used);
            if (got <= 0) break;
            used += static_cast<size_t>(got);
            request[used] = 0;
            if (strstr(request, "\r\n\r\n") || strstr(request, "\n\n")) break;
        }
        request[used] = 0;
        Vec<char> body;
        const char* status = "200 OK";
        if (strncmp(request, "GET /", 5) != 0) {
            status = "405 Method Not Allowed";
            append_text(body, "<!doctype html><meta charset=\"utf-8\">Метод не поддерживается");
        } else {
            const char* path = request + 4;
            const char* end = path;
            while (*end && *end != ' ' && *end != '\r' && *end != '\n') end++;
            const char* question = static_cast<const char*>(memchr(path, '?', static_cast<size_t>(end - path)));
            size_t path_len = static_cast<size_t>((question ? question : end) - path);
            if (path_len != 1 || path[0] != '/') {
                status = "404 Not Found";
                append_text(body, "<!doctype html><meta charset=\"utf-8\">Страница не найдена");
            } else {
                Vec<char> query;
                if (question) query_parameter(question + 1, static_cast<size_t>(end - question - 1), "q", query);
                render_search_page(ix, query.data(), query.size(), body);
            }
        }
        char header[320];
        snprintf(header, sizeof header,
                 "HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\n"
                 "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n", status, body.size());
        socket_write_all(client, header, strlen(header));
        socket_write_all(client, body.data(), body.size());
        close(client);
    }
}

}  // namespace lab
