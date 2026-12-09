// Минимальный HTTP-сервис для демонстрации цитатного поиска.
#pragma once

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include "phrase_search.h"

namespace lab {

inline void append_text(Vec<char>& output, const char* text) {
    output.append(text, strlen(text));
}

inline void html_escape(const char* text, size_t length, Vec<char>& output) {
    for (size_t i = 0; i < length; i++) {
        switch (text[i]) {
            case '&': append_text(output, "&amp;"); break;
            case '<': append_text(output, "&lt;"); break;
            case '>': append_text(output, "&gt;"); break;
            case '"': append_text(output, "&quot;"); break;
            case '\'': append_text(output, "&#39;"); break;
            default: output.push(text[i]); break;
        }
    }
}

inline int hex_value(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

inline void url_decode(const char* text, size_t length, Vec<char>& output) {
    for (size_t i = 0; i < length; i++) {
        if (text[i] == '+') output.push(' ');
        else if (text[i] == '%' && i + 2 < length) {
            int high = hex_value(text[i + 1]), low = hex_value(text[i + 2]);
            if (high >= 0 && low >= 0) {
                output.push(static_cast<char>((high << 4) | low));
                i += 2;
            } else output.push(text[i]);
        } else output.push(text[i]);
    }
}

inline bool query_parameter(const char* query, size_t length, const char* name, Vec<char>& value) {
    size_t name_length = strlen(name);
    for (size_t begin = 0; begin <= length;) {
        size_t end = begin;
        while (end < length && query[end] != '&') end++;
        const char* equal = static_cast<const char*>(memchr(query + begin, '=', end - begin));
        if (equal) {
            size_t key_length = static_cast<size_t>(equal - (query + begin));
            if (key_length == name_length && memcmp(query + begin, name, name_length) == 0) {
                url_decode(equal + 1, static_cast<size_t>((query + end) - equal - 1), value);
                return true;
            }
        }
        if (end == length) break;
        begin = end + 1;
    }
    return false;
}

inline void render_search_page(const PositionalIndexReader& index, const char* query, size_t query_length,
                               Vec<char>& html) {
    append_text(html,
        "<!doctype html><html lang=\"ru\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Цитатный поиск</title><style>"
        ":root{color-scheme:light;--blue:#1769aa;--pale:#eef6fc;--ink:#18212a}"
        "*{box-sizing:border-box}body{font-family:-apple-system,BlinkMacSystemFont,Segoe UI,sans-serif;"
        "max-width:980px;margin:42px auto;padding:0 24px;color:var(--ink);line-height:1.5}"
        "h1{color:var(--blue);margin-bottom:8px}form{display:flex;gap:10px;margin:24px 0}"
        "input{flex:1;font-size:17px;padding:12px;border:1px solid #a8bdcc;border-radius:8px}"
        "button{background:var(--blue);color:white;border:0;border-radius:8px;padding:0 22px;font-size:16px}"
        ".hint,.stats{color:#536778}.error{background:#fff1f0;border-left:4px solid #c62828;padding:12px}"
        "li{margin:13px 0;padding:12px 15px;background:var(--pale);border-radius:9px}"
        "a{color:#0d5b9c;font-weight:650;text-decoration:none}a:hover{text-decoration:underline}"
        ".meta{display:block;font-size:13px;color:#607484;margin-top:3px}"
        ".source{display:inline-block;margin-left:8px;padding:1px 7px;border-radius:10px;"
        "background:#dceaf5;color:#38566d;font-size:12px;font-weight:600}</style></head><body>"
        "<h1>Цитатный поиск по координатам</h1>"
        "<div class=\"hint\">Точная цитата: <code>&quot;информационный поиск&quot;</code>; "
        "допуск: <code>&quot;информационный поиск&quot;~2</code>; близость: "
        "<code>поиск NEAR/5 индекс</code>.</div><form method=\"get\" action=\"/\">"
        "<input name=\"q\" autofocus placeholder=\"Введите цитату или координатный запрос\" value=\"");
    html_escape(query, query_length, html);
    append_text(html, "\"><button type=\"submit\">Найти</button></form>");

    if (query_length) {
        Vec<SearchMatch> matches;
        QueryError error;
        SearchStats stats;
        double started = now_seconds();
        bool ok = phrase_search(index, query, query_length, matches, error, stats);
        double milliseconds = (now_seconds() - started) * 1000.0;
        char buffer[512];
        if (!ok) {
            snprintf(buffer, sizeof buffer, "<p class=\"error\"><b>Ошибка в позиции %zu:</b> ",
                     error.position + 1);
            append_text(html, buffer);
            html_escape(error.message, strlen(error.message), html);
            append_text(html, "</p>");
        } else {
            snprintf(buffer, sizeof buffer,
                     "<p><b>Найдено: %zu</b></p><p class=\"stats\">%.3f мс; кандидатов: %llu; "
                     "прочитано списков: %llu</p><ol>", matches.size(), milliseconds,
                     static_cast<unsigned long long>(stats.candidate_docs),
                     static_cast<unsigned long long>(stats.lists_read));
            append_text(html, buffer);
            char title[2048], url[4096], source[128];
            size_t shown = matches.size() < 100 ? matches.size() : 100;
            for (size_t i = 0; i < shown; i++) {
                size_t title_length = index.title(matches[i].doc, title, sizeof title);
                size_t url_length = index.url(matches[i].doc, url, sizeof url);
                size_t source_length = index.source(matches[i].doc, source, sizeof source);
                append_text(html, "<li><a target=\"_blank\" rel=\"noopener noreferrer\" href=\"");
                html_escape(url, url_length, html);
                append_text(html, "\">");
                html_escape(title, title_length, html);
                append_text(html, "</a><span class=\"source\">");
                html_escape(source, source_length, html);
                append_text(html, "</span>");
                snprintf(buffer, sizeof buffer,
                         "<span class=\"meta\">docID %u; первое вхождение с позиции %u; "
                         "окно %u; вхождений %u; score %.5f</span></li>",
                         matches[i].doc, matches[i].first_position, matches[i].span + 1,
                         matches[i].occurrences, matches[i].score);
                append_text(html, buffer);
            }
            append_text(html, "</ol>");
            if (shown < matches.size()) append_text(html, "<p class=\"stats\">Показаны первые 100 результатов.</p>");
        }
    }
    append_text(html, "</body></html>");
}

inline int listen_http(const char* host, int port, int* actual_port) {
    int descriptor = socket(AF_INET, SOCK_STREAM, 0);
    if (descriptor < 0) return -1;
    int enabled = 1;
    setsockopt(descriptor, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof enabled);
    sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1 ||
        bind(descriptor, reinterpret_cast<sockaddr*>(&address), sizeof address) < 0 ||
        listen(descriptor, 16) < 0) {
        close(descriptor);
        return -1;
    }
    socklen_t size = sizeof address;
    getsockname(descriptor, reinterpret_cast<sockaddr*>(&address), &size);
    if (actual_port) *actual_port = ntohs(address.sin_port);
    return descriptor;
}

inline void socket_write_all(int descriptor, const char* data, size_t size) {
    while (size) {
        ssize_t count = write(descriptor, data, size);
        if (count <= 0) return;
        data += count;
        size -= static_cast<size_t>(count);
    }
}

inline void serve_search(int listen_descriptor, const PositionalIndexReader& index, int max_requests) {
    for (int served = 0; max_requests == 0 || served < max_requests; served++) {
        int client = accept(listen_descriptor, nullptr, nullptr);
        if (client < 0) continue;
        char request[16384];
        size_t used = 0;
        while (used < sizeof request - 1) {
            ssize_t count = read(client, request + used, sizeof request - 1 - used);
            if (count <= 0) break;
            used += static_cast<size_t>(count);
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
            size_t path_length = static_cast<size_t>((question ? question : end) - path);
            if (path_length != 1 || path[0] != '/') {
                status = "404 Not Found";
                append_text(body, "<!doctype html><meta charset=\"utf-8\">Страница не найдена");
            } else {
                Vec<char> query;
                if (question) query_parameter(question + 1, static_cast<size_t>(end - question - 1), "q", query);
                render_search_page(index, query.data(), query.size(), body);
            }
        }
        char header[384];
        snprintf(header, sizeof header,
                 "HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\n"
                 "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
                 status, body.size());
        socket_write_all(client, header, strlen(header));
        socket_write_all(client, body.data(), body.size());
        close(client);
    }
}

}  // namespace lab
