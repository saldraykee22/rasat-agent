// Rasat Agent — Win32 GUI sözleşmesi (v0.0.3). Sabit sözleşme; imzaları
// değiştirmek proje kararıdır.
//
// Kurallar (CLAUDE.md'ye ek): yalnız W (Unicode) API; comctl32 v6 manifest YOK
// (Windows Klasik görünüm); std::thread/mutex/condition_variable/call_once YOK
// (CreateThread + CRITICAL_SECTION + event); fonksiyon içi önemsiz `static` YOK;
// arayüz metni UTF-8 kaynak -> wide_from_utf8; sunucu/araç kaynaklı her metin
// ekrana basılmadan sanitize_output'tan geçer. API anahtarı hiçbir pencerede,
// logda ya da hata metninde gösterilmez.
#ifndef RASAT_GUI_GUI_H
#define RASAT_GUI_GUI_H

#include <windows.h>

#include "app/app_common.h"

namespace rasat {

// Ana pencere: Hermes Desktop yerlesimi, Windows Klasik gorunum, Teal / Klasik gri
// tema, kenar cubugu, ozel cizim transcript, satir ici 3 dugmeli onay karti,
// durum cubugu, model secici, YOLO kutusu, calisma klasoru secici.
// API anahtari yoksa once run_setup_dialog acilir; vazgecilirse 0 ile cikar.
// (src/gui/main_window.cpp)
int run_gui();

// preview_mode=true (--onizleme): aga cikmadan, anahtar istemeden ornek icerikle acar.
int run_gui_ex(bool preview_mode);

// Kurulum penceresi (modal; parent NULL olabilir). Sağlayıcı (OpenCode Go /
// OpenAI-uyumlu), base URL, model, API anahtarı (parola alanı; kayıtlı anahtar
// asla gösterilmez, boş bırakılırsa korunur), "Bağlantıyı Test Et" (arka plan
// iş parçacığında check_connection) ve Kaydet / Vazgeç. Kaydedilirse değerler
// initial.home\.env dosyasına write_env_values ile yazılmıştır ve true döner.
// (src/gui/setup_dialog.cpp)
bool run_setup_dialog(HWND parent, const Target &initial);

} // namespace rasat

#endif
