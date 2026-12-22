// Rasat Agent — GUI /resume komutu ve "/" oneri listesinin platformdan bagimsiz
// saf yardimcilari (v0.1.1). <windows.h> icermez; GUI ve birim testi ayni
// mantigi kullanir (tek kaynak).
#ifndef RASAT_GUI_RESUME_HELPERS_H
#define RASAT_GUI_RESUME_HELPERS_H

#include <string>
#include <vector>

#include "app/session_archive.h"
#include "app/slash.h"
#include "core/i18n.h"
#include "gui/composer_model.h"

namespace rasat {

// Oturum arsivi ozetlerini slash katmaninin bekledigi listeye cevirir
// (CLI hook'i ile ayni alanlar; bicimleme/sinir slash katmaninda).
inline std::vector<SlashSessionInfo> slash_session_infos_from_summaries(
    const std::vector<SessionSummary> &list) {
    std::vector<SlashSessionInfo> out;
    out.reserve(list.size());
    for (size_t i = 0; i < list.size(); ++i) {
        SlashSessionInfo info;
        info.id = list[i].id;
        info.title = list[i].title;
        info.modified_unix = list[i].modified_unix;
        info.message_count = list[i].message_count;
        out.push_back(info);
    }
    return out;
}

// Ajan turu surerken /resume (liste ve surdurme) reddedilir; kullaniciya
// gosterilecek nedeni dondurur. Bos sonuc: komut serbest.
inline std::string resume_block_reason(bool turn_running) {
    if (!turn_running)
        return std::string();
    return L("cannot resume a session while the agent is working \xE2\x80\x94 "
             "stop the turn first",
             "ajan \xC3\xA7" "al\xC4\xB1\xC5\x9F\xC4\xB1rken oturum s\xC3\xBCrd\xC3\xBCr\xC3\xBClemez \xE2\x80\x94 "
             "\xC3\xB6nce turu durdurun");
}

// GUI "/" oneri listesi: slash_commands() tablosundan (tek kaynak) uretilir.
// Arguman alan komutlarda tamamlamaya bosluk eklenir. /resume tabloda ilk 8
// icinde oldugundan "/" yazinca sikistirmaya takilmadan gorunur.
inline std::vector<SuggestionEntry> gui_suggestion_entries() {
    std::vector<SuggestionEntry> out;
    const std::vector<SlashCommandInfo> cmds = slash_commands();
    for (size_t i = 0; i < cmds.size(); ++i) {
        SuggestionEntry e;
        e.name = cmds[i].name;
        e.description = cmds[i].description;
        e.takes_arg = cmds[i].name == "/model" || cmds[i].name == "/provider" ||
                      cmds[i].name == "/effort" || cmds[i].name == "/cwd" ||
                      cmds[i].name == "/yolo" || cmds[i].name == "/resume" ||
                      cmds[i].name == "/devam";
        e.aliases = cmds[i].aliases;
        out.push_back(e);
    }
    return out;
}

}  // namespace rasat

#endif
