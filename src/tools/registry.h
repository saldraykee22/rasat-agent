// Rasat Agent — yerleşik araç kaydı (v0.0.2). Sabit sözleşme.
#ifndef RASAT_TOOLS_REGISTRY_H
#define RASAT_TOOLS_REGISTRY_H

#include <string>
#include <vector>

#include "tools/tool_api.h"

namespace rasat {

typedef std::string (*ToolFn)(const std::string &args_json, const ToolContext &ctx);

enum class ToolRisk { ReadOnly, Write, Exec };

struct ToolSpec {
    const char *name;        // "terminal", "read_file", "write_file", "list_dir"
    const char *description; // modele giden kısa açıklama (İngilizce)
    const char *parameters;  // JSON Schema nesnesi (metin)
    ToolRisk risk;
    ToolFn fn;
};

const std::vector<ToolSpec> &builtin_tools();
const ToolSpec *find_tool(const std::string &name);  // yoksa nullptr
std::string tools_json_array();                      // OpenAI "tools" alanı (JSON dizi metni)

} // namespace rasat

#endif
