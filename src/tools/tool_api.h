// Rasat Agent — araç katmanı ortak sözleşmesi (v0.0.2).
// Her araç: JSON argüman (UTF-8) alır, JSON sonuç (UTF-8) döndürür. İstisna fırlatmaz.
// Sonuç biçimi: {"ok":true, ...alanlar} veya {"ok":false,"error":"<insan okunur hata>"}.
// Bu başlık platformdan bağımsızdır; <windows.h> içermez.
#pragma once
#include <string>

namespace rasat {

struct ToolContext {
    std::string cwd_utf8;                 // çalışma klasörü (mutlak, UTF-8). Boşsa süreç CWD'si.
    volatile long* cancel_flag = nullptr; // != 0 olunca araç en kısa sürede durur.
    unsigned timeout_ms = 120000;         // terminal için varsayılan 120 sn.
    unsigned max_output_bytes = 32768;    // araç çıktısı üst sınırı (head+tail kesme).
};

}  // namespace rasat
