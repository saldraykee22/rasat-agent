// Rasat Agent — kullaniciya donuk metinlerin dili (cift dilli arayuz, v1-i18n).
// Tasarim sozlesmesi: dil acilista bir kez cozulur (bkz. resolve_language_priority
// ve app_common::detect_and_apply_language); GUI ayarlarindan degisirse set_lang
// ile aninda guncellenir (yeniden cizim yeterli). Durum namespace duzeyi duz
// degiskendir (fonksiyon ici static YOK — CLAUDE.md kurali). Platform bagimsiz:
// <windows.h> icermez.
#ifndef RASAT_CORE_I18N_H
#define RASAT_CORE_I18N_H

#include <string>

namespace rasat {

enum class Lang { En, Tr };

// Secili dili yazar/okur. Varsayilan Tr'dir (mevcut testlerin ve Turkce
// kullanicin davranisi degismesin diye; gercek acilista detect_and_apply_language
// dili bir kez cozer ve uygular).
void set_lang(Lang lang);
Lang current_lang();

// Metin yardimcisi: secili dile gore en/tr dizgesini dondurur.
// Ornek: outln(L("unknown command", "bilinmeyen komut"));
const char *L(const char *en, const char *tr);

// Kanonik kod: "en" / "tr".
const char *lang_code(Lang lang);

// Dil degerini cozer (bosluk kirpilir, buyuk/kucuk harf duyarsiz):
// "en"/"english" -> En; "tr"/"turkish"/"turkce"/"turkçe" -> Tr.
// Bos ya da taninmayan degerde false doner (out degismez).
bool parse_lang_value(const std::string &value, Lang &out);

// Oncelik zinciri (saf islev, test edilebilir):
//   cli (--lang) > env_value (RASAT_LANG ortami) > dotenv_value (.env RASAT_LANG)
//   > config_value (config.yaml language) > os_lang (Windows arayuz dili).
// Bos deger kaynak atlanir; GECERSIZ deger atlanir ve ilk gecersiz kaynağın adi
// ("--lang" / "RASAT_LANG" / ".env" / "config.yaml") invalid_source_out'a yazilir
// (NULL olabilir). Sonucta gecerli hicbir kaynak yoksa os_lang doner.
Lang resolve_language_priority(const std::string &cli, const std::string &env_value,
                               const std::string &dotenv_value, const std::string &config_value,
                               Lang os_lang, std::string *invalid_source_out);

// Windows LCID'sinden dil: birincil dil LANG_TURKISH (0x1F) ise Tr, degilse En.
Lang lang_from_windows_lcid(unsigned long lcid);

} // namespace rasat

#endif
