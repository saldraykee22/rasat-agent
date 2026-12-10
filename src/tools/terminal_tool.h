// Rasat Agent — terminal araci (cmd.exe surec calistirma).
#ifndef RASAT_TOOLS_TERMINAL_TOOL_H
#define RASAT_TOOLS_TERMINAL_TOOL_H

#include <string>

#include "tools/tool_api.h"

namespace rasat {

// args: {"command":"<cmd satiri>", "timeout_ms"?:n}
// timeout_ms: 0 < v < 1 -> 1 ms'e yukseltilir; v <= 0 gecersiz sayilir ve
// ctx.timeout_ms (varsayilan) kullanilir; ust sinir 3600000 ms.
// Sonuc: {"ok":true,"exit_code":n,"output":"...","truncated":bool,"timed_out":bool,
//         "cancelled":bool,"duration_ms":n,"warning"?:"..."}  (sanal cd ise
//         "new_cwd":"..." ve duration_ms=0)
// Istisna firlatmaz; hata {"ok":false,"error":"..."} olarak doner.
std::string tool_terminal(const std::string &args_json, const ToolContext &ctx);

#ifdef RASAT_TERMINAL_TEST
// Bir sonraki cJSON_PrintUnformatted sonrasinda bad_alloc enjekte eder (test only).
void terminal_test_throw_after_print_once();
#endif

} // namespace rasat

#endif
