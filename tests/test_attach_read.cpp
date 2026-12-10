// Rasat Agent — ekli dosya gonderim ani okumasi (v1x-ux, R27-U7) birim testleri.
// Kapsam: normal okuma; ekleme↔gonderim arasi atalar junction degisiminde
// (TOCTOU) gonderim anindaki tum-bilesen reparse denetiminin reddi; dogrudan
// junction yolunun reddi. Tum klasorler build\verify altında uretilir.
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "gui/attach_read.h"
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

static std::wstring g_root;
static std::string g_root_utf8;

static bool make_dir_w(const std::wstring &p) {
    if (CreateDirectoryW(p.c_str(), NULL))
        return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

static bool write_file_w(const std::wstring &p, const std::string &bytes) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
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

static std::string utf8_of(const std::wstring &w) { return rasat::fs_utf8_from_wide(w); }

static rasat::AttachReadItem item_of(const std::wstring &path, const char *name) {
    rasat::AttachReadItem it;
    it.path_utf8 = utf8_of(path);
    it.name = name;
    return it;
}

static bool passes_reparse_check(const std::wstring &path) {
    rasat::FsPathFlags flags;
    std::string err;
    return rasat::fs_check_reparse(path, flags, err) && !flags.target_reparse &&
           !flags.ancestor_reparse;
}

int main() {
    const std::string root_rel =
        "build/verify/attachread_" + std::to_string((unsigned long long)GetCurrentProcessId());
    std::wstring wroot = rasat::fs_wide_from_utf8(root_rel);
    wchar_t buf[2048];
    DWORD n = GetFullPathNameW(wroot.c_str(), (DWORD)(sizeof buf / sizeof buf[0]), buf, NULL);
    if (n == 0)
        return 1;
    g_root = std::wstring(buf, (size_t)n);
    g_root_utf8 = utf8_of(g_root);
    if (!make_dir_w(g_root)) {
        std::printf("FAIL: test kok klasoru olusturulamadi\n");
        return 1;
    }

    // 1) Normal dosya okunur.
    const std::wstring plain_dir = g_root + L"\\plain";
    CHECK(make_dir_w(plain_dir));
    CHECK(write_file_w(plain_dir + L"\\a.txt", "merhaba"));
    {
        std::vector<rasat::AttachContent> out;
        std::string err;
        const bool ok = rasat::read_attach_files(
            std::vector<rasat::AttachReadItem>{item_of(plain_dir + L"\\a.txt", "a.txt")}, out,
            err);
        CHECK(ok);
        CHECK(out.size() == 1 && out[0].text == "merhaba");
    }

    // 2) TOCTOU: ekleme aninda temiz olan atalar, gonderim aninda junction'a
    //    donusmus. Yol ayni; icerik artik baska klasorden geliyor -> reddedilmeli.
    const std::wstring vault = g_root + L"\\vault";
    const std::wstring vault_real = g_root + L"\\vault_real";
    const std::wstring elsewhere = g_root + L"\\elsewhere";
    CHECK(make_dir_w(vault));
    CHECK(make_dir_w(elsewhere));
    CHECK(write_file_w(vault + L"\\secret.txt", "gercek"));
    CHECK(write_file_w(elsewhere + L"\\secret.txt", "SAHTE"));
    const std::wstring vault_file = vault + L"\\secret.txt";
    CHECK(passes_reparse_check(vault_file)); // ekleme ani denetimi temiz
    CHECK(MoveFileW(vault.c_str(), vault_real.c_str()));
    CHECK(rasat_test::make_junction_w(vault, elsewhere));
    CHECK(!passes_reparse_check(vault_file)); // artik atalar reparse tasiyor
    {
        std::vector<rasat::AttachContent> out;
        std::string err;
        const bool ok = rasat::read_attach_files(
            std::vector<rasat::AttachReadItem>{item_of(vault_file, "secret.txt")}, out, err);
        CHECK(!ok);
        CHECK(out.empty());
        CHECK(!err.empty());
    }

    // 3) Hedefin kendisi junction ise de reddedilir.
    const std::wstring link_dir = g_root + L"\\linkdir";
    CHECK(rasat_test::make_junction_w(link_dir, plain_dir));
    {
        std::vector<rasat::AttachContent> out;
        std::string err;
        const bool ok = rasat::read_attach_files(
            std::vector<rasat::AttachReadItem>{item_of(link_dir + L"\\a.txt", "a.txt")}, out,
            err);
        CHECK(!ok);
        CHECK(out.empty());
    }

    remove_tree(g_root);
    std::printf("%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
