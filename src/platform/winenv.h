#ifndef RASAT_PLATFORM_WINENV_H
#define RASAT_PLATFORM_WINENV_H

#include <cstdio>
#include <string>
#include <vector>

namespace rasat {

// exe'nin bulundugu klasor (UTF-8). Surucu kokunde "C:\" gibi sonda ters bolu
// kalir; diger yollarda sonda ters bolu yoktur.
// Yol alinamazsa BOS string doner; cagiran taraf fail-closed davranmalidir.
std::string exe_dir();

// Komut satirini UTF-8 argumanlara cevirir (CommandLineToArgvW; XP'de ANSI codepage sorunu yok).
std::vector<std::string> command_line_args_utf8();

std::string utf8_from_wide(const std::wstring &w);
// UTF-8 -> UTF-16 (katı). Gecersiz UTF-8'de BOS doner (CP_ACP'ye sessiz dusus yok).
std::wstring wide_from_utf8(const std::string &u);

// >= 248 karakterlik tam yollara \\?\ (UNC'de \\?\UNC\) oneki ekler; oncesinde
// '/' -> '\' cevirir ve '.', '..', ardışık '\' bilesenlerini sozcuksel daraltir.
std::wstring long_path_w(const std::wstring &wp);

// Tam yolun ust klasorunu dondurur (sonda ters bolu YOK, surucu koku "C:\" olarak
// korunur). Belirsiz/gecersiz yolda (kok, goreli, UNC kok eksik) BOS doner.
std::wstring parent_dir_w(const std::wstring &path);

// UTF-8 yolu UTF-16'ya cevirip _wfopen kullanir (ANSI kod sayfasi sorunu yok).
// >= 248 karakterlik tam yollara \\?\ (UNC'de \\?\UNC\) oneki eklenir.
// Ceviri basarisizsa NULL doner (ANSI'ye sessiz dusus yok).
std::FILE *fopen_utf8(const std::string &path, const char *mode);

// UTF-8 yolun varligini GetFileAttributesW ile denetler (uzun yol oneki dahil).
bool path_exists(const std::string &path);

// 16 rastgele bayt -> 32 karakter kucuk hex. CryptGenRandom; olmazsa zaman tabanli yedek.
std::string random_hex32();

} // namespace rasat

#endif
