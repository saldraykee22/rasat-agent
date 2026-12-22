// Rasat Agent — slash komutlari birim testleri (v0.1).
// Gercek ag cagrisi YOK: /test tasimasi sahte ChatTransport ile sinanir; /model'in
// oturum istegine etkisi sahte tasima kaydindan dogrulanir.
// Kapsam: ayristirma, 8 komutun etkisi/yan etkisi, model adi filtresi, /cwd mutlak/
// var/reparse kurallari (build\ altinda), /memory redaksiyonu, bilinmeyen komut,
// /test istegi (aracsiz, max_tokens kucuk) ve sure/yanit bicimi.
// Cikis: N/N PASS, basarisizlikta exit 1.
#include <windows.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "app/slash.h"
#include "core/agent_loop.h"
#include "core/chat_transport.h"
#include "core/text.h"
#include "gui/resume_helpers.h"
#include "platform/fs_win32.h"
#include "test_junction.h"

static int g_pass = 0;
static int g_fail = 0;

static void check_impl(const char *file, int line, const char *expr, bool ok) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
    }
}

#define CHECK(cond) check_impl(__FILE__, __LINE__, #cond, (cond))

static void check_contains(const char *file, int line, const char *expr, const std::string &hay,
                           const std::string &needle) {
    if (hay.find(needle) != std::string::npos) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s:%d: %s (\"%s\" icinde \"%s\" yok)\n", file, line, expr,
                     hay.c_str(), needle.c_str());
    }
}

#define CHECK_CONTAINS(hay, needle) \
    check_contains(__FILE__, __LINE__, #hay " contains " #needle, (hay), (needle))
#define CHECK_NOT_CONTAINS(hay, needle) \
    check_impl(__FILE__, __LINE__, #hay " !contains " #needle, \
               (hay).find(needle) == std::string::npos)

// ---------------------------------------------------------------- gecici klasor

static std::wstring g_root;
static std::string g_root_utf8;

static std::string abs_utf8(const std::string &rel) {
    std::wstring w = rasat::fs_wide_from_utf8(rel);
    wchar_t buf[2048];
    DWORD n = GetFullPathNameW(w.c_str(), (DWORD)(sizeof buf / sizeof buf[0]), buf, NULL);
    if (n == 0 || n >= (DWORD)(sizeof buf / sizeof buf[0]))
        return std::string();
    return rasat::fs_utf8_from_wide(std::wstring(buf, (size_t)n));
}

static bool make_dir_w(const std::wstring &p) {
    if (CreateDirectoryW(p.c_str(), NULL))
        return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

static bool write_file_w(const std::wstring &p, const std::string &bytes) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                           NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD put = 0;
    const bool ok = bytes.empty() || (WriteFile(h, bytes.data(), (DWORD)bytes.size(), &put, NULL) &&
                                      put == (DWORD)bytes.size());
    CloseHandle(h);
    return ok;
}

static void remove_tree(const std::wstring &p) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((p + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name(fd.cFileName);
            if (name == L"." || name == L"..")
                continue;
            const std::wstring child = p + L"\\" + name;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                // Junction/symlink: hedefe GIRME, yalniz baglantiyi kaldir.
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
                    RemoveDirectoryW(child.c_str());
                else
                    remove_tree(child);
            } else {
                DeleteFileW(child.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(p.c_str());
}

// ---------------------------------------------------------------- sahte durum

struct FakeState {
    std::string model = "deepseek-v4.1-flash";
    std::string cwd;
    rasat::ApprovalMode mode = rasat::ApprovalMode::Normal;
    std::vector<std::string> set_models;
    int ping_calls = 0;
    rasat::SlashPingResult ping_result;
    std::string api_key = "sk-slash-test-0123456789abcdef";
    std::function<rasat::MemoryTargetView(const std::string &)> memory;
    // v0.1 /provider
    std::string provider = "opencode-go";
    int provider_calls = 0;
    bool provider_ok = true;
    std::string provider_err;
    // v0.1 /effort
    std::string effort = "high";
    int effort_calls = 0;
    bool effort_ok = true;
    std::string effort_err;
    // v1x-ux /resume
    std::vector<rasat::SlashSessionInfo> sessions;
    bool sessions_ok = true;
    std::string sessions_err;
    bool resume_hooks = true;
    bool resume_ok = true;
    std::string resume_err;
    std::vector<std::string> resumed_ids;
    // v0.1.1: GUI tur sürerken /resume engeli
    bool turn_running = false;
    int list_calls = 0;
};

static rasat::SlashHooks make_hooks(FakeState *f) {
    rasat::SlashHooks h;
    h.api_key = f->api_key;
    h.get_model = [f]() { return f->model; };
    h.set_model = [f](const std::string &m) {
        f->model = m;
        f->set_models.push_back(m);
    };
    h.get_cwd = [f]() { return f->cwd; };
    h.get_mode = [f]() { return f->mode; };
    h.set_mode = [f](rasat::ApprovalMode m) { f->mode = m; };
    h.memory = [f](const std::string &target) {
        if (f->memory)
            return f->memory(target);
        return rasat::MemoryTargetView();
    };
    h.get_provider = [f]() { return f->provider; };
    h.set_provider = [f](const std::string &id, std::string &err) {
        ++f->provider_calls;
        if (!f->provider_ok) {
            err = f->provider_err;
            return false;
        }
        f->provider = id;
        return true;
    };
    h.ping = [f]() {
        ++f->ping_calls;
        return f->ping_result;
    };
    h.get_effort = [f]() { return f->effort; };
    h.effort_options = []() {
        std::vector<std::string> v;
        v.push_back("low");
        v.push_back("medium");
        v.push_back("high");
        return v;
    };
    h.set_effort = [f](const std::string &input, std::string &out, std::string &err) -> bool {
        ++f->effort_calls;
        if (!f->effort_ok) {
            err = f->effort_err;
            return false;
        }
        out = input;
        f->effort = out;
        return true;
    };
    if (f->resume_hooks) {
        h.list_sessions = [f](std::vector<rasat::SlashSessionInfo> &out, std::string &err) -> bool {
            ++f->list_calls;
            if (!f->sessions_ok) {
                err = f->sessions_err;
                return false;
            }
            out = f->sessions;
            return true;
        };
        h.resume_session = [f](const std::string &id, std::string &err) -> bool {
            f->resumed_ids.push_back(id);
            if (!f->resume_ok) {
                err = f->resume_err;
                return false;
            }
            return true;
        };
    }
    h.resume_block_reason = [f]() { return rasat::resume_block_reason(f->turn_running); };
    return h;
}

static std::string join_lines(const std::vector<std::string> &lines) {
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        out += lines[i];
        out += "\n";
    }
    return out;
}

// ---------------------------------------------------------------- testler

static void test_non_command() {
    FakeState f;
    f.cwd = g_root_utf8;
    const rasat::SlashResult r = rasat::execute_slash_command("merhaba dunya", make_hooks(&f));
    CHECK(!r.handled);
    CHECK(r.lines.empty());
    CHECK(r.action == rasat::SlashAction::None);
}

static void test_help_and_aliases() {
    FakeState f;
    f.cwd = g_root_utf8;
    const char *cmds[] = {"/help", "/yardım"};
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; ++i) {
        const rasat::SlashResult r = rasat::execute_slash_command(cmds[i], make_hooks(&f));
        CHECK(r.handled);
        const std::string text = join_lines(r.lines);
        CHECK_CONTAINS(text, "/help");
        CHECK_CONTAINS(text, "/new");
        CHECK_CONTAINS(text, "/stop");
        CHECK_CONTAINS(text, "/model");
        CHECK_CONTAINS(text, "/memory");
        CHECK_CONTAINS(text, "/yolo");
        CHECK_CONTAINS(text, "/cwd");
        CHECK_CONTAINS(text, "/test");
        CHECK_CONTAINS(text, "/çıkış");
    }
}

static void test_session_and_exit_actions() {
    FakeState f;
    f.cwd = g_root_utf8;
    const char *news[] = {"/new", "/yeni"};
    for (size_t i = 0; i < sizeof news / sizeof news[0]; ++i) {
        const rasat::SlashResult r = rasat::execute_slash_command(news[i], make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::NewSession);
        CHECK_CONTAINS(join_lines(r.lines), "Yeni oturum");
    }
    const char *stops[] = {"/stop", "/dur"};
    for (size_t i = 0; i < sizeof stops / sizeof stops[0]; ++i) {
        const rasat::SlashResult r = rasat::execute_slash_command(stops[i], make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::StopTurn);
    }
    const char *exits[] = {"/exit", "/çıkış"};
    for (size_t i = 0; i < sizeof exits / sizeof exits[0]; ++i) {
        const rasat::SlashResult r = rasat::execute_slash_command(exits[i], make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::ExitChat);
    }
}

static void test_unknown() {
    FakeState f;
    f.cwd = g_root_utf8;
    const rasat::SlashResult r = rasat::execute_slash_command("/x", make_hooks(&f));
    CHECK(r.handled);
    CHECK(r.action == rasat::SlashAction::None);
    CHECK_CONTAINS(join_lines(r.lines), "Bilinmeyen komut: /x — /help");
}

static void test_model() {
    FakeState f;
    f.cwd = g_root_utf8;

    rasat::SlashResult r = rasat::execute_slash_command("/model", make_hooks(&f));
    CHECK_CONTAINS(join_lines(r.lines), f.model);
    CHECK(f.set_models.empty());

    r = rasat::execute_slash_command("/model gpt-4.1-mini_v2:/x#y", make_hooks(&f));
    CHECK(f.set_models.size() == 1);
    CHECK(f.model == "gpt-4.1-mini_v2:/x#y");
    CHECK_CONTAINS(join_lines(r.lines), "gpt-4.1-mini_v2:/x#y");

    // Reddedilenler: bosluk, noktali virgul, Turkce karakter, 129 bayt.
    f.set_models.clear();
    const char *bad[] = {"/model kotu ad", "/model a;b", "/model kötü", "/model a\\b"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        r = rasat::execute_slash_command(bad[i], make_hooks(&f));
        CHECK(f.set_models.empty());
        CHECK_CONTAINS(join_lines(r.lines), "geçersiz model adı");
    }
    std::string too_long = "/model ";
    too_long += std::string(129, 'a');
    r = rasat::execute_slash_command(too_long, make_hooks(&f));
    CHECK(f.set_models.empty());
    CHECK_CONTAINS(join_lines(r.lines), "geçersiz model adı");
}

static void test_provider() {
    FakeState f;
    f.cwd = g_root_utf8;

    rasat::SlashResult r = rasat::execute_slash_command("/provider", make_hooks(&f));
    CHECK(r.handled);
    CHECK(r.action == rasat::SlashAction::None);
    CHECK_CONTAINS(join_lines(r.lines), "opencode-go");

    r = rasat::execute_slash_command("/provider deepseek", make_hooks(&f));
    CHECK(r.action == rasat::SlashAction::ChangeProvider);
    CHECK_CONTAINS(join_lines(r.lines), "deepseek");

    // Anahtar yok: hook false + err -> acik hata, degisiklik yok.
    f.provider = "opencode-go";
    f.provider_ok = false;
    f.provider_err = "API anahtarı yok: DEEPSEEK_API_KEY";
    r = rasat::execute_slash_command("/provider deepseek", make_hooks(&f));
    CHECK(r.action != rasat::SlashAction::ChangeProvider);
    CHECK_CONTAINS(join_lines(r.lines), "API anahtar");
    CHECK(f.provider == "opencode-go");

    // Gecersiz ad (bosluk) hook'a gitmeden reddedilir.
    f.provider_ok = true;
    f.provider_calls = 0;
    r = rasat::execute_slash_command("/provider kotu ad", make_hooks(&f));
    CHECK(r.action != rasat::SlashAction::ChangeProvider);
    CHECK_CONTAINS(join_lines(r.lines), "geçersiz sağlayıcı adı");
    CHECK(f.provider_calls == 0);

    // Yardim listesinde /provider var.
    r = rasat::execute_slash_command("/help", make_hooks(&f));
    CHECK_CONTAINS(join_lines(r.lines), "/provider");
}

static void test_yolo() {
    FakeState f;
    f.cwd = g_root_utf8;
    rasat::SlashResult r = rasat::execute_slash_command("/yolo", make_hooks(&f));
    CHECK(r.action == rasat::SlashAction::ToggleYolo);
    CHECK(f.mode == rasat::ApprovalMode::Yolo);
    CHECK_CONTAINS(join_lines(r.lines), "YOLO");
    r = rasat::execute_slash_command("/yolo", make_hooks(&f));
    CHECK(f.mode == rasat::ApprovalMode::Normal);
    CHECK_CONTAINS(join_lines(r.lines), "normal");

    // r19-O01: argüman yok sayılmaz; tanınmayan argüman modu DEĞİŞTİRMEZ.
    const char *off_args[] = {"/yolo off", "/yolo false", "/yolo 0", "/yolo kapat",
                              "/yolo normal", "/yolo kapalı"};
    for (size_t i = 0; i < sizeof(off_args) / sizeof(off_args[0]); ++i) {
        f.mode = rasat::ApprovalMode::Yolo;
        r = rasat::execute_slash_command(off_args[i], make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::ToggleYolo);
        CHECK(f.mode == rasat::ApprovalMode::Normal);
        CHECK_CONTAINS(join_lines(r.lines), "normal");
    }
    const char *on_args[] = {"/yolo on", "/yolo aç", "/yolo 1", "/yolo true"};
    for (size_t i = 0; i < sizeof(on_args) / sizeof(on_args[0]); ++i) {
        f.mode = rasat::ApprovalMode::Normal;
        r = rasat::execute_slash_command(on_args[i], make_hooks(&f));
        CHECK(f.mode == rasat::ApprovalMode::Yolo);
        CHECK_CONTAINS(join_lines(r.lines), "YOLO");
    }
    // status yalnız mevcut modu yazar.
    f.mode = rasat::ApprovalMode::Yolo;
    r = rasat::execute_slash_command("/yolo status", make_hooks(&f));
    CHECK(f.mode == rasat::ApprovalMode::Yolo);
    CHECK_CONTAINS(join_lines(r.lines), "YOLO");
    f.mode = rasat::ApprovalMode::Normal;
    r = rasat::execute_slash_command("/yolo durum", make_hooks(&f));
    CHECK(f.mode == rasat::ApprovalMode::Normal);
    CHECK_CONTAINS(join_lines(r.lines), "normal");

    // Tanınmayan argüman fail-closed: mod değişmez, açık hata yazılır.
    f.mode = rasat::ApprovalMode::Normal;
    r = rasat::execute_slash_command("/yolo belki", make_hooks(&f));
    CHECK(f.mode == rasat::ApprovalMode::Normal);
    CHECK_CONTAINS(join_lines(r.lines), "geçersiz /yolo argümanı");
    f.mode = rasat::ApprovalMode::Yolo;
    r = rasat::execute_slash_command("/yolo belki", make_hooks(&f));
    CHECK(f.mode == rasat::ApprovalMode::Yolo);
}

static void test_effort() {
    FakeState f;
    f.cwd = g_root_utf8;
    // Argümansız: mevcut + seçenekler.
    rasat::SlashResult r = rasat::execute_slash_command("/effort", make_hooks(&f));
    CHECK(r.handled);
    const std::string text = join_lines(r.lines);
    CHECK_CONTAINS(text, "high");
    CHECK_CONTAINS(text, "varsayılan");
    CHECK_CONTAINS(text, "low");
    CHECK_CONTAINS(text, "medium");
    CHECK_CONTAINS(text, "high");
    CHECK(f.effort_calls == 0);

    // Seviye verilirse hook üzerinden uygulanır.
    r = rasat::execute_slash_command("/effort low", make_hooks(&f));
    CHECK(f.effort_calls == 1);
    CHECK(f.effort == "low");
    CHECK_CONTAINS(join_lines(r.lines), "low");

    // Hook reddederse mod değişmez ve açık hata yazılır.
    f.effort_ok = false;
    f.effort_err = "desteklenmeyen seviye";
    r = rasat::execute_slash_command("/effort ultra", make_hooks(&f));
    CHECK(f.effort == "low");
    CHECK_CONTAINS(join_lines(r.lines), "desteklenmeyen seviye");

    // Yardım tablosunda /effort ve /provider görünür (tek kaynak tablo).
    r = rasat::execute_slash_command("/help", make_hooks(&f));
    CHECK_CONTAINS(join_lines(r.lines), "/effort");
}

static void test_cwd() {
    FakeState f;
    f.cwd = g_root_utf8;

    rasat::SlashResult r = rasat::execute_slash_command("/cwd", make_hooks(&f));
    CHECK_CONTAINS(join_lines(r.lines), g_root_utf8);

    // Goreli yol reddedilir.
    r = rasat::execute_slash_command("/cwd build", make_hooks(&f));
    CHECK(r.action == rasat::SlashAction::None);
    CHECK_CONTAINS(join_lines(r.lines), "mutlak");

    // Olmayan klasor reddedilir.
    r = rasat::execute_slash_command("/cwd " + g_root_utf8 + "\\yok_boyle_klasor_xyz",
                                     make_hooks(&f));
    CHECK(r.action == rasat::SlashAction::None);
    CHECK_CONTAINS(join_lines(r.lines), "bulunamadı");

    // Dosya reddedilir.
    const std::string file_path = g_root_utf8 + "\\dosya.txt";
    CHECK(write_file_w(rasat::fs_wide_from_utf8(file_path), "x"));
    r = rasat::execute_slash_command("/cwd " + file_path, make_hooks(&f));
    CHECK(r.action == rasat::SlashAction::None);
    CHECK_CONTAINS(join_lines(r.lines), "klasör değil");

    // Var olan mutlak klasor kabul edilir (build\ altinda).
    const std::string ok_dir = g_root_utf8 + "\\hedef_klasor";
    CHECK(make_dir_w(rasat::fs_wide_from_utf8(ok_dir)));
    r = rasat::execute_slash_command("/cwd " + ok_dir, make_hooks(&f));
    CHECK(r.action == rasat::SlashAction::ChangeCwd);
    CHECK(!r.cwd_abs.empty());
    CHECK_CONTAINS(r.cwd_utf8, "hedef_klasor");

    // Junction (reparse) reddedilir.
    const std::wstring link = g_root + L"\\junc_link";
    CHECK(rasat_test::make_junction_w(link, rasat::fs_wide_from_utf8(ok_dir)));
    r = rasat::execute_slash_command("/cwd " + rasat::fs_utf8_from_wide(link), make_hooks(&f));
    CHECK(r.action == rasat::SlashAction::None);
    CHECK_CONTAINS(join_lines(r.lines), "reparse");
}

static void test_memory_redaction() {
    FakeState f;
    f.cwd = g_root_utf8;
    f.memory = [&f](const std::string &target) {
        rasat::MemoryTargetView v;
        if (target == "memory") {
            v.enabled = true;
            v.entry_count = 2;
            v.used_chars = 42;
            v.limit_chars = 2200;
            v.entries.push_back("ilk not: kisa");
            v.entries.push_back("OPENCODE_API_KEY=" + f.api_key);
        } else {
            v.enabled = false;
            v.entry_count = 0;
            v.limit_chars = 1375;
        }
        return v;
    };
    const rasat::SlashResult r = rasat::execute_slash_command("/memory", make_hooks(&f));
    CHECK(r.handled);
    CHECK(r.action == rasat::SlashAction::None);
    const std::string text = join_lines(r.lines);
    CHECK_CONTAINS(text, "MEMORY.md: 2 girdi");
    CHECK_CONTAINS(text, "42/2,200");
    CHECK_CONTAINS(text, "USER.md: kapalı");
    CHECK_CONTAINS(text, "[REDACTED]");
    CHECK_NOT_CONTAINS(text, f.api_key);
    CHECK_NOT_CONTAINS(text, "sk-slash-test-0123456789abcdef");
}

// ---------------------------------------------------------------- /test

class PingTransport {
public:
    // ChatTransport bir std::function KOPYASIDIR: sayaclari paylasilan durumda tut.
    std::shared_ptr<std::vector<std::string> > requests;
    std::string body;
    bool ok = true;
    bool cancelled = false;
    int status = 200;
    std::string error;
    std::string error_body;

    PingTransport() : requests(new std::vector<std::string>()) {}

    rasat::TransportResult operator()(const std::string &request_json,
                                      const rasat::BodySink &sink, volatile long *) {
        requests->push_back(request_json);
        rasat::TransportResult tr;
        tr.status = status;
        if (!ok) {
            tr.error = error;
            tr.error_body = error_body;
            return tr;
        }
        if (cancelled) {
            tr.cancelled = true;
            tr.error = "iptal";
            return tr;
        }
        if (!body.empty() && !sink(body.data(), body.size())) {
            tr.error = "sink kesildi";
            return tr;
        }
        tr.ok = true;
        return tr;
    }
};

static unsigned long g_tick_calls = 0;
static unsigned long stepped_now() {
    const unsigned long v = 1000u + g_tick_calls * 7u;
    ++g_tick_calls;
    return v;
}

static void test_ping_transport() {
    volatile long cancel = 0;
    PingTransport tr;
    tr.body = "{\"choices\":[{\"message\":{\"content\":\"pong\"}}]}";

    g_tick_calls = 0;
    const rasat::SlashPingResult ok =
        rasat::run_slash_ping("m-slash", tr, &cancel, stepped_now);
    CHECK(ok.ok);
    CHECK(ok.ms == 7);
    CHECK(ok.detail == "pong");
    CHECK(tr.requests->size() == 1);
    CHECK_CONTAINS((*tr.requests)[0], "\"model\":\"m-slash\"");
    CHECK_CONTAINS((*tr.requests)[0], "\"max_tokens\":16");
    CHECK_CONTAINS((*tr.requests)[0], "\"stream\":false");
    CHECK_NOT_CONTAINS((*tr.requests)[0], "\"tools\"");
    CHECK_NOT_CONTAINS((*tr.requests)[0], "tool_choice");

    PingTransport bad;
    bad.ok = false;
    bad.status = 401;
    bad.error = "HTTP 401 yanıtı";
    bad.error_body = "{\"error\":{\"message\":\"anahtar gecersiz\"}}";
    const rasat::SlashPingResult fail = rasat::run_slash_ping("m", bad, &cancel, stepped_now);
    CHECK(!fail.ok);
    CHECK_CONTAINS(fail.detail, "401");
    CHECK_CONTAINS(fail.detail, "anahtar gecersiz");
}

static void test_test_command() {
    FakeState f;
    f.cwd = g_root_utf8;
    f.ping_result.ok = true;
    f.ping_result.ms = 17;
    f.ping_result.detail = "pong";
    rasat::SlashResult r = rasat::execute_slash_command("/test", make_hooks(&f));
    CHECK(f.ping_calls == 1);
    CHECK_CONTAINS(join_lines(r.lines), "bağlantı tamam");
    CHECK_CONTAINS(join_lines(r.lines), "17 ms");
    CHECK_CONTAINS(join_lines(r.lines), "pong");

    // Sunucu kaynakli ayrintidaki anahtar ciktida gorunmez.
    f.ping_result.ok = false;
    f.ping_result.detail = "HTTP 401 Bearer " + f.api_key;
    r = rasat::execute_slash_command("/test", make_hooks(&f));
    const std::string text = join_lines(r.lines);
    CHECK_CONTAINS(text, "bağlantı başarısız");
    CHECK_CONTAINS(text, "[REDACTED]");
    CHECK_NOT_CONTAINS(text, f.api_key);
}

// ---------------------------------------------------------------- /model -> oturum istegi

class SseTransport {
public:
    std::shared_ptr<std::vector<std::string> > requests;
    std::string body;

    SseTransport() : requests(new std::vector<std::string>()) {}

    rasat::TransportResult operator()(const std::string &request_json,
                                      const rasat::BodySink &sink, volatile long *) {
        requests->push_back(request_json);
        rasat::TransportResult tr;
        tr.status = 200;
        if (!body.empty())
            sink(body.data(), body.size());
        tr.ok = true;
        return tr;
    }
};

static void test_model_changes_session_requests() {
    static const char *kSse =
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"tamam\"},\"finish_reason\":null}]}\n\n"
        "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
        "data: [DONE]\n\n";

    volatile long cancel = 0;
    SseTransport tr;
    tr.body = kSse;

    rasat::AgentConfig cfg;
    cfg.model = "model-a";
    cfg.tool_ctx.cwd_utf8 = g_root_utf8;
    cfg.tool_ctx.cancel_flag = &cancel;
    rasat::AgentUi ui;
    rasat::AgentSession session(cfg, tr, ui);

    FakeState f;
    f.cwd = g_root_utf8;
    f.model = "model-a";
    rasat::SlashHooks hooks = make_hooks(&f);
    hooks.set_model = [&session](const std::string &m) { session.set_model(m); };
    const rasat::SlashResult r = rasat::execute_slash_command("/model model-b", hooks);
    CHECK(r.handled);
    CHECK_CONTAINS(join_lines(r.lines), "model-b");

    const rasat::TurnResult turn = session.run_turn("merhaba");
    CHECK(turn.status == rasat::TurnStatus::Done);
    CHECK(tr.requests->size() == 1);
    CHECK_CONTAINS((*tr.requests)[0], "\"model\":\"model-b\"");
    CHECK_NOT_CONTAINS((*tr.requests)[0], "\"model\":\"model-a\"");
}

// ---------------------------------------------------------------- /resume

static rasat::SlashSessionInfo fake_session(const char *id, const char *title,
                                            unsigned long long modified) {
    rasat::SlashSessionInfo s;
    s.id = id;
    s.title = title;
    s.modified_unix = modified;
    s.message_count = 3;
    return s;
}

static void test_resume() {
    FakeState f;
    f.cwd = g_root_utf8;
    f.sessions.push_back(fake_session("0123456789abcdef", "ilk konu", 1796600000ULL));
    f.sessions.push_back(fake_session("fedcba9876543210", "ikinci konu", 1796510000ULL));

    // Argumansiz: numarali liste (baslik + tarih + kimlik), yukleme yok.
    {
        const rasat::SlashResult r = rasat::execute_slash_command("/resume", make_hooks(&f));
        CHECK(r.handled);
        CHECK(r.action == rasat::SlashAction::None);
        const std::string text = join_lines(r.lines);
        CHECK_CONTAINS(text, "1.");
        CHECK_CONTAINS(text, "ilk konu");
        CHECK_CONTAINS(text, "0123456789abcdef");
        CHECK_CONTAINS(text, "2.");
        CHECK_CONTAINS(text, "ikinci konu");
        CHECK(f.resumed_ids.empty());
    }
    // Numarayla surdurme.
    {
        const rasat::SlashResult r = rasat::execute_slash_command("/resume 2", make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::ResumeSession);
        CHECK(r.resume_id == "fedcba9876543210");
        CHECK(f.resumed_ids.size() == 1 && f.resumed_ids[0] == "fedcba9876543210");
    }
    // Turkce takma ad /devam.
    {
        f.resumed_ids.clear();
        const rasat::SlashResult r = rasat::execute_slash_command("/devam 1", make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::ResumeSession);
        CHECK(r.resume_id == "0123456789abcdef");
    }
    // Kimlikle dogrudan surdurme.
    {
        f.resumed_ids.clear();
        const rasat::SlashResult r =
            rasat::execute_slash_command("/resume 0123456789abcdef", make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::ResumeSession);
        CHECK(r.resume_id == "0123456789abcdef");
    }
    // Aralik disi numara: hata, yukleme yok.
    {
        f.resumed_ids.clear();
        const rasat::SlashResult r = rasat::execute_slash_command("/resume 99", make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::None);
        CHECK(f.resumed_ids.empty());
    }
    // Sifir numara gecersiz.
    {
        f.resumed_ids.clear();
        const rasat::SlashResult r = rasat::execute_slash_command("/resume 0", make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::None);
        CHECK(f.resumed_ids.empty());
    }
    // Yukleme basarisiz: hata satiri, ResumeSession aksiyonu YOK (oturma dokunulmaz).
    {
        f.resumed_ids.clear();
        f.resume_ok = false;
        f.resume_err = "oturum dosyasi bozuk";
        const rasat::SlashResult r = rasat::execute_slash_command("/resume 1", make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::None);
        CHECK_CONTAINS(join_lines(r.lines), "oturum dosyasi bozuk");
        f.resume_ok = true;
        f.resume_err.clear();
    }
    // Liste hatasi: hata satiri, yukleme yok.
    {
        f.resumed_ids.clear();
        f.sessions_ok = false;
        f.sessions_err = "sessions klasoru okunamadi";
        const rasat::SlashResult r = rasat::execute_slash_command("/resume", make_hooks(&f));
        CHECK(r.action == rasat::SlashAction::None);
        CHECK_CONTAINS(join_lines(r.lines), "sessions klasoru okunamadi");
        CHECK(f.resumed_ids.empty());
        f.sessions_ok = true;
        f.sessions_err.clear();
    }
    // Bos liste: acik bilgi satiri.
    {
        FakeState empty;
        empty.cwd = g_root_utf8;
        const rasat::SlashResult r = rasat::execute_slash_command("/resume", make_hooks(&empty));
        CHECK(r.action == rasat::SlashAction::None);
        CHECK(!r.lines.empty());
    }
    // Hook yoksa desteklenmiyor satiri (GUI yolu).
    {
        FakeState bare;
        bare.cwd = g_root_utf8;
        bare.resume_hooks = false;
        const rasat::SlashResult r = rasat::execute_slash_command("/resume", make_hooks(&bare));
        CHECK(r.handled);
        CHECK(r.action == rasat::SlashAction::None);
        CHECK(!r.lines.empty());
    }
    // 20 ust siniri: liste kirpilir, 21 numarali secilemez.
    {
        FakeState many;
        many.cwd = g_root_utf8;
        for (int i = 0; i < 25; ++i) {
            char idbuf[32];
            std::snprintf(idbuf, sizeof idbuf, "%016x", (unsigned)i);
            many.sessions.push_back(fake_session(idbuf, "konu", 1796600000ULL));
        }
        const rasat::SlashResult r = rasat::execute_slash_command("/resume", make_hooks(&many));
        CHECK(r.lines.size() <= 22); // baslik + 20 satir + altbilgi
        const rasat::SlashResult r21 =
            rasat::execute_slash_command("/resume 21", make_hooks(&many));
        CHECK(r21.action == rasat::SlashAction::None);
    }
    // /help iki adi da icerir.
    {
        const rasat::SlashResult r = rasat::execute_slash_command("/help", make_hooks(&f));
        const std::string text = join_lines(r.lines);
        CHECK_CONTAINS(text, "/resume");
        CHECK_CONTAINS(text, "/devam");
    }
    // v0.1.1: ajan turu surerken /resume (liste ve surdurme) nedenle reddedilir;
    // hook'lara gidilmez, mevcut oturum degismez (GUI ajan is parcacigiyla yaris yok).
    {
        FakeState busy;
        busy.cwd = g_root_utf8;
        busy.turn_running = true;
        busy.sessions.push_back(fake_session("0123456789abcdef", "ilk konu", 1796600000ULL));
        const char *cmds[] = {"/resume", "/resume 1", "/devam 1", "/resume 0123456789abcdef"};
        for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; ++i) {
            const rasat::SlashResult r =
                rasat::execute_slash_command(cmds[i], make_hooks(&busy));
            CHECK(r.handled);
            CHECK(r.action == rasat::SlashAction::None);
            CHECK(busy.list_calls == 0);
            CHECK(busy.resumed_ids.empty());
            CHECK_CONTAINS(join_lines(r.lines), "ajan çalışırken");
        }
        // Engel kalkinca ayni komut normal calisir.
        busy.turn_running = false;
        const rasat::SlashResult r = rasat::execute_slash_command("/resume 1", make_hooks(&busy));
        CHECK(r.action == rasat::SlashAction::ResumeSession);
        CHECK(busy.list_calls == 1);
        CHECK(busy.resumed_ids.size() == 1);
    }
}

static void test_gui_resume_helpers() {
    // SessionSummary -> SlashSessionInfo donusumu (GUI arsiv hook'u).
    std::vector<rasat::SessionSummary> summaries;
    rasat::SessionSummary s;
    s.id = "0123456789abcdef";
    s.title = "ilk konu";
    s.modified_unix = 1796600000ULL;
    s.message_count = 7;
    summaries.push_back(s);
    const std::vector<rasat::SlashSessionInfo> infos =
        rasat::slash_session_infos_from_summaries(summaries);
    CHECK(infos.size() == 1);
    CHECK(infos[0].id == "0123456789abcdef");
    CHECK(infos[0].title == "ilk konu");
    CHECK(infos[0].modified_unix == 1796600000ULL);
    CHECK(infos[0].message_count == 7);

    // Engel nedeni: tur yokken bos, tur surerken dolu (TR/EN L deseni).
    CHECK(rasat::resume_block_reason(false).empty());
    CHECK(!rasat::resume_block_reason(true).empty());
    const rasat::Lang prev_lang = rasat::current_lang();
    rasat::set_lang(rasat::Lang::En);
    const std::string en_reason = rasat::resume_block_reason(true);
    CHECK_CONTAINS(en_reason, "agent is working");
    rasat::set_lang(rasat::Lang::Tr);
    const std::string tr_reason = rasat::resume_block_reason(true);
    CHECK_CONTAINS(tr_reason, "ajan çalışırken");
    rasat::set_lang(prev_lang);

    // "/" oneri listesinde /resume (secili dilin birincil adi) ilk 8 icinde gorunur.
    const std::vector<rasat::SuggestionEntry> entries = rasat::gui_suggestion_entries();
    rasat::SlashSuggestModel model;
    model.set_entries(entries);
    CHECK(model.update("/"));
    bool resume_visible = false;
    const std::vector<size_t> &matches = model.matches();
    for (size_t i = 0; i < matches.size(); ++i) {
        const rasat::SuggestionEntry &e = entries[matches[i]];
        if (e.name == "/resume" || e.name == "/devam")
            resume_visible = true;
    }
    CHECK(resume_visible);
    // /resume yazinca es anlamli da olsa oneri acik kalir.
    CHECK(model.update("/resume"));
    CHECK(model.visible());
    const std::string primary =
        (rasat::current_lang() == rasat::Lang::En) ? "/resume" : "/devam";
    CHECK(model.completion() == primary + " ");
}

// ---------------------------------------------------------------- main

int main() {
    const std::string root_rel =
        "build/verify/slash_" + std::to_string((unsigned long long)GetCurrentProcessId());
    g_root_utf8 = abs_utf8(root_rel);
    if (g_root_utf8.empty()) {
        std::printf("FAIL: test kok yolu belirlenemedi\n");
        return 1;
    }
    g_root = rasat::fs_wide_from_utf8(g_root_utf8);
    if (!make_dir_w(g_root)) {
        std::printf("FAIL: test klasoru olusturulamadi: %s\n", g_root_utf8.c_str());
        return 1;
    }

    test_non_command();
    test_help_and_aliases();
    test_session_and_exit_actions();
    test_unknown();
    test_model();
    test_provider();
    test_yolo();
    test_effort();
    test_cwd();
    test_memory_redaction();
    test_ping_transport();
    test_test_command();
    test_model_changes_session_requests();
    test_resume();
    test_gui_resume_helpers();

    remove_tree(g_root);
    std::printf("%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
