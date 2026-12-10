// Rasat Agent — v0.1: tek ev klasoru kurali (--home > RASAT_HOME > exe yani).
//
// fs_resolve_home() oncelik sirasini ve fail-closed denetimleri dogrular; ardindan
// resolve_target() + oturum kurulumu ile memories/, sessions/, models_cache.json ve
// skills/ dosyalarinin SECILEN ev klasorunde olustugunu gosterir. Tum yazma islemi
// test ikilisinin yanindaki gecici klasorde kalir (kullanici profiline yazilmaz).
#include <windows.h>

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "app/app_common.h"
#include "core/agent_loop.h"
#include "core/config.h"
#include "core/model_list.h"
#include "core/text.h"
#include "platform/fs_win32.h"
#include "platform/net_tls.h"
#include "platform/winenv.h"
#include "tools/memory_tool.h"
#include "tools/skills_tools.h"

// Ag cagrisi yok: app_common yalnizca baglanti nesnesini/istegi kurar; testte
// gercek soket kullanilmaz (t_ca_pem ile ayni yaklasim).
namespace rasat {
NetResult https_request(const std::string &, int, const std::string &,
                        const std::vector<std::pair<std::string, std::string> > &,
                        const std::string &, const std::string &, unsigned long, unsigned long) {
    return NetResult();
}
NetResult net_request_stream(const std::string &, int, const std::string &,
                             const std::vector<std::pair<std::string, std::string> > &,
                             const std::string &, const std::string &, unsigned long, unsigned long,
                             const std::function<bool(const char *, size_t)> &, volatile long *,
                             bool) {
    return NetResult();
}
NetResult net_get(const std::string &, int, const std::string &,
                  const std::vector<std::pair<std::string, std::string> > &, const std::string &,
                  unsigned long, unsigned long, bool) {
    return NetResult();
}
} // namespace rasat

static int g_checks = 0;
static int g_fail = 0;

static void check_impl(bool ok, const char *what, int line) {
    ++g_checks;
    if (!ok) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n", line, what);
    }
}

static void check_str(const std::string &got, const std::string &want, const char *what, int line) {
    ++g_checks;
    if (got != want) {
        ++g_fail;
        std::printf("FAIL (satir %d): %s\n  beklenen: \"%s\"\n  gelen  : \"%s\"\n", line, what,
                    want.c_str(), got.c_str());
    }
}

#define CHECK(x) check_impl((x), #x, __LINE__)
#define CHECK_STR(got, want) check_str((got), (want), #got, __LINE__)

namespace {

using rasat::AgentConfig;
using rasat::AgentUi;
using rasat::ConfigOverrides;
using rasat::Target;

bool file_exists(const std::string &path) {
    const std::wstring w = rasat::wide_from_utf8(path);
    if (w.empty())
        return false;
    const DWORD attr = GetFileAttributesW(w.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool ensure_dir(const std::string &utf8) {
    const std::wstring w = rasat::wide_from_utf8(utf8);
    if (w.empty())
        return false;
    size_t start = 0;
    if (w.size() >= 2 && w[1] == L':')
        start = 2;
    for (size_t i = start; i <= w.size(); ++i) {
        if (i == w.size() || w[i] == L'\\' || w[i] == L'/') {
            if (i > start) {
                const std::wstring sub = w.substr(0, i);
                CreateDirectoryW(sub.c_str(), NULL);
            }
        }
    }
    const DWORD attr = GetFileAttributesW(w.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool write_text(const std::string &utf8, const std::string &text) {
    const std::wstring w = rasat::wide_from_utf8(utf8);
    if (w.empty())
        return false;
    std::FILE *f = _wfopen(w.c_str(), L"wb");
    if (f == 0)
        return false;
    const size_t n = text.empty() ? 0 : std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    return n == text.size();
}

// Test klasorunu temizler (yalniz testin kendi gecici agaci).
void remove_tree(const std::wstring &dir) {
    WIN32_FIND_DATAW fd;
    const std::wstring pattern = dir + L"\\*";
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                continue;
            const std::wstring child = dir + L"\\" + fd.cFileName;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                remove_tree(child);
            else
                DeleteFileW(child.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

bool read_env(const wchar_t *name, std::wstring &out, bool &present) {
    out.clear();
    present = false;
    const DWORD need = GetEnvironmentVariableW(name, NULL, 0);
    if (need == 0)
        return true; // yok/bos
    std::vector<wchar_t> buf((size_t)need, L'\0');
    const DWORD got = GetEnvironmentVariableW(name, &buf[0], need);
    if (got == 0 || got >= need)
        return false;
    out.assign(&buf[0], (size_t)got);
    present = true;
    return true;
}

void set_env_utf8(const char *utf8_or_empty) {
    if (utf8_or_empty == 0 || *utf8_or_empty == '\0') {
        SetEnvironmentVariableW(L"RASAT_HOME", NULL);
        return;
    }
    const std::wstring w = rasat::wide_from_utf8(utf8_or_empty);
    SetEnvironmentVariableW(L"RASAT_HOME", w.empty() ? NULL : w.c_str());
}

void test_resolver_priority(const std::string &exe, const std::string &env_home,
                            const std::string &cli_home) {
    std::string out;
    std::string err;

    // RASAT_HOME (mutlak) -> ev.
    set_env_utf8(env_home.c_str());
    CHECK(rasat::fs_resolve_home(std::string(), out, err));
    CHECK_STR(out, env_home);

    // --home > RASAT_HOME.
    CHECK(rasat::fs_resolve_home(cli_home, out, err));
    CHECK_STR(out, cli_home);

    // Sondaki ayirici temizlenir (tek ev yolu bicimi).
    CHECK(rasat::fs_resolve_home(cli_home + "\\", out, err));
    CHECK_STR(out, cli_home);
    CHECK(rasat::fs_resolve_home(cli_home + "\\\\", out, err));
    CHECK_STR(out, cli_home);

    // Bos/whitespace --home yok sayilir; RASAT_HOME gecerli.
    CHECK(rasat::fs_resolve_home("   ", out, err));
    CHECK_STR(out, env_home);

    // Goreli RASAT_HOME fail-closed (cwd'ye bagli ev TAHMIN EDILMEZ).
    set_env_utf8(".");
    CHECK(!rasat::fs_resolve_home(std::string(), out, err));
    CHECK_STR(out, "");
    CHECK(!err.empty());
    set_env_utf8("ev\\alt");
    CHECK(!rasat::fs_resolve_home(std::string(), out, err));
    CHECK_STR(out, "");

    // UNC / cihaz oneki reddedilir.
    set_env_utf8("\\\\srv\\share\\ev");
    CHECK(!rasat::fs_resolve_home(std::string(), out, err));
    set_env_utf8("\\\\?\\C:\\ev");
    CHECK(!rasat::fs_resolve_home(std::string(), out, err));

    // R27-U9: exe-yani varsayilan ev de AYNI aday dogrulamasindan gecer
    // (UNC/\\?\ reddi seam uzerinden dogrudan sinanir; exe klasoru gercekten
    // UNC'de olsaydi da ayni yoldan reddedilirdi).
    CHECK(!rasat::fs_validate_home_candidate("\\\\srv\\share\\ev", out, err));
    CHECK_STR(out, "");
    CHECK(err.find("UNC") != std::string::npos);
    CHECK(!rasat::fs_validate_home_candidate("\\\\?\\C:\\ev", out, err));
    CHECK_STR(out, "");
    CHECK(!err.empty());
    CHECK(!rasat::fs_validate_home_candidate("goreli\\ev", out, err));
    CHECK(rasat::fs_validate_home_candidate("C:\\ev\\alt\\", out, err));
    CHECK_STR(out, "C:\\ev\\alt");

    // RASAT_HOME yok -> exe yani.
    set_env_utf8("");
    CHECK(rasat::fs_resolve_home(std::string(), out, err));
    CHECK_STR(out, exe);

    // Acikca bozuk --home, gecerli RASAT_HOME olsa bile reddedilir.
    set_env_utf8(env_home.c_str());
    CHECK(!rasat::fs_resolve_home("..\\kacis", out, err));
    CHECK_STR(out, "");
}

void test_target_and_state_dirs(const std::string &exe, const std::string &env_home,
                                const std::string &cli_home) {
    set_env_utf8(env_home.c_str());

    Target t = rasat::resolve_target();
    CHECK(t.ok);
    CHECK_STR(t.home, env_home);

    ConfigOverrides ov;
    ov.home = cli_home;
    Target t_cli = rasat::resolve_target(ov);
    CHECK(t_cli.ok);
    CHECK_STR(t_cli.home, cli_home);

    // Acik --provider yazim hatasi varsayilana dusmez, hata verir.
    ConfigOverrides ov_bad;
    ov_bad.home = cli_home;
    ov_bad.provider = "yokboylesaglayici";
    Target t_bad = rasat::resolve_target(ov_bad);
    CHECK(!t_bad.ok);
    CHECK(t_bad.err.find("yokboylesaglayici") != std::string::npos);
    ConfigOverrides ov_ok;
    ov_ok.home = cli_home;
    ov_ok.provider = " deepseek ";
    CHECK(rasat::resolve_target(ov_ok).ok);

    // Beceri: <ev>\skills\<ad>\SKILL.md
    CHECK(ensure_dir(env_home + "\\skills\\demo"));
    CHECK(write_text(env_home + "\\skills\\demo\\SKILL.md",
                     "---\nname: demo\ndescription: gecici test becerisi\n---\n"));

    rasat::memory_tool_reset_session();
    AgentConfig cfg;
    AgentUi ui;
    std::vector<std::string> notes;
    std::string session_id;
    rasat::setup_agent_session(t, exe, cfg, ui, notes, &session_id);

    // Ayni ev: hafiza, beceri, oturum, model onbellegi.
    CHECK_STR(rasat::memory_tool_get_home(), env_home);
    CHECK_STR(rasat::skills_root_dir(), env_home + "\\skills");
    CHECK(rasat::skills_prompt_index(4096).find("demo") != std::string::npos);
    CHECK(!session_id.empty());
    CHECK(file_exists(env_home + "\\sessions\\" + session_id + ".jsonl"));

    std::vector<std::string> models;
    models.push_back("test-model");
    std::string werr;
    CHECK(rasat::save_models_cache(t.home, "opencode-go", models, 1700000000LL, werr));
    CHECK(file_exists(env_home + "\\models_cache.json"));

    // Exe yanina sizmadi (durum dosyalari ev kuralina bagli).
    CHECK(!file_exists(exe + "\\models_cache.json"));
    CHECK(!file_exists(exe + "\\memories\\MEMORY.md"));

    // Ilerleme satiri (tool_summary) yol icin cift ters bolu gostermez; araca
    // giden arguman degismez (test yalniz GOSTERIMI dogrular).
    CHECK_STR(rasat::tool_summary("{\"path\":\"C:\\\\a\\\\\\\\b\\\\c.md\"}"),
              "C:\\a\\b\\c.md");
    CHECK_STR(rasat::tool_summary("{\"path\":\"C:\\\\a\\\\b\\\\c.md\"}"),
              "C:\\a\\b\\c.md");
    // UNC oneki korunur.
    CHECK_STR(rasat::tool_summary("{\"path\":\"\\\\\\\\srv\\\\\\\\pay\\\\x.md\"}"),
              "\\\\srv\\pay\\x.md");

    rasat::memory_tool_reset_session();
}

} // namespace

int main() {
    const std::string exe = rasat::exe_dir();
    CHECK(!exe.empty());
    if (exe.empty()) {
        std::printf("SONUC: %d PASS, %d FAIL\n", g_checks - g_fail, g_fail);
        return 1;
    }

    const std::wstring root_w =
        rasat::wide_from_utf8(exe) + L"\\home_test_tmp_" +
        std::to_wstring((unsigned long long)GetCurrentProcessId());
    const std::string root = rasat::utf8_from_wide(root_w);
    const std::string env_home = root + "\\envhome";
    const std::string cli_home = root + "\\clihome";

    // Onceki basarisiz kosudan kalan agac varsa temizle.
    remove_tree(root_w);
    CHECK(ensure_dir(env_home));
    CHECK(ensure_dir(cli_home));

    std::wstring old_env;
    bool had_env = false;
    CHECK(read_env(L"RASAT_HOME", old_env, had_env));

    test_resolver_priority(exe, env_home, cli_home);
    test_target_and_state_dirs(exe, env_home, cli_home);

    // Ortam degiskenini ve gecici agaci geri al.
    if (had_env)
        SetEnvironmentVariableW(L"RASAT_HOME", old_env.c_str());
    else
        SetEnvironmentVariableW(L"RASAT_HOME", NULL);
    remove_tree(root_w);

    std::printf("SONUC: %d PASS, %d FAIL\n", g_checks - g_fail, g_fail);
    return g_fail == 0 ? 0 : 1;
}
