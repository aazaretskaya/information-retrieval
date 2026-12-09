// Однопоточный HTTP-интерфейс поискового менеджера на POSIX-сокетах.
#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include "boolean_search.h"

namespace lab {

enum WebSearchMode { WEB_SYNONYMS, WEB_BASELINE };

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

inline bool parse_web_search_mode(const char* value, WebSearchMode& mode) {
    if (!strcmp(value, "synonyms")) { mode = WEB_SYNONYMS; return true; }
    if (!strcmp(value, "baseline")) { mode = WEB_BASELINE; return true; }
    return false;
}

inline const char* web_search_mode_name(WebSearchMode mode) {
    return mode == WEB_SYNONYMS ? "С синонимами" : "Без синонимов";
}

inline void render_search_page(const IndexReader& ix, const char* query, size_t query_len,
                               Vec<char>& html, const SynonymDictionary* synonyms = nullptr,
                               WebSearchMode mode = WEB_SYNONYMS) {
    append_text(html,
        "<!doctype html><html lang=\"ru\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Поисковый менеджер</title><style>"
        ":root{color-scheme:light;--ink:#172033;--muted:#68748a;--line:#dfe5ee;--paper:#fff;"
        "--page:#f4f7fb;--accent:#3157d5;--accent-dark:#2546b4;--accent-soft:#edf1ff;"
        "--success:#0d7a5f;--success-soft:#eaf8f3;--danger:#b4233c;--shadow:0 18px 45px rgba(31,45,76,.10)}"
        "*{box-sizing:border-box}body{margin:0;background:var(--page);color:var(--ink);"
        "font:16px/1.55 -apple-system,BlinkMacSystemFont,\"Segoe UI\",sans-serif}"
        ".page{width:min(1040px,calc(100% - 32px));margin:0 auto;padding:54px 0 72px}"
        ".hero{margin-bottom:24px}.eyebrow{margin-bottom:8px;color:var(--accent);font-size:13px;"
        "font-weight:750;letter-spacing:.09em;text-transform:uppercase}h1{margin:0;font-size:clamp(34px,6vw,54px);"
        "line-height:1.08;letter-spacing:-.045em}.lead{max-width:730px;margin:13px 0 0;color:var(--muted);font-size:18px}"
        ".search-card{padding:22px;background:var(--paper);border:1px solid rgba(207,216,230,.9);"
        "border-radius:22px;box-shadow:var(--shadow)}.search-row{display:flex;gap:10px}"
        ".query{min-width:0;flex:1;height:52px;padding:0 17px;border:1px solid #cfd8e6;border-radius:13px;"
        "background:#fbfcfe;color:var(--ink);font:inherit;outline:none;transition:.18s}"
        ".query:focus{border-color:var(--accent);background:#fff;box-shadow:0 0 0 4px rgba(49,87,213,.12)}"
        ".query::placeholder{color:#98a2b3}.submit{height:52px;padding:0 24px;border:0;border-radius:13px;"
        "background:var(--accent);color:white;font:700 16px/1 -apple-system,BlinkMacSystemFont,\"Segoe UI\",sans-serif;"
        "cursor:pointer;transition:.18s}.submit:hover{background:var(--accent-dark);transform:translateY(-1px)}"
        ".search-options{display:flex;align-items:center;justify-content:space-between;gap:18px;margin-top:16px}"
        ".mode-switch{display:flex;padding:4px;background:#eef2f7;border-radius:12px}"
        ".mode-switch input{position:absolute;opacity:0;pointer-events:none}.mode-switch span{display:block;"
        "padding:7px 12px;border-radius:9px;color:#617087;font-size:14px;font-weight:700;cursor:pointer}"
        ".mode-switch input:checked+span{background:white;color:var(--accent);box-shadow:0 2px 8px rgba(34,48,77,.12)}"
        ".syntax{margin:0;color:var(--muted);font-size:13px}.syntax b{color:#49566b}"
        ".index-info{margin:14px 2px 0;padding-top:13px;border-top:1px solid var(--line);color:var(--muted);font-size:13px}"
        ".error{margin-top:22px;padding:15px 17px;border:1px solid #f1b7c1;border-radius:13px;"
        "background:#fff4f6;color:var(--danger)}.expansion{margin-top:22px;padding:14px 16px;border:1px solid #cfd9fb;"
        "border-radius:14px;background:var(--accent-soft);color:#29458f}.expansion-label{font-weight:800}"
        ".summary{display:flex;align-items:end;justify-content:space-between;gap:20px;margin:32px 0 16px}"
        ".summary-label{color:var(--muted);font-size:13px;font-weight:700;letter-spacing:.06em;text-transform:uppercase}"
        "h2{margin:3px 0 0;font-size:28px;letter-spacing:-.025em}.stats{display:grid;"
        "grid-template-columns:repeat(4,minmax(112px,1fr));gap:9px}.stat{min-width:112px;padding:11px 13px;"
        "border:1px solid var(--line);border-radius:13px;background:rgba(255,255,255,.72)}"
        ".stat.active{border-color:#bbc9f5;background:#f7f9ff}.stat-value{display:block;font-size:18px;"
        "font-weight:800;white-space:nowrap}.stat-label{display:block;margin-top:1px;color:var(--muted);"
        "font-size:11px;font-weight:650;text-transform:uppercase;letter-spacing:.04em}"
        ".delta{margin:-4px 0 16px;color:var(--muted);font-size:14px}.delta strong{color:var(--success)}"
        ".results{overflow:hidden;border:1px solid var(--line);border-radius:18px;background:var(--paper)}"
        ".result{padding:18px 20px;border-bottom:1px solid var(--line)}.result:last-child{border-bottom:0}"
        ".result-title{color:#203f9e;font-size:17px;font-weight:720;text-decoration:none}"
        ".result-title:hover{text-decoration:underline}.result-meta{display:flex;align-items:center;gap:9px;margin-top:7px}"
        ".source{display:inline-flex;align-items:center;padding:3px 9px;border-radius:999px;background:var(--accent-soft);"
        "color:var(--accent);font-size:12px;font-weight:750}.doc-id{color:#8a95a7;"
        "font:12px ui-monospace,SFMono-Regular,Menlo,monospace}.more{margin:14px 2px 0;color:var(--muted);font-size:13px}"
        "@media(max-width:780px){.page{padding-top:32px}.search-options,.summary{align-items:stretch;flex-direction:column}"
        ".stats{grid-template-columns:repeat(2,1fr);width:100%}.search-row{flex-direction:column}.submit{width:100%}"
        ".syntax{line-height:1.45}.hero{margin-bottom:18px}.mode-switch{width:100%}.mode-switch label{flex:1;text-align:center}}"
        "</style></head><body><main class=\"page\">"
        "<header class=\"hero\"><div class=\"eyebrow\">Лабораторная работа № 9</div>"
        "<h1>Поисковый менеджер</h1>"
        "<p class=\"lead\">Сравнение обычного булева поиска и расширения запроса синонимами.</p></header>"
        "<section class=\"search-card\"><form method=\"get\" action=\"/\">"
        "<div class=\"search-row\"><input class=\"query\" name=\"q\" autofocus value=\"");
    html_escape(query, query_len, html);
    append_text(html, "\" placeholder=\"Например: врач AND медицина\">"
                      "<button class=\"submit\" type=\"submit\">Найти</button></div>"
                      "<div class=\"search-options\"><div class=\"mode-switch\" role=\"group\" "
                      "aria-label=\"Режим поиска\"><label><input type=\"radio\" name=\"mode\" "
                      "value=\"synonyms\"");
    if (mode == WEB_SYNONYMS) append_text(html, " checked");
    append_text(html, "><span>С синонимами</span></label><label><input type=\"radio\" name=\"mode\" "
                      "value=\"baseline\"");
    if (mode == WEB_BASELINE) append_text(html, " checked");
    append_text(html, "><span>Без синонимов</span></label></div>"
                      "<p class=\"syntax\"><b>AND</b>, <b>OR</b>, <b>NOT</b>, скобки; пробел означает AND</p>"
                      "</div>");

    char buf[1024];
    snprintf(buf, sizeof buf,
             "<div class=\"index-info\">Индекс: %llu документов, %llu термов · стемминг: %s · "
             "словарь: %zu групп, %zu термов</div></form></section>",
             static_cast<unsigned long long>(ix.ndocs()), static_cast<unsigned long long>(ix.nterms()),
             ix.stemmed() ? "да" : "нет", synonyms ? synonyms->group_count() : 0,
             synonyms ? synonyms->term_count() : 0);
    append_text(html, buf);

    if (query_len) {
        Vec<uint32_t> baseline_docs, synonym_docs;
        Vec<char> expansion;
        QueryError baseline_error, synonym_error;
        QueryStats baseline_stats, synonym_stats;

        double started = now_seconds();
        bool baseline_ok = boolean_search(ix, query, query_len, baseline_docs,
                                          baseline_error, baseline_stats, nullptr);
        double baseline_ms = (now_seconds() - started) * 1000.0;
        started = now_seconds();
        bool synonym_ok = boolean_search(ix, query, query_len, synonym_docs,
                                         synonym_error, synonym_stats, synonyms, &expansion);
        double synonym_ms = (now_seconds() - started) * 1000.0;

        bool ok = mode == WEB_SYNONYMS ? synonym_ok : baseline_ok;
        const QueryError& error = mode == WEB_SYNONYMS ? synonym_error : baseline_error;
        const QueryStats& stats = mode == WEB_SYNONYMS ? synonym_stats : baseline_stats;
        const Vec<uint32_t>& docs = mode == WEB_SYNONYMS ? synonym_docs : baseline_docs;
        double elapsed_ms = mode == WEB_SYNONYMS ? synonym_ms : baseline_ms;

        if (!ok) {
            snprintf(buf, sizeof buf, "<div class=\"error\"><b>Ошибка в позиции %zu:</b> ", error.position + 1);
            append_text(html, buf);
            html_escape(error.message, strlen(error.message), html);
            append_text(html, "</div>");
        } else {
            if (mode == WEB_SYNONYMS && !expansion.empty()) {
                append_text(html, "<div class=\"expansion\"><span class=\"expansion-label\">Расширение:</span> ");
                html_escape(expansion.data(), expansion.size(), html);
                snprintf(buf, sizeof buf, " · добавлено синонимов: %llu</div>",
                         static_cast<unsigned long long>(synonym_stats.synonyms_added));
                append_text(html, buf);
            }

            long long difference = static_cast<long long>(synonym_docs.size()) -
                                   static_cast<long long>(baseline_docs.size());
            snprintf(buf, sizeof buf,
                     "<section class=\"summary\"><div><div class=\"summary-label\">Результат запроса</div>"
                     "<h2>Найдено: %zu</h2></div><div class=\"stats\">"
                     "<div class=\"stat active\"><span class=\"stat-value\">%s</span>"
                     "<span class=\"stat-label\">выбранный режим</span></div>"
                     "<div class=\"stat\"><span class=\"stat-value\">%.3f мс</span>"
                     "<span class=\"stat-label\">время режима</span></div>"
                     "<div class=\"stat\"><span class=\"stat-value\">%zu</span>"
                     "<span class=\"stat-label\">без синонимов</span></div>"
                     "<div class=\"stat\"><span class=\"stat-value\">%zu</span>"
                     "<span class=\"stat-label\">с синонимами</span></div>"
                     "</div></section><p class=\"delta\">Изменение размера выдачи после расширения: "
                     "<strong>%+lld</strong> документов · прочитано списков в выбранном режиме: %llu</p>"
                     "<section class=\"results\">",
                     docs.size(), web_search_mode_name(mode), elapsed_ms,
                     baseline_docs.size(), synonym_docs.size(), difference,
                     static_cast<unsigned long long>(stats.lists_read));
            append_text(html, buf);

            char title[2048], url[4096], source[128];
            size_t show = docs.size() < 100 ? docs.size() : 100;
            for (size_t i = 0; i < show; i++) {
                size_t title_len = ix.title(docs[i], title, sizeof title);
                size_t url_len = ix.url(docs[i], url, sizeof url);
                size_t source_len = ix.source(docs[i], source, sizeof source);
                append_text(html, "<article class=\"result\">");
                if (url_len) {
                    append_text(html, "<a class=\"result-title\" target=\"_blank\" rel=\"noopener noreferrer\" href=\"");
                    html_escape(url, url_len, html);
                    append_text(html, "\">");
                } else append_text(html, "<span class=\"result-title\">");
                html_escape(title, title_len, html);
                append_text(html, url_len ? "</a>" : "</span>");
                append_text(html, "<div class=\"result-meta\"><span class=\"source\">");
                if (source_len == 6 && memcmp(source, "ruwiki", 6) == 0) append_text(html, "Wikipedia");
                else if (source_len == 5 && memcmp(source, "lenta", 5) == 0) append_text(html, "Lenta.ru");
                else html_escape(source, source_len, html);
                snprintf(buf, sizeof buf, "</span><span class=\"doc-id\">docID %u</span></div></article>", docs[i]);
                append_text(html, buf);
            }
            append_text(html, "</section>");
            if (docs.size() > show) append_text(html, "<p class=\"more\">Показаны первые 100 документов.</p>");
        }
    }
    append_text(html, "</main></body></html>");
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
inline void serve_search(int listen_fd, const IndexReader& ix,
                         const SynonymDictionary* synonyms, WebSearchMode default_mode,
                         int max_requests) {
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
                Vec<char> query, mode_value;
                if (question) query_parameter(question + 1, static_cast<size_t>(end - question - 1), "q", query);
                if (question) query_parameter(question + 1, static_cast<size_t>(end - question - 1), "mode", mode_value);
                WebSearchMode mode = default_mode;
                if (!mode_value.empty()) {
                    mode_value.push(0);
                    if (!parse_web_search_mode(mode_value.data(), mode)) mode = default_mode;
                }
                render_search_page(ix, query.data(), query.size(), body, synonyms, mode);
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
