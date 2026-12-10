// Rasat Agent — Windows arayuz dili (bkz. os_lang.h).
#include "platform/os_lang.h"

#include <windows.h>

namespace rasat {

Lang os_ui_lang() {
    const LANGID lcid = GetUserDefaultUILanguage();
    return lang_from_windows_lcid(static_cast<unsigned long>(lcid));
}

} // namespace rasat
