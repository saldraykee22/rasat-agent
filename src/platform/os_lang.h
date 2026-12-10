// Rasat Agent — Windows arayuz dili (platform katmani; <windows.h> burada).
#ifndef RASAT_PLATFORM_OS_LANG_H
#define RASAT_PLATFORM_OS_LANG_H

#include "core/i18n.h"

namespace rasat {

// GetUserDefaultUILanguage (XP'de var) birincil diline gore: Turkce ise Tr,
// degilse En. LCID->Lang cevrim testi icin bkz. core/i18n.h::lang_from_windows_lcid.
Lang os_ui_lang();

} // namespace rasat

#endif
