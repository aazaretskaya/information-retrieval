// Minimal HTML interface for TF-IDF search.
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include "tfidf.h"

namespace lab13 {

inline void append_text(Vec<char>& out, const char* value) { out.append(value, strlen(value)); }

inline int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

inline void url_decode(const char* source, size_t length, Vec<char>& out) {
    for (size_t i = 0; i < length; i++) {
        if (source[i] == '+') out.push(' ');
        else if (source[i] == '%' && i + 2 < length && hex_digit(source[i + 1]) >= 0 && hex_digit(source[i + 2]) >= 0) {
            out.push(static_cast<char>(hex_digit(source[i + 1]) * 16 + hex_digit(source[i + 2])));
            i += 2;
        } else out.push(source[i]);
    }
}

inline void html_escape(const char* source, size_t length, Vec<char>& out) {
    for (size_t i = 0; i < length; i++) {
        if (source[i] == '&') append_text(out, "&amp;");
        else if (source[i] == '<') append_text(out, "&lt;");
        else if (source[i] == '>') append_text(out, "&gt;");
        else if (source[i] == '"') append_text(out, "&quot;");
        else if (source[i] == '\'') append_text(out, "&#39;");
        else out.push(source[i]);
    }
}

inline bool query_parameter(const char* query, size_t length, const char* name, Vec<char>& value) {
    size_t name_length = strlen(name), i = 0;
    while (i < length) {
        size_t end = i;
        while (end < length && query[end] != '&') end++;
        if (end > i + name_length && memcmp(query + i, name, name_length) == 0 && query[i + name_length] == '=') {
            url_decode(query + i + name_length + 1, end - i - name_length - 1, value);
            return true;
        }
        i = end + 1;
    }
    return false;
}

inline void render_page(Index& index, const char* query, size_t query_length, Vec<char>& html) {
    append_text(html,
        "<!doctype html><html lang=\"ru\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width\">"
        "<title>TF-IDF поиск</title><style>body{font-family:system-ui,sans-serif;max-width:900px;margin:40px auto;padding:0 18px;color:#172033}"
        "form{display:flex;gap:8px}input{flex:1;padding:12px;border:1px solid #aab3c2;border-radius:8px}button{padding:10px 18px;border:0;border-radius:8px;background:#3157d5;color:white}"
        "li{margin:16px 0}.score{color:#667085;font-size:.9em}a{color:#244bb8;text-decoration:none}a:hover{text-decoration:underline}</style></head><body><h1>Ранжированный поиск TF-IDF</h1>"
        "<form method=\"get\"><input name=\"q\" placeholder=\"Введите запрос\" value=\"");
    html_escape(query, query_length, html);
    append_text(html, "\"><button>Найти</button></form>");
    if (query_length) {
        Hit hits[20];
        SearchStats stats;
        size_t count = index.search(query, query_length, 20, hits, &stats);
        char line[256];
        snprintf(line, sizeof line, "<p>Показано: %zu; кандидатов: %llu; прочитано постингов: %llu.</p><ol>", count,
                 static_cast<unsigned long long>(stats.candidates), static_cast<unsigned long long>(stats.postings_read));
        append_text(html, line);
        char title[2048], url[4096], source[128];
        for (size_t i = 0; i < count; i++) {
            size_t title_length = index.title(hits[i].doc, title, sizeof title);
            size_t url_length = index.url(hits[i].doc, url, sizeof url);
            size_t source_length = index.source(hits[i].doc, source, sizeof source);
            append_text(html, "<li><strong>");
            if (url_length) {
                append_text(html, "<a href=\"");
                html_escape(url, url_length, html);
                append_text(html, "\" target=\"_blank\" rel=\"noopener noreferrer\">");
            }
            html_escape(title, title_length, html);
            if (url_length) append_text(html, "</a>");
            append_text(html, "</strong><div class=\"score\">[");
            html_escape(source, source_length, html);
            snprintf(line, sizeof line, "] docID %u; cosine %.6f</div></li>", hits[i].doc, hits[i].score);
            append_text(html, line);
        }
        append_text(html, "</ol>");
    }
    append_text(html, "</body></html>");
}

inline int listen_http(const char* host, int port, int* actual_port) {
    int socket_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (socket_fd < 0) return -1;
    int one = 1;
    setsockopt(socket_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1 ||
        bind(socket_fd, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 ||
        listen(socket_fd, 16) != 0) {
        close(socket_fd); return -1;
    }
    socklen_t size = sizeof address;
    getsockname(socket_fd, reinterpret_cast<sockaddr*>(&address), &size);
    if (actual_port) *actual_port = ntohs(address.sin_port);
    return socket_fd;
}

inline void send_bytes(int descriptor, const char* data, size_t length) {
    while (length) {
        ssize_t written = write(descriptor, data, length);
        if (written <= 0) return;
        data += written;
        length -= static_cast<size_t>(written);
    }
}

inline void serve(Index& index, int listener, int max_requests = 0) {
    for (int served = 0; max_requests == 0 || served < max_requests; served++) {
        int client = accept(listener, nullptr, nullptr);
        if (client < 0) continue;
        char request[8192];
        ssize_t n = read(client, request, sizeof request - 1);
        if (n < 0) n = 0;
        request[n] = 0;
        Vec<char> query, body, response;
        const char* status = "200 OK";
        if (strncmp(request, "GET /", 5) != 0) {
            status = "405 Method Not Allowed";
            append_text(body, "<!doctype html><meta charset=\"utf-8\">Метод не поддерживается");
        } else {
            const char* begin = request + 5;
            const char* end = begin;
            while (*end && *end != ' ' && *end != '\r' && *end != '\n') end++;
            const char* question = static_cast<const char*>(memchr(begin, '?', static_cast<size_t>(end - begin)));
            if (question) query_parameter(question + 1, static_cast<size_t>(end - question - 1), "q", query);
            render_page(index, query.data(), query.size(), body);
        }
        char header[256];
        snprintf(header, sizeof header,
                 "HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                 status, body.size());
        append_text(response, header);
        response.append(body.data(), body.size());
        send_bytes(client, response.data(), response.size());
        close(client);
    }
}

}  // namespace lab13
