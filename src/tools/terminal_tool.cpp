// Rasat Agent — terminal araci: JSON katmani.
// Agir is platform katmaninda (src/platform/proc_win32.*); burada yalniz arguman
// ayristirma, sanal cd yonlendirmesi ve sonuc JSON'u var. <windows.h> icermez.
// Istisna firlatmaz (tool_api.h sozlesmesi, K-11): govde try/catch ile sarilir,
// cJSON nesneleri RAII guard ile serbest birakilir.
#include "tools/terminal_tool.h"

#include <new>
#include <string>

#include "cJSON.h"
#include "core/json_guard.h"
#include "platform/proc_win32.h"

namespace rasat {
namespace {

#ifdef RASAT_TERMINAL_TEST
bool g_terminal_test_throw_after_print = false;
#endif

// cJSON* icin kucuk RAII guard (erken donuslerde sizinti olmaz).
struct JsonGuard {
    cJSON *p;
    explicit JsonGuard(cJSON *v) : p(v) {}
    ~JsonGuard() {
        if (p != NULL)
            cJSON_Delete(p);
        p = NULL;
    }
    JsonGuard(const JsonGuard &) = delete;
    JsonGuard &operator=(const JsonGuard &) = delete;
};

struct CjsonStrGuard {
    char *p;
    explicit CjsonStrGuard(char *v) : p(v) {}
    ~CjsonStrGuard() {
        if (p != NULL)
            cJSON_free(p);
        p = NULL;
    }
    CjsonStrGuard(const CjsonStrGuard &) = delete;
    CjsonStrGuard &operator=(const CjsonStrGuard &) = delete;
};

std::string print_and_free(cJSON *root) {
    if (root == NULL)
        return std::string("{\"ok\":false}");
    JsonGuard root_guard(root);  // std::string ayrirsa bile root serbest (NO-04).
    char *s = cJSON_PrintUnformatted(root);
    CjsonStrGuard str_guard(s);
#ifdef RASAT_TERMINAL_TEST
    if (g_terminal_test_throw_after_print) {
        g_terminal_test_throw_after_print = false;
        throw std::bad_alloc();
    }
#endif
    return std::string(s != NULL ? s : "{\"ok\":false}");
}

bool is_valid_utf8(const std::string &s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        size_t need;
        if (c >= 0xC2 && c <= 0xDF)
            need = 2;
        else if (c >= 0xE0 && c <= 0xEF)
            need = 3;
        else if (c >= 0xF0 && c <= 0xF4)
            need = 4;
        else
            return false;
        if (i + need > s.size())
            return false;
        for (size_t k = 1; k < need; ++k)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80)
                return false;
        unsigned char second = (unsigned char)s[i + 1];
        if ((c == 0xE0 && second < 0xA0) || (c == 0xED && second > 0x9F) ||
            (c == 0xF0 && second < 0x90) || (c == 0xF4 && second > 0x8F))
            return false;
        i += need;
    }
    return true;
}

std::string ensure_valid_utf8(const std::string &s) {
    if (is_valid_utf8(s))
        return s;
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\0')
            out.push_back(' ');
        else if (c < 0x80)
            out.push_back((char)c);
        else
            out.push_back('?');
    }
    return out;
}

std::string error_json(const std::string &msg) {
    cJSON *root = cJSON_CreateObject();
    if (root == NULL)
        return std::string("{\"ok\":false,\"error\":\"bellek yetersiz\"}");
    std::string safe = ensure_valid_utf8(msg);
    cJSON_AddBoolToObject(root, "ok", 0);
    cJSON_AddStringToObject(root, "error", safe.c_str());
    return print_and_free(root);
}

bool is_blank(const std::string &s) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n')
            return false;
    }
    return true;
}

// OK yanitini kurar; pr alanlarini JSON'a yazar.
std::string ok_json(const ProcResult &pr, const std::string &new_cwd, bool virtual_cd) {
    cJSON *out = cJSON_CreateObject();
    if (out == NULL)
        return std::string("{\"ok\":false,\"error\":\"bellek yetersiz\"}");
    cJSON_AddBoolToObject(out, "ok", 1);
    if (virtual_cd) {
        cJSON_AddNumberToObject(out, "exit_code", 0);
        cJSON_AddStringToObject(out, "output", "");
        cJSON_AddBoolToObject(out, "truncated", 0);
        cJSON_AddBoolToObject(out, "timed_out", 0);
        cJSON_AddBoolToObject(out, "cancelled", 0);
        cJSON_AddNumberToObject(out, "duration_ms", 0);
        cJSON_AddStringToObject(out, "new_cwd", new_cwd.c_str());
        return print_and_free(out);
    }
    cJSON_AddNumberToObject(out, "exit_code", pr.exit_code);
    cJSON_AddStringToObject(out, "output", pr.output.c_str());
    cJSON_AddBoolToObject(out, "truncated", pr.truncated ? 1 : 0);
    cJSON_AddBoolToObject(out, "timed_out", pr.timed_out ? 1 : 0);
    cJSON_AddBoolToObject(out, "cancelled", pr.cancelled ? 1 : 0);
    cJSON_AddNumberToObject(out, "duration_ms", (double)pr.duration_ms);
    if (!pr.warning.empty())
        cJSON_AddStringToObject(out, "warning", pr.warning.c_str());
    return print_and_free(out);
}

std::string terminal_impl(const std::string &args_json, const ToolContext &ctx) {
    // R7-K02: NUL / gecersiz u-kacisi komutu sessizce kirpardi (file_tools ile ayni).
    if (rasat::json_has_nul_escape(args_json))
        return error_json("argumanlarda NUL ya da gecersiz u-kacisi var; reddedildi");
    const char *end = NULL;
    cJSON *parsed = cJSON_ParseWithLengthOpts(args_json.c_str(), args_json.size() + 1, &end, 1);
    if (parsed == NULL)
        return error_json("argumanlar gecerli JSON degil");
    JsonGuard root(parsed);

    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(root.p, "command");
    if (!cJSON_IsString(jc) || jc->valuestring == NULL)
        return error_json("'command' alani zorunlu (string)");
    std::string command = jc->valuestring;

    unsigned timeout_ms = ctx.timeout_ms;
    const cJSON *jt = cJSON_GetObjectItemCaseSensitive(root.p, "timeout_ms");
    if (cJSON_IsNumber(jt)) {
        double v = jt->valuedouble;
        // O-02: 0 < v < 1 sessizce 0'a yuvarlanip zaman asimini KAPATMAZ.
        // v <= 0 gecersiz sayilir; ctx.timeout_ms (varsayilan) kullanilir.
        if (v > 0) {
            if (v < 1.0)
                v = 1.0;
            if (v > 3600000.0)
                v = 3600000.0;  // ust sinir 1 saat
            timeout_ms = (unsigned)v;
        }
    }

    if (is_blank(command))
        return error_json("komut bos");

    // Sanal CWD: yalniz tek basina cd / cd /d / chdir / cd.. / cd\ / X: ise
    // surec acilmaz. Bilesik komutlar (`cd x && dir`) normal surec olarak kosar.
    std::string new_cwd;
    std::string cd_err;
    CdResolve cd = proc_resolve_cwd_command(command, ctx.cwd_utf8, new_cwd, cd_err);
    if (cd == CD_INVALID)
        return error_json(cd_err);
    if (cd == CD_OK)
        return ok_json(ProcResult(), new_cwd, true);

    ProcResult pr = proc_run(command, ctx.cwd_utf8, timeout_ms, ctx.cancel_flag,
                             ctx.max_output_bytes);
    if (!pr.started) {
        // K-11: istisna yerine sozlesmeye uygun hata.
        return error_json(pr.error.empty() ? std::string("surec baslatilamadi") : pr.error);
    }
    return ok_json(pr, std::string(), false);
}

} // namespace

#ifdef RASAT_TERMINAL_TEST
void terminal_test_throw_after_print_once() { g_terminal_test_throw_after_print = true; }
#endif

std::string tool_terminal(const std::string &args_json, const ToolContext &ctx) {
    try {
        return terminal_impl(args_json, ctx);
    } catch (...) {
        // 12 bayt: SSO icinde kalir, OOM'da ikinci heap ayirma yapilmaz.
        return std::string("{\"ok\":false}");
    }
}

} // namespace rasat
