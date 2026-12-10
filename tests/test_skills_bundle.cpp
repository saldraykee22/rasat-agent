// Rasat Agent — hazir beceri (bundled skills) senkronu testleri (v0.1).
//
// Kapsam (Hermes Agent tools/skills_sync.py mantigi):
//   * ilk kurulum: bundle -> <home>\skills kopyasi + .bundled_manifest
//   * ikinci calistirma: manifest hash'i degismediyse KOPYA YOK
//   * paket guncellendi + kullanici dokunmadi -> guncellenir
//   * kullanici dosyayi degistirdi -> UZERINE YAZILMAZ
//   * ayni adli kullanici becerisi -> korunur (manifest'e ozgun olarak yazilmaz)
//   * kullanici beceriyi sildi -> geri eklenmez
//   * bozuk/asiri manifest -> guvenli davranis (yol olarak kullanilmaz, ezmez)
//   * junction/reparse hedef -> yazma reddedilir (kacis yok)
//   * tek dosya 1 MB siniri -> beceri butun halinde kurulmaz (yarim kopya yok)
//   * bundle yok / bundle == hedef -> islem yok, hata yok
//   * dry-run (skills list): hicbir dosya yazilmaz
// Bagimsiz calisir: gecici klasor kurar, sonunda siler. Son satir: SONUC: N PASS, M FAIL
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "test_junction.h"
#include "app/skills_bundle.h"
#include "platform/fs_win32.h"
#include "platform/winenv.h"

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

static void check_str_impl(const char *file, int line, const char *expr, const std::string &got,
                           const std::string &want) {
    if (got == want) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s:%d: %s\n  alinan : [%s]\n  beklenen: [%s]\n", file, line, expr,
                     got.c_str(), want.c_str());
    }
}

static void check_int_impl(const char *file, int line, const char *expr, long long got,
                           long long want) {
    if (got == want) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s:%d: %s\n  alinan : %lld\n  beklenen: %lld\n", file, line,
                     expr, got, want);
    }
}

#define CHECK(cond) check_impl(__FILE__, __LINE__, #cond, (cond))
#define CHECK_STR(got, want) check_str_impl(__FILE__, __LINE__, #got " == " #want, (got), (want))
#define CHECK_INT(got, want) check_int_impl(__FILE__, __LINE__, #got " == " #want, (got), (want))

// ---------------------------------------------------------------- yardimcilar

static std::wstring g_root; // gecici kok: <tmp>\rasat_skbundle_<pid>_<tick>

static std::wstring full_path(const std::wstring &p) {
    wchar_t buf[2048];
    const DWORD n = GetFullPathNameW(p.c_str(), (DWORD)(sizeof buf / sizeof buf[0]), buf, NULL);
    return n ? std::wstring(buf, n) : p;
}

static std::string to_utf8(const std::wstring &w) { return rasat::fs_utf8_from_wide(w); }
static std::wstring to_wide(const std::string &u) { return rasat::fs_wide_from_utf8(u); }

static void ensure_dir_w(const std::wstring &p) {
    if (p.size() < 3)
        return;
    size_t at = p.find(L'\\', 3);
    while (at != std::wstring::npos) {
        CreateDirectoryW(p.substr(0, at).c_str(), NULL);
        at = p.find(L'\\', at + 1);
    }
    CreateDirectoryW(p.c_str(), NULL);
}

static std::string read_bin_w(const std::wstring &path) {
    std::string out;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return std::string();
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(h, buf, (DWORD)sizeof buf, &got, NULL) && got > 0)
        out.append(buf, got);
    CloseHandle(h);
    return out;
}

static bool write_bin_w(const std::wstring &path, const std::string &bytes) {
    const size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos)
        ensure_dir_w(path.substr(0, slash));
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD put = 0;
    const bool ok = bytes.empty() || (WriteFile(h, bytes.data(), (DWORD)bytes.size(), &put, NULL) &&
                                      put == (DWORD)bytes.size());
    CloseHandle(h);
    return ok;
}

static bool exists_w(const std::wstring &p) {
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool is_dir_w(const std::wstring &p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static void remove_tree(const std::wstring &p) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((p + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name(fd.cFileName);
            if (name == L"." || name == L"..")
                continue;
            const std::wstring child = p + L"\\" + name;
            // Reparse point icine girilmez: baglanti kaldirilir, hedef kalir.
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                    RemoveDirectoryW(child.c_str());
                else
                    DeleteFileW(child.c_str());
                continue;
            }
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                remove_tree(child);
            else
                DeleteFileW(child.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(p.c_str());
}

static std::wstring wjoin(const std::wstring &dir, const std::string &rel) {
    std::wstring w = to_wide(rel);
    for (size_t i = 0; i < w.size(); ++i)
        if (w[i] == L'/')
            w[i] = L'\\';
    if (dir.empty())
        return w;
    return dir + L"\\" + w;
}

// Her test kendi kumunu kurar: <root>\<ad>\exe\skills (bundle) ve <root>\<ad>\home\skills (hedef).
struct Sandbox {
    std::wstring base;
    std::wstring bundle; // <base>\exe\skills
    std::wstring home;   // <base>\home
    std::wstring dest;   // <base>\home\skills
};

static Sandbox make_box(const std::string &tag) {
    Sandbox b;
    b.base = g_root + L"\\" + to_wide(tag);
    b.bundle = b.base + L"\\exe\\skills";
    b.home = b.base + L"\\home";
    b.dest = b.home + L"\\skills";
    ensure_dir_w(b.bundle);
    ensure_dir_w(b.home);
    return b;
}

static std::string skill_md(const std::string &name, const std::string &desc) {
    return "---\nname: " + name + "\ndescription: \"" + desc + "\"\nlicense: MIT\n---\n\n# " + name +
           "\n\nGovde.\n";
}

// Bundle'a tek beceri yazar: <bundle>\<cat>\<dir>\SKILL.md (+ opsiyonel ek dosyalar).
static void add_bundle_skill(const Sandbox &b, const std::string &cat, const std::string &dir,
                             const std::string &name, const std::string &body) {
    const std::wstring sdir = wjoin(b.bundle, cat + "/" + dir);
    write_bin_w(sdir + L"\\SKILL.md", skill_md(name, body));
    write_bin_w(sdir + L"\\references\\not.md", "# not\n" + body + "\n");
}

static std::string manifest_text(const Sandbox &b) {
    return read_bin_w(b.dest + L"\\.bundled_manifest");
}

static const rasat::SkillsBundleItem *find_item(const rasat::SkillsBundleResult &r,
                                                const std::string &rel) {
    for (size_t i = 0; i < r.items.size(); ++i)
        if (r.items[i].rel == rel)
            return &r.items[i];
    return 0;
}

// ---------------------------------------------------------------- ilk kurulum

static void test_first_install() {
    const Sandbox b = make_box("first");
    add_bundle_skill(b, "cat", "alpha", "alpha", "Alfa govdesi");
    add_bundle_skill(b, "cat", "beta", "beta", "Beta govdesi");

    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK(r.bundle_found);
    CHECK(r.error.empty());
    CHECK_INT((long long)r.copied, 2);
    CHECK_INT((long long)r.updated, 0);
    CHECK_INT((long long)r.failed, 0);
    CHECK(r.items.size() == 2);
    check_str_impl(__FILE__, __LINE__, "bundle_dir", r.bundle_dir, to_utf8(b.bundle));
    check_str_impl(__FILE__, __LINE__, "skills_dir", r.skills_dir, to_utf8(b.dest));

    // Dosyalar gercekten yazildi ve icerik bozulmadi.
    CHECK(is_dir_w(b.dest + L"\\cat\\alpha"));
    const std::string md = read_bin_w(b.dest + L"\\cat\\alpha\\SKILL.md");
    CHECK(md.find("name: alpha") != std::string::npos);
    CHECK(read_bin_w(b.dest + L"\\cat\\alpha\\references\\not.md").find("Alfa govdesi") !=
          std::string::npos);
    CHECK(read_bin_w(b.dest + L"\\cat\\beta\\SKILL.md").find("name: beta") != std::string::npos);

    // Manifest: "<ad>:<hash>" satirlari, ada gore sirali, iki kayit.
    const std::string man = manifest_text(b);
    CHECK(man.find("alpha:") != std::string::npos);
    CHECK(man.find("beta:") != std::string::npos);
    CHECK(man.find("alpha:") < man.find("beta:"));

    const rasat::SkillsBundleItem *it = find_item(r, "cat/alpha");
    CHECK(it != 0);
    if (it) {
        check_str_impl(__FILE__, __LINE__, "alpha state", it->name, "alpha");
        CHECK(it->state == rasat::SB_STATE_INSTALLED);
    }
}

// ---------------------------------------------------------------- ikinci calistirma

static void test_second_run_no_copy() {
    const Sandbox b = make_box("second");
    add_bundle_skill(b, "cat", "alpha", "alpha", "A");
    add_bundle_skill(b, "cat", "beta", "beta", "B");
    rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    const std::string man1 = manifest_text(b);

    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK_INT((long long)r.copied, 0);
    CHECK_INT((long long)r.updated, 0);
    CHECK_INT((long long)r.unchanged, 2);
    CHECK_INT((long long)r.failed, 0);
    check_str_impl(__FILE__, __LINE__, "manifest degismedi", manifest_text(b), man1);
    const rasat::SkillsBundleItem *it = find_item(r, "cat/alpha");
    CHECK(it != 0 && it->state == rasat::SB_STATE_CURRENT);
}

// ---------------------------------------------------------------- guncelleme

static void test_pristine_update() {
    const Sandbox b = make_box("update");
    add_bundle_skill(b, "cat", "alpha", "alpha", "v1");
    rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);

    // Paket guncellendi (kullanici dokunmadi): dosya icerigi degisir.
    write_bin_w(b.bundle + L"\\cat\\alpha\\references\\not.md", "# not\nv2\n");
    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK_INT((long long)r.copied, 0);
    CHECK_INT((long long)r.updated, 1);
    CHECK_INT((long long)r.unchanged, 0);
    const rasat::SkillsBundleItem *it = find_item(r, "cat/alpha");
    CHECK(it != 0 && it->state == rasat::SB_STATE_UPDATED);
    CHECK(read_bin_w(b.dest + L"\\cat\\alpha\\references\\not.md").find("v2") != std::string::npos);
}

static void test_user_modification_kept() {
    const Sandbox b = make_box("modified");
    add_bundle_skill(b, "cat", "alpha", "alpha", "v1");
    add_bundle_skill(b, "cat", "beta", "beta", "B");
    rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);

    // Kullanici beceriyi duzenledi...
    write_bin_w(b.dest + L"\\cat\\alpha\\references\\not.md", "# not\nkullanicinin-notu\n");
    // ...ve paket de guncellendi.
    write_bin_w(b.bundle + L"\\cat\\alpha\\references\\not.md", "# not\nv2\n");
    write_bin_w(b.bundle + L"\\cat\\alpha\\SKILL.md", skill_md("alpha", "v2"));

    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK_INT((long long)r.updated, 0);
    CHECK_INT((long long)r.kept, 1);
    const rasat::SkillsBundleItem *it = find_item(r, "cat/alpha");
    CHECK(it != 0 && it->state == rasat::SB_STATE_KEPT_MODIFIED);
    // Kullanicinin surumu korunur.
    CHECK(read_bin_w(b.dest + L"\\cat\\alpha\\references\\not.md").find("kullanicinin-notu") !=
          std::string::npos);
    CHECK(read_bin_w(b.dest + L"\\cat\\alpha\\SKILL.md").find("\"v2\"") == std::string::npos);
    // Ayni durumda ikinci kez de ezilmez.
    const rasat::SkillsBundleResult r2 = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK_INT((long long)r2.kept, 1);
    CHECK(read_bin_w(b.dest + L"\\cat\\alpha\\references\\not.md").find("kullanicinin-notu") !=
          std::string::npos);
}

// ---------------------------------------------------------------- kullanici becerisi

static void test_user_skill_kept() {
    const Sandbox b = make_box("user");
    add_bundle_skill(b, "cat", "alpha", "alpha", "paket");
    // Ayni yolda kullanici becerisi (manifest yok).
    write_bin_w(b.dest + L"\\cat\\alpha\\SKILL.md", skill_md("alpha", "kullanici"));
    // Kendi becerisi (pakette yok).
    write_bin_w(b.dest + L"\\mine\\SKILL.md", skill_md("mine", "benim"));

    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK_INT((long long)r.copied, 0);
    CHECK_INT((long long)r.kept, 1);
    const rasat::SkillsBundleItem *it = find_item(r, "cat/alpha");
    CHECK(it != 0 && it->state == rasat::SB_STATE_KEPT_USER);
    CHECK(read_bin_w(b.dest + L"\\cat\\alpha\\SKILL.md").find("\"kullanici\"") != std::string::npos);
    CHECK(read_bin_w(b.dest + L"\\mine\\SKILL.md").find("\"benim\"") != std::string::npos);
    // Ozgun hash yazilmaz: sonraki guncelleme de kullaniciyi ezmez.
    write_bin_w(b.bundle + L"\\cat\\alpha\\SKILL.md", skill_md("alpha", "paket2"));
    const rasat::SkillsBundleResult r2 = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK_INT((long long)r2.updated, 0);
    CHECK(read_bin_w(b.dest + L"\\cat\\alpha\\SKILL.md").find("\"kullanici\"") != std::string::npos);
}

// ---------------------------------------------------------------- silinen beceri

static void test_user_deleted_not_readded() {
    const Sandbox b = make_box("deleted");
    add_bundle_skill(b, "cat", "alpha", "alpha", "A");
    add_bundle_skill(b, "cat", "beta", "beta", "B");
    rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);

    remove_tree(b.dest + L"\\cat\\beta");
    CHECK(!exists_w(b.dest + L"\\cat\\beta"));

    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK_INT((long long)r.copied, 0);
    CHECK(!exists_w(b.dest + L"\\cat\\beta"));
    const rasat::SkillsBundleItem *it = find_item(r, "cat/beta");
    CHECK(it != 0 && it->state == rasat::SB_STATE_USER_DELETED);
}

// ---------------------------------------------------------------- bozuk manifest

static void test_corrupt_manifest() {
    const Sandbox b = make_box("corrupt");
    add_bundle_skill(b, "cat", "alpha", "alpha", "A");
    add_bundle_skill(b, "cat", "beta", "beta", "B");
    rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);

    // Kullanici alfa'yi duzenledi; manifest bozuldu (cop bayt + yol gorunumlu satir).
    write_bin_w(b.dest + L"\\cat\\alpha\\references\\not.md", "# not\nkullanici\n");
    write_bin_w(b.dest + L"\\.bundled_manifest",
                "bozuk satir\n..\\..\\kacis:0123456789abcdef\ncat/alpha\n\x01\x02\n");
    // Beta silindi ki "bozuk manifest + silinmis" davranisi da gorulsun.
    remove_tree(b.dest + L"\\cat\\beta");

    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK(r.error.empty()); // bozuk manifest islem hatasi degil
    // Kullanicinin dosyasi korunur, disari yazilmaz.
    CHECK(read_bin_w(b.dest + L"\\cat\\alpha\\references\\not.md").find("kullanici") !=
          std::string::npos);
    CHECK(!exists_w(b.home + L"\\..\\kacis"));
    CHECK(!exists_w(b.base + L"\\kacis"));
    // Silinmis beta geri eklenmez (manifest okunamadi -> "yeni" sayilir; kopya yolu kapali
    // degil ama manifest'te kayit yoksa ve hedef yoksa kurulur: Hermes de bunu yapar).
    // Onemli olan: kullanici verisi ezilmez ve yol kacisi olmaz.
    CHECK(read_bin_w(b.dest + L"\\cat\\alpha\\SKILL.md").find("name: alpha") != std::string::npos);
}

// ---------------------------------------------------------------- junction hedefi

static void test_junction_target_rejected() {
    const Sandbox b = make_box("junction");
    add_bundle_skill(b, "cat", "alpha", "alpha", "A");

    // <home>\skills\cat -> disaridaki klasor (reparse). Yazma buradan gecmemeli.
    const std::wstring outside = b.base + L"\\outside";
    ensure_dir_w(outside);
    ensure_dir_w(b.dest);
    if (!rasat_test::make_junction_w(b.dest + L"\\cat", outside)) {
        std::printf("SKIP: junction kurulamadi (ayricalik yok)\n");
        return;
    }

    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK_INT((long long)r.copied, 0);
    CHECK_INT((long long)r.failed, 1);
    const rasat::SkillsBundleItem *it = find_item(r, "cat/alpha");
    CHECK(it != 0 && it->state == rasat::SB_STATE_ERROR);
    // Reddin kaynagi uygulama katmani olmali (fs_write_file_atomic ikinci savunma hatti da
    // ayni sebeple reddeder; bu satir uygulama katmaninin kendi kapisini sabitler).
    CHECK(it != 0 && it->note.find("hedef reparse") != std::string::npos);
    // Disaridaki klasore hicbir sey yazilmadi.
    CHECK(!exists_w(outside + L"\\alpha"));
    CHECK(!exists_w(outside + L"\\alpha\\SKILL.md"));
}

// ---------------------------------------------------------------- hard link hedefi

static void test_hardlinked_target_not_written() {
    const Sandbox b = make_box("hardlink");
    add_bundle_skill(b, "cat", "alpha", "alpha", "v1");
    rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);

    // Kullanicinin onemli dosyasi beceri kopyasina sert bagli.
    const std::wstring outside = b.base + L"\\outside-deger.txt";
    write_bin_w(outside, "ONEMLI-VERI");
    const std::wstring dest_md = b.dest + L"\\cat\\alpha\\references\\not.md";
    DeleteFileW(dest_md.c_str());
    if (!CreateHardLinkW(dest_md.c_str(), outside.c_str(), NULL)) {
        std::printf("SKIP: hard link kurulamadi (NTFS degil?)\n");
        return;
    }
    // Paket guncellendi: sert bagli dosyanin uzerine yazilmamali.
    write_bin_w(b.bundle + L"\\cat\\alpha\\references\\not.md", "# not\nv2\n");

    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK_INT((long long)r.updated, 0);
    CHECK_INT((long long)r.kept, 1);
    const rasat::SkillsBundleItem *it = find_item(r, "cat/alpha");
    CHECK(it != 0 && it->state == rasat::SB_STATE_KEPT_MODIFIED);
    // Ne kullanici dosyasi ne beceri kopyasi degisti.
    CHECK(read_bin_w(outside) == "ONEMLI-VERI");
    CHECK(read_bin_w(dest_md) == "ONEMLI-VERI");
}

// ---------------------------------------------------------------- boyut siniri

static void test_oversize_file_skipped() {
    const Sandbox b = make_box("oversize");
    add_bundle_skill(b, "cat", "alpha", "alpha", "A");
    add_bundle_skill(b, "cat", "beta", "beta", "B");
    // Beta'nin bir dosyasi 1 MB sinirini asar: beceri YARIM kurulmamali.
    std::string big(1024 * 1024 + 1, 'x');
    write_bin_w(b.bundle + L"\\cat\\beta\\references\\buyuk.bin", big);

    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    CHECK_INT((long long)r.copied, 1);
    CHECK_INT((long long)r.failed, 1);
    CHECK(exists_w(b.dest + L"\\cat\\alpha\\SKILL.md"));
    CHECK(!exists_w(b.dest + L"\\cat\\beta\\SKILL.md"));
    CHECK(!exists_w(b.dest + L"\\cat\\beta\\references\\buyuk.bin"));
    const rasat::SkillsBundleItem *it = find_item(r, "cat/beta");
    CHECK(it != 0 && it->state == rasat::SB_STATE_ERROR);
}

// ---------------------------------------------------------------- bundle yok / esit

static void test_missing_bundle() {
    const Sandbox b = make_box("nobundle");
    const std::wstring missing = b.base + L"\\yok\\skills";
    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(missing), to_utf8(b.home), false);
    CHECK(!r.bundle_found);
    CHECK(r.error.empty());
    CHECK_INT((long long)r.copied, 0);
    CHECK(r.items.empty());
    CHECK(!exists_w(b.dest));
}

static void test_same_dir_noop() {
    // Release yerlesimi: bundle = <exe>\skills = RASAT_HOME\skills. Kopya/yazma olmamali.
    const Sandbox b = make_box("same");
    add_bundle_skill(b, "cat", "alpha", "alpha", "A");
    const std::wstring exe = b.base + L"\\exe";
    const rasat::SkillsBundleResult r = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(exe), false);
    CHECK(r.bundle_found);
    CHECK_INT((long long)r.copied, 0);
    CHECK_INT((long long)r.updated, 0);
    CHECK_INT((long long)r.failed, 0);
    CHECK(!exists_w(exe + L"\\skills\\.bundled_manifest"));
    // Kullanici dosyasi da yerinde kalir.
    CHECK(exists_w(b.bundle + L"\\cat\\alpha\\SKILL.md"));
}

// ---------------------------------------------------------------- dry-run

static void test_dry_run_writes_nothing() {
    const Sandbox b = make_box("dry");
    add_bundle_skill(b, "cat", "alpha", "alpha", "A");

    const rasat::SkillsBundleResult dry = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), true);
    CHECK(dry.dry_run);
    CHECK(!exists_w(b.dest));
    CHECK_INT((long long)dry.copied, 0);
    const rasat::SkillsBundleItem *it = find_item(dry, "cat/alpha");
    CHECK(it != 0 && it->state == rasat::SB_STATE_INSTALLED);

    // Kurulumdan sonra dry-run "guncel" der, dosyaya dokunmaz.
    rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), false);
    const std::string man1 = manifest_text(b);
    const rasat::SkillsBundleResult dry2 = rasat::skills_bundle_sync_from(to_utf8(b.bundle), to_utf8(b.home), true);
    const rasat::SkillsBundleItem *it2 = find_item(dry2, "cat/alpha");
    CHECK(it2 != 0 && it2->state == rasat::SB_STATE_CURRENT);
    check_str_impl(__FILE__, __LINE__, "dry-run manifest", manifest_text(b), man1);
}

// ---------------------------------------------------------------- durum metinleri

static void test_state_texts() {
    CHECK_STR(rasat::skills_bundle_state_text(rasat::SB_STATE_INSTALLED, false), "kuruldu");
    CHECK_STR(rasat::skills_bundle_state_text(rasat::SB_STATE_INSTALLED, true), "kurulacak");
    CHECK_STR(rasat::skills_bundle_state_text(rasat::SB_STATE_UPDATED, false), "guncellendi");
    CHECK_STR(rasat::skills_bundle_state_text(rasat::SB_STATE_UPDATED, true), "guncellenecek");
    CHECK_STR(rasat::skills_bundle_state_text(rasat::SB_STATE_CURRENT, false), "guncel");
    CHECK_STR(rasat::skills_bundle_state_text(rasat::SB_STATE_KEPT_MODIFIED, false),
              "korundu (degistirilmis)");
    CHECK_STR(rasat::skills_bundle_state_text(rasat::SB_STATE_KEPT_USER, false),
              "korundu (kullanici becerisi)");
    CHECK_STR(rasat::skills_bundle_state_text(rasat::SB_STATE_USER_DELETED, false),
              "kullanici sildi");
    CHECK_STR(rasat::skills_bundle_state_text(rasat::SB_STATE_ERROR, false), "hata");
}

int main() {
    wchar_t tmp[MAX_PATH + 1];
    const DWORD n = GetTempPathW(MAX_PATH, tmp);
    g_root = std::wstring(tmp, n);
    char suffix[64];
    std::snprintf(suffix, sizeof suffix, "rasat_skb_%lu_%lu", (unsigned long)GetCurrentProcessId(),
                  (unsigned long)GetTickCount());
    g_root += to_wide(suffix);
    g_root = full_path(g_root);
    if (!CreateDirectoryW(g_root.c_str(), NULL)) {
        std::fprintf(stderr, "FAIL: gecici klasor olusturulamadi: %s\n", to_utf8(g_root).c_str());
        std::printf("SONUC: 0 PASS, 1 FAIL\n");
        return 1;
    }

    test_first_install();
    test_second_run_no_copy();
    test_pristine_update();
    test_user_modification_kept();
    test_user_skill_kept();
    test_user_deleted_not_readded();
    test_corrupt_manifest();
    test_junction_target_rejected();
    test_hardlinked_target_not_written();
    test_oversize_file_skipped();
    test_missing_bundle();
    test_same_dir_noop();
    test_dry_run_writes_nothing();
    test_state_texts();

    remove_tree(g_root);

    std::printf("SONUC: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
