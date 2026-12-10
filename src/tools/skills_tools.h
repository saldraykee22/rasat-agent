#ifndef RASAT_TOOLS_SKILLS_TOOLS_H
#define RASAT_TOOLS_SKILLS_TOOLS_H

// Rasat Agent — beceri araclari (skills_list, skill_view), Hermes uyumlu ve
// SALT-OKUMA. Beceri koku: <RASAT_HOME>\skills\<kategori?>\<ad>\SKILL.md.
// Sozlesme: src/tools/tool_api.h (JSON arguman -> JSON sonuc, istisna yok).
//
// Bu katman disk erisimini yapar (src/platform/fs_win32.*); ayristirma ve dizin
// metni platformdan bagimsiz src/core/skills.cpp'dedir.

#include <string>

#include "tools/tool_api.h"

namespace rasat {

// Beceri koku icin RASAT_HOME (UTF-8, orn. exe klasoru). Bos ya da ayarlanmamis
// home ile araclar fail-closed hata doner; varsayilan bir ev dizini TAHMIN EDILMEZ.
void skills_set_home(const std::string &home_utf8);

// Etkin beceri koku (UTF-8, "<home>\\skills"); home ayarlanmadiysa bos.
std::string skills_root_dir();

// {"category"?: string} -> {"ok":true,"skills":[{"name","description","category",
// "path","note"?}...],"count","categories":[...],"dir","truncated"}
std::string skills_list_tool(const std::string &args_json, const ToolContext &ctx);

// {"name": string, "file_path"?: string} -> {"ok":true,"name","description"?,
// "category"?,"path"?,"content","bytes","truncated","linked_files"?,"note"?}
// file_path verilirse beceri klasoru ICINDEKI bagli dosya doner.
std::string skill_view_tool(const std::string &args_json, const ToolContext &ctx);

// Sistem istemi icin kisa beceri dizini: tarama + core/skills.h skills_index_text.
// home ayarlanmamissa ya da beceri yoksa bos dize (isteme bos blok konmaz).
std::string skills_prompt_index(size_t max_bytes);

} // namespace rasat

#endif
