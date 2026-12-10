#include "console.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

#include "core/text.h"
#include "winenv.h"

namespace rasat {

namespace {

bool g_checked = false;
bool g_is_console = false;
HANDLE g_out = INVALID_HANDLE_VALUE;

// console_write_stream icin: yarim kalan UTF-8 dizisinin baytlari (test edilen
// core/text.h Utf8StreamBuffer; kopya mantik yok).
Utf8StreamBuffer g_stream;

void detect() {
    if (g_checked)
        return;
    g_checked = true;
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (g_out == INVALID_HANDLE_VALUE || g_out == NULL)
        return;
    DWORD mode = 0;
    if (GetConsoleMode(g_out, &mode))
        g_is_console = true;
}

void write_raw(const std::string &utf8) {
    if (utf8.empty())
        return;
    std::fwrite(utf8.data(), 1, utf8.size(), stdout);
    std::fflush(stdout);
}

// 8192 wchar_t'lik parcalarda yazar; parca sonunda UTF-16 vekil ciftini (high
// surrogate 0xD800..0xDBFF) bolmez.
void write_wide(const std::wstring &w) {
    size_t off = 0;
    while (off < w.size()) {
        size_t take = utf16_chunk_len(w, off, 8192); // vekil ciftini bolmez
        if (take == 0)
            break;
        DWORD written = 0;
        if (!WriteConsoleW(g_out, w.c_str() + off, (DWORD)take, &written, NULL))
            break;
        if (written == 0)
            break;
        off += written;
    }
}

// Metni yazar: konsolda UTF-16; yonlendirilmis cikista ham UTF-8. Genisletme
// basarisiz olursa ham bayt yazimiyla yedekler (cikti yutulmaz).
void write_text(const std::string &utf8) {
    detect();
    if (utf8.empty())
        return;
    if (!g_is_console) {
        write_raw(utf8);
        return;
    }
    std::wstring w = utf8_to_utf16(utf8);
    if (w.empty()) {
        write_raw(utf8);
        return;
    }
    write_wide(w);
}

} // namespace

bool console_is_tty() {
    detect();
    return g_is_console;
}

namespace {

const size_t kMaxLineBytes = 65536; // satir basina ust sinir (64 KiB)

// Borudan okunup henuz tuketilmemis baytlar (bir okuma birden cok satir getirebilir).
std::string g_in_buf;

void strip_eol(std::string &s) {
    while (!s.empty()) {
        char c = s[s.size() - 1];
        if (c != '\n' && c != '\r')
            break;
        s.erase(s.size() - 1);
    }
}

// Konsol girdisi: UTF-16 satir (Turkce karakterler bozulmasin).
bool read_console_line(std::string &line) {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (in == INVALID_HANDLE_VALUE || in == NULL)
        return false;
    std::wstring w;
    for (;;) {
        wchar_t buf[1024];
        DWORD got = 0;
        if (!ReadConsoleW(in, buf, (DWORD)(sizeof buf / sizeof buf[0]), &got, NULL))
            break; // okuma hatasi / Ctrl+Z: elimizde ne varsa dondurulur
        if (got == 0)
            break;
        w.append(buf, got);
        if (w.find(L'\n') != std::wstring::npos)
            break;
        // 64 KiB siniri (en kotu durumda karakter basina 3 bayt): kalan girdiyi
        // satir sonuna kadar tuket, satiri kirp.
        if (w.size() * 3 >= kMaxLineBytes) {
            for (;;) {
                wchar_t tmp[1024];
                DWORD g2 = 0;
                if (!ReadConsoleW(in, tmp, (DWORD)(sizeof tmp / sizeof tmp[0]), &g2, NULL) ||
                    g2 == 0)
                    break;
                if (std::wstring(tmp, g2).find(L'\n') != std::wstring::npos)
                    break;
            }
            break;
        }
    }
    if (w.empty())
        return false;
    std::string u = utf8_from_wide(w);
    if (u.size() > kMaxLineBytes)
        u = utf8_truncate(u, kMaxLineBytes); // cok baytli karakteri bolmez
    strip_eol(u);
    line.swap(u);
    return true;
}

// Yonlendirilmis girdi (boru/dosya): ham baytlar UTF-8 sayilir.
// Bir ReadFile cagrisi birden cok satir getirebilir; artan baytlar g_in_buf'ta
// tutulur (aksi halde borudan gelen "/yeni" gibi satirlar kaybolurdu).
bool read_pipe_line(std::string &line) {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (in == INVALID_HANDLE_VALUE || in == NULL)
        return false;
    for (;;) {
        size_t nl = g_in_buf.find('\n');
        if (nl != std::string::npos) {
            line.assign(g_in_buf, 0, nl);
            g_in_buf.erase(0, nl + 1);
            if (line.size() > kMaxLineBytes)
                line.resize(kMaxLineBytes);
            strip_eol(line);
            return true;
        }
        if (g_in_buf.size() > kMaxLineBytes) {
            // Asiri uzun satir: ilk 64 KiB alinir, kalan satir sonuna kadar atilir.
            line.assign(g_in_buf, 0, kMaxLineBytes);
            g_in_buf.clear();
            for (;;) {
                char tmp[1024];
                DWORD g2 = 0;
                if (!ReadFile(in, tmp, (DWORD)sizeof tmp, &g2, NULL) || g2 == 0)
                    break;
                const char *p = (const char *)std::memchr(tmp, '\n', (size_t)g2);
                if (p != 0) {
                    size_t used = (size_t)(p - tmp) + 1;
                    g_in_buf.assign(tmp + used, (size_t)g2 - used);
                    break;
                }
            }
            strip_eol(line);
            return true;
        }
        char buf[1024];
        DWORD got = 0;
        if (!ReadFile(in, buf, (DWORD)sizeof buf, &got, NULL) || got == 0)
            break; // EOF / bozuk boru
        g_in_buf.append(buf, (size_t)got);
    }
    if (g_in_buf.empty())
        return false; // EOF
    line.swap(g_in_buf); // son satir sonu yeni satirla bitmiyor
    g_in_buf.clear();
    if (line.size() > kMaxLineBytes)
        line.resize(kMaxLineBytes);
    strip_eol(line);
    return true;
}

} // namespace

bool console_read_line(std::string &line) {
    line.clear();
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (in == INVALID_HANDLE_VALUE || in == NULL)
        return false;
    DWORD mode = 0;
    if (GetConsoleMode(in, &mode))
        return read_console_line(line);
    return read_pipe_line(line);
}

void console_write(const std::string &utf8) { write_text(utf8); }

void console_write_stream(const std::string &utf8_chunk) {
    std::string ready = g_stream.feed(utf8_chunk);
    if (!ready.empty())
        write_text(ready);
}

void console_write_flush() {
    std::string rest = g_stream.flush();
    if (!rest.empty())
        write_text(rest);
}

} // namespace rasat
