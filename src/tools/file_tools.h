#ifndef RASAT_TOOLS_FILE_TOOLS_H
#define RASAT_TOOLS_FILE_TOOLS_H

// Rasat Agent — dosya araclari (read_file, write_file, list_dir).
// Sozlesme: src/tools/tool_api.h. Tum yollar UTF-8, sonuc JSON UTF-8.

#include <string>

#include "tools/tool_api.h"

namespace rasat {

std::string tool_read_file(const std::string &args_json, const ToolContext &ctx);
std::string tool_write_file(const std::string &args_json, const ToolContext &ctx);
std::string tool_list_dir(const std::string &args_json, const ToolContext &ctx);

// Yeni oturum/sohbet baslarken once-oku kaydini sifirlar (fail-closed: sifir
// kayitla yazma reddedilir, once read_file gerekir).
void tool_files_reset_session();

} // namespace rasat

#endif
