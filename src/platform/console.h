#ifndef RASAT_PLATFORM_CONSOLE_H
#define RASAT_PLATFORM_CONSOLE_H

#include <string>

namespace rasat {

// Konsol ise UTF-8 -> UTF-16 cevirip WriteConsoleW ile yazar; yonlendirilmisse ham UTF-8 bayt yazar.
void console_write(const std::string &utf8);

// Akis yazimi (ileride SSE): eksik UTF-8 baytlari sonraki parca gelene kadar
// tamponda tutulur; yalniz tam karakterler yazilir. Parcalar arasi cagrilir.
void console_write_stream(const std::string &utf8_chunk);

// Akis sonu: tamponda kalan yarim/bozuk baytlari (yedek karakterlerle) yazar.
void console_write_flush();

bool console_is_tty();

// stdin'den bir satir okur (UTF-8). stdin konsolsa ReadConsoleW (Turkce
// karakterler icin), yonlendirilmisse (boru/dosya) ham baytlar UTF-8 sayilir ve
// ReadFile ile okunur. Sondaki CR/LF kirpilir. EOF'ta false doner (satir
// degismez). Ust sinir 64 KiB'dir; asan kisim satir sonuna kadar atilir.
bool console_read_line(std::string &line);

} // namespace rasat

#endif
