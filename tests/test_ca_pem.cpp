// Rasat Agent — R12 (TAHMIN bulgusu): <RASAT_HOME>\ca.pem reparse denetimi.
// ca.pem bir dosya symlink'i ise (veya home ile ca.pem arasindaki bir bilesen
// junction/reparse point ise) TLS kok sertifikasi YUKLENMEZ (fail-closed):
// aksi halde TLS guven koku dis bir dosyadan beslenebilirdi.
//
// resolve_target() exe klasorunu (exe_dir()) kullanir; test bu yuzden test
// ikilisinin BULUNDUGU klasorde calisir (build/ altinda, atilabilir cikti).
// Junction/symlink yalniz worktree'nin build\ klasoru altinda olusturulur.
#include <windows.h>

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "app/app_common.h"
#include "core/text.h"
#include "platform/net_tls.h"
#include "platform/winenv.h"

// Ag cagrisi yok: check_connection yalnizca baglanti nesnesini kurar.
namespace rasat {
NetResult https_request(const std::string &, int, const std::string &,
                        const std::vector<std::pair<std::string, std::string> > &,
                        const std::string &, const std::string &, unsigned long, unsigned long) {
    return NetResult();
}
NetResult net_request_stream(const std::string &, int, const std::string &,
                             const std::vector<std::pair<std::string, std::string> > &,
                             const std::string &, const std::string &, unsigned long,
                             unsigned long, const std::function<bool(const char *, size_t)> &,
                             volatile long *, bool) {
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

#define CHECK(x) check_impl((x), #x, __LINE__)

namespace {

bool write_bytes(const std::wstring &path, const std::string &bytes) {
    std::FILE *f = _wfopen(path.c_str(), L"wb");
    if (f == 0)
        return false;
    size_t n = bytes.empty() ? 0 : std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    return n == bytes.size();
}

// mklink ile dosya sembolik baglantisi (ayricalik ister; yoksa false -> SKIP).
bool make_file_symlink(const std::wstring &link, const std::wstring &target) {
    const std::string l = rasat::utf8_from_wide(link);
    const std::string t = rasat::utf8_from_wide(target);
    if (l.empty() || t.empty())
        return false;
    const char *safe = "\\/:abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-";
    if (l.find_first_not_of(safe) != std::string::npos ||
        t.find_first_not_of(safe) != std::string::npos)
        return false;
    const std::string cmd = "cmd /c mklink \"" + l + "\" \"" + t + "\" > NUL 2>&1";
    if (system(cmd.c_str()) != 0)
        return false;
    return GetFileAttributesW(link.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool note_mentions(const rasat::Config &cfg, const char *needle) {
    for (size_t i = 0; i < cfg.notes.size(); ++i)
        if (cfg.notes[i].find(needle) != std::string::npos)
            return true;
    return false;
}

} // namespace

int main() {
    const std::string home_u8 = rasat::exe_dir();
    if (home_u8.empty()) {
        std::printf("SONUC: 0 PASS, 1 FAIL (exe klasoru cozulemedi)\n");
        return 1;
    }
    const std::wstring home = rasat::wide_from_utf8(home_u8);
    const std::wstring ca = home + L"\\ca.pem";
    const std::wstring ca_real = home + L"\\ca_real.pem";

    // Yalniz testin kendi klasoru (build\r12f) kullanilir; baska klasore dokunulmaz.
    DeleteFileW(ca.c_str());
    DeleteFileW(ca_real.c_str());

    // 1) Duz dosya ca.pem -> yuklenir (kontrol; kirmizinin nedeni reparse'dir).
    CHECK(write_bytes(ca, "-----BEGIN CERTIFICATE-----\nMIIB\n-----END CERTIFICATE-----\n"));
    {
        rasat::Target t = rasat::resolve_target();
        CHECK(t.ok);
        CHECK(!t.ca_path.empty());
        CHECK(t.ca_path.find("ca.pem") != std::string::npos);
        CHECK(!note_mentions(t.cfg, "ca.pem yuklenmedi"));
    }

    // 2) ca.pem dosya symlink'i -> yuklenmez + note (fail-closed).
    DeleteFileW(ca.c_str());
    CHECK(write_bytes(ca_real, "-----BEGIN CERTIFICATE-----\nOUTSIDE\n-----END CERTIFICATE-----\n"));
    if (make_file_symlink(ca, ca_real)) {
        rasat::Target t = rasat::resolve_target();
        std::printf("  [ca.pem] symlink -> ca_path=[%s] notes=%u\n", t.ca_path.c_str(),
                    (unsigned)t.cfg.notes.size());
        CHECK(t.ok);
        CHECK(t.ca_path.empty());
        CHECK(note_mentions(t.cfg, "ca.pem"));
        CHECK(note_mentions(t.cfg, "reparse"));
        DeleteFileW(ca.c_str());
    } else {
        std::printf("  [ca.pem] SKIP: dosya symlink'i olusturulamadi\n");
    }

    // 3) ca.pem yok -> ca_path bos, nota gerek yok (regresyon).
    {
        DeleteFileW(ca.c_str());
        rasat::Target t = rasat::resolve_target();
        CHECK(t.ok);
        CHECK(t.ca_path.empty());
        CHECK(!note_mentions(t.cfg, "ca.pem yuklenmedi"));
    }

    DeleteFileW(ca_real.c_str());
    DeleteFileW(ca.c_str());
    std::printf("SONUC: %d PASS, %d FAIL\n", g_checks - g_fail, g_fail);
    return g_fail != 0 ? 1 : 0;
}
