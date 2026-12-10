// Rasat Agent — beceri araclari (skills_list / skill_view).
// Hermes uyumu: <RASAT_HOME>\skills\<kategori?>\<ad>\SKILL.md + YAML on yuz.
// SALT-OKUMA: hicbir yola yazilmaz; yalniz okuma yapilir.
//
// Guvenlik (yol kacisi):
//   - "name"/"file_path" goreli olmali: mutlak yol, surucu harfi, UNC, ".." / ".",
//     ':' (ADS + surucu), aygit adi (CON, NUL...), kontrol karakteri reddedilir.
//   - Beceri klasoru, SKILL.md ve file_path bilesenlerinde junction/symlink/
//     mount point (reparse) denetimi skills_root -> hedef araliginda yapilir:
//     RASAT_HOME'un ustundeki mesru reparse noktalari yanlis pozitif uretmez,
//     kategori/beceri/dosya duzeyindeki her reparse noktasi kesin reddedilir.
//   - Birlesik yolun beceri klasoru altinda kaldigi ayrica dogrulanir.
//   - Okuma 256 KB ile sinirlidir; icerik ayrica ctx.max_output_bytes'a uyar.
#include "tools/skills_tools.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <new>
#include <string>
#include <vector>

#include "cJSON.h"
#include "core/json_guard.h"
#include "core/skills.h"
#include "core/text.h"
#include "platform/fs_win32.h"
#include "platform/winenv.h"

namespace rasat {
namespace {

const size_t kMaxSkillBytes = 256 * 1024; // SKILL.md / bagli dosya icin sert tavan
const size_t kScanBytes = 4096;           // listeleme icin on yuz taramasi
const size_t kMaxNameBytes = 64;          // Hermes MAX_NAME_LENGTH
const size_t kMaxDescBytes = 1024;        // Hermes MAX_DESCRIPTION_LENGTH
const size_t kMaxRelBytes = 260;
const size_t kMaxDirEntries = 1000;
const size_t kMaxLinkedFiles = 200;
const int kMaxDepth = 6;

const char *kOomResult = "{\"ok\":false,\"error\":\"bellek yetersiz\"}";
const char kOomShort[] = "{\"ok\":false}";
static_assert(sizeof(kOomShort) - 1 < 16, "OOM yedegi SSO sinirinda kalmali");

// r19-K02: "Beceriler" düğmesi skills_set_home() ile yazarken işçi iş parçacığı
// skills_root_w() okur. Kilit olmadan C++ veri yarışıdır (std::string tamponu
// yeniden ayrılabilir). Tüm erişim g_home_rt üzerinden ve kilit altındadır.
struct SkillsHomeRuntime {
    CRITICAL_SECTION cs;
    std::string home; // RASAT_HOME (UTF-8, sonda ayirici yok); bos = ayarlanmadi
    SkillsHomeRuntime() { InitializeCriticalSection(&cs); }
    ~SkillsHomeRuntime() { DeleteCriticalSection(&cs); }
};
SkillsHomeRuntime g_home_rt;

std::string skills_home_copy() {
    EnterCriticalSection(&g_home_rt.cs);
    std::string copy = g_home_rt.home;
    LeaveCriticalSection(&g_home_rt.cs);
    return copy;
}

std::string oom_result() {
    try {
        return std::string(kOomResult);
    } catch (...) {
        return std::string(kOomShort);
    }
}

std::string internal_result() {
    try {
        return std::string("{\"ok\":false,\"error\":\"beklenmeyen ic hata\"}");
    } catch (...) {
        return std::string(kOomShort);
    }
}

bool cancelled(const ToolContext &ctx) { return ctx.cancel_flag != 0 && *ctx.cancel_flag != 0; }

std::string json_error(const std::string &message) {
    cJSON *o = cJSON_CreateObject();
    if (!o)
        return oom_result();
    cJSON_AddBoolToObject(o, "ok", 0);
    cJSON_AddStringToObject(o, "error", message.c_str());
    char *s = cJSON_PrintUnformatted(o);
    std::string out = s ? std::string(s) : std::string(kOomShort);
    if (s)
        cJSON_free(s);
    cJSON_Delete(o);
    return out;
}

std::string json_take(cJSON *o) {
    if (!o)
        return oom_result();
    char *s = cJSON_PrintUnformatted(o);
    std::string out = s ? std::string(s) : std::string(kOomShort);
    if (s)
        cJSON_free(s);
    cJSON_Delete(o);
    return out;
}

size_t output_budget(const ToolContext &ctx) {
    return ctx.max_output_bytes ? (size_t)ctx.max_output_bytes : (size_t)32768;
}

// JSON kabugu + metadata icin ayrilan pay; icerik bu butceye kirpilir.
size_t content_budget(size_t budget) {
    if (budget > 1024)
        return budget - 512;
    return budget > 128 ? budget / 2 : 0;
}

std::wstring skills_root_w() {
    const std::string home = skills_home_copy();
    if (home.empty())
        return std::wstring();
    const std::wstring w = fs_wide_from_utf8(home);
    if (w.empty())
        return std::wstring();
    std::wstring out = w;
    if (out[out.size() - 1] != L'\\' && out[out.size() - 1] != L'/')
        out += L'\\';
    out += L"skills";
    return out;
}

// skills_root -> target araliginda reparse noktasi var mi?
// - "found" yalniz bu aralikta aranir: RASAT_HOME'un ustundeki mesru reparse
//   noktalari (profil junction'i, mount point) yanlis pozitif uretmez.
// - Aralik icindeki kategori/beceri klasoru, SKILL.md, file_path ara ve uc
//   bilesenleri ile linked_files destek klasorlerindeki her reparse noktasi
//   yakalanir (denetim R10-K04 Escape A/B, R10-U02).
// Fail-closed: denetim kurulamazsa false doner ve cagiran reddeder.
bool reparse_under_root(const std::wstring &target, bool &found, std::string &err) {
    found = true;
    const std::wstring root = skills_root_w();
    if (root.empty()) {
        err = "RASAT_HOME ayarlanmadi (skills_set_home cagrilmali)";
        return false;
    }
    return fs_check_reparse_between(root, target, found, err);
}

std::wstring join_w(const std::wstring &dir, const std::string &rel) {
    std::wstring w = fs_wide_from_utf8(rel);
    if (w.empty())
        return std::wstring();
    for (size_t i = 0; i < w.size(); ++i)
        if (w[i] == L'/')
            w[i] = L'\\';
    if (dir.empty())
        return w;
    std::wstring out = dir;
    if (out[out.size() - 1] != L'\\')
        out += L'\\';
    out += w;
    return out;
}

// path, dir'in (ayirici dahil) altinda mi? Birlesik yolu biz kurdugumuz icin
// asil kapilar bilesen/reparse denetimidir; bu son kapidir.
bool under_dir(const std::wstring &path, const std::wstring &dir) {
    if (dir.empty() || path.size() <= dir.size() + 1)
        return false;
    if (path.compare(0, dir.size(), dir) != 0)
        return false;
    return path[dir.size()] == L'\\';
}

bool device_component(const std::string &comp) {
    std::string base = comp;
    const size_t dot = base.find('.');
    if (dot != std::string::npos)
        base = base.substr(0, dot);
    base = trim(base);
    const std::string low = lower_ascii(base);
    if (low == "con" || low == "prn" || low == "aux" || low == "nul" || low == "clock$" ||
        low == "conin$" || low == "conout$")
        return true;
    // COM0-9 / LPT0-9 (ust indis 1-3 dahil: UTF-8'de C2 B9 / C2 B2 / C2 B3).
    if (low.size() >= 4 && (low.compare(0, 3, "com") == 0 || low.compare(0, 3, "lpt") == 0)) {
        const std::string tail = low.substr(3);
        if (tail.size() == 1 && tail[0] >= '0' && tail[0] <= '9')
            return true;
        if (tail == "\xC2\xB9" || tail == "\xC2\xB2" || tail == "\xC2\xB3")
            return true;
    }
    return false;
}

// Goreli, beceri koku icinde kalan yol. Kacis denemeleri burada reddedilir.
bool check_rel_path(const std::string &p, const char *what, std::string &err) {
    const std::string w(what);
    if (p.empty()) {
        err = w + " bos olamaz";
        return false;
    }
    if (p.size() > kMaxRelBytes) {
        err = w + " cok uzun";
        return false;
    }
    for (size_t i = 0; i < p.size(); ++i) {
        const unsigned char c = (unsigned char)p[i];
        if (c < 0x20 || c == 0x7F) {
            err = w + " kontrol karakteri tasiyor";
            return false;
        }
        if (c == ':') {
            err = w + " ':' tasiyor (surucu harfi / ADS reddedildi)";
            return false;
        }
        if (c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*') {
            err = w + " Windows'ta yasak karakter tasiyor";
            return false;
        }
    }
    if (p[0] == '/' || p[0] == '\\') {
        err = w + " mutlak yol olamaz (UNC dahil)";
        return false;
    }
    size_t i = 0;
    while (i <= p.size()) {
        const size_t j = p.find_first_of("/\\", i);
        const std::string comp = (j == std::string::npos) ? p.substr(i) : p.substr(i, j - i);
        if (comp.empty()) {
            err = w + " bos yol bileseni tasiyor";
            return false;
        }
        if (comp == "." || comp == "..") {
            err = w + " yol kacisi ('..') tasiyor";
            return false;
        }
        if (comp[comp.size() - 1] == '.' || comp[comp.size() - 1] == ' ') {
            err = w + " bileseni nokta/boslukla bitiyor (Windows'ta kirpilir)";
            return false;
        }
        if (device_component(comp)) {
            err = w + " aygit adi tasiyor";
            return false;
        }
        if (j == std::string::npos)
            break;
        i = j + 1;
    }
    return true;
}

bool excluded_dir(const std::string &name) {
    return name == ".git" || name == ".github" || name == ".hub" || name == ".archive" ||
           name == ".curator_backups" || name == ".locks" || name == ".hermes-dist" ||
           name == ".venv" || name == "venv" || name == "node_modules" ||
           name == "site-packages" || name == "__pycache__" || name == ".tox" || name == ".nox" ||
           name == ".pytest_cache" || name == ".mypy_cache" || name == ".ruff_cache";
}

bool support_dir(const std::string &name) {
    return name == "references" || name == "templates" || name == "assets" || name == "scripts";
}

// Sinirli metin okuma: en fazla max_bytes bayt okur, BOM/kodlamayi cozer
// (fs_decode_text) ve kesme bilgisini dondurur. UTF-8 dizisi bolunmez.
//
// R11-U02: yol denetimi (reparse_under_root) ile okuma arasindaki TOCTOU
// penceresi daraltilir. Dosya CreateFileW + FILE_FLAG_OPEN_REPARSE_POINT ile
// acilir: son bilesen bu arada junction/symlink'e cevrilmisse acilan sey hedef
// degil baglanti NESNESIDIR ve handle'in FILE_ATTRIBUTE_REPARSE_POINT bayragiyla
// reddedilir. Okuma ayni handle uzerinden yapilir (yol ikinci kez cozulmez).
// FILE_FLAG_OPEN_REPARSE_POINT / FILE_FLAG_SEQUENTIAL_SCAN XP/2000'de mevcut.
bool read_text_limited(const std::wstring &abs, size_t max_bytes, std::string &utf8,
                       unsigned long long &file_size, bool &truncated, std::string &err) {
    utf8.clear();
    file_size = 0;
    truncated = false;
    const std::string u8 = fs_utf8_from_wide(abs);
    if (u8.empty()) {
        err = "yol UTF-8'e cevrilemedi";
        return false;
    }
    // Dinamik yuk: uzun yollar icin \\?\ oneki (long_path_w) korunur; aksi halde
    // cok derin beceri yollari eskiden fread ile okunabilirken sessizce acilamazdi.
    const std::wstring open_path = long_path_w(abs);
    if (open_path.empty()) {
        err = "yol acilamadi: " + u8;
        return false;
    }
    HANDLE h = CreateFileW(open_path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT |
                               FILE_FLAG_SEQUENTIAL_SCAN,
                           NULL);
    if (h == INVALID_HANDLE_VALUE) {
        err = "dosya acilamadi: " + u8;
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        CloseHandle(h);
        err = "yol normal bir dosya degil: " + u8;
        return false;
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        // Denetimden sonra degistirilmis ya da dogrudan reparse: icerik okunmaz.
        CloseHandle(h);
        err = "dosya bir reparse (junction/symlink) noktasi: " + u8;
        return false;
    }
    file_size =
        ((unsigned long long)info.nFileSizeHigh << 32) | (unsigned long long)info.nFileSizeLow;
    std::string raw;
    char buf[8192];
    const size_t want = max_bytes + 4; // UTF-8 son dizisinin tamamlanmasi icin pay
    bool read_error = false;
    while (raw.size() < want) {
        const size_t room = want - raw.size();
        DWORD got = 0;
        if (!ReadFile(h, buf, (DWORD)(room < sizeof buf ? room : sizeof buf), &got, NULL)) {
            read_error = true;
            break;
        }
        if (got == 0)
            break;
        raw.append(buf, (size_t)got);
    }
    CloseHandle(h);
    if (read_error) {
        err = "dosya okunamadi: " + u8;
        return false;
    }
    if (raw.size() > max_bytes) {
        truncated = true;
        size_t cut = max_bytes;
        const bool utf16le =
            raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE;
        if (utf16le)
            cut &= ~(size_t)1; // UTF-16 kod birimi bolunmez
        raw.resize(cut);
        if (!utf16le)
            raw.resize(utf8_complete_len(raw));
    }
    FsEncoding enc = FS_ENC_UTF8;
    if (!fs_decode_text(raw, utf8, enc, err))
        return false;
    return true;
}

std::string last_component(const std::string &rel) {
    const size_t p = rel.find_last_of("/\\");
    return (p == std::string::npos) ? rel : rel.substr(p + 1);
}

std::string category_of(const std::string &rel) {
    const size_t p = rel.find('/');
    return (p == std::string::npos || p == 0) ? std::string() : rel.substr(0, p);
}

struct FoundSkill {
    std::wstring dir;
    std::string rel; // "apple/apple-notes"
    std::string name;
    std::string description;
    std::string category;
    std::string note;
};

struct ScanResult {
    std::vector<FoundSkill> skills;
    bool root_exists = false;
    bool truncated = false;
    std::string error; // bos = basarili
};

void record_skill(const std::wstring &dir, const std::string &rel, ScanResult &out) {
    bool reparse = true;
    std::string err;
    if (!reparse_under_root(dir, reparse, err))
        return; // fail-closed: denetlenemeyen klasor listelenmez
    if (reparse)
        return; // kategori/beceri klasoru junction/symlink: beceri olarak sunulmaz

    const std::wstring md = dir + L"\\SKILL.md";
    if (!reparse_under_root(md, reparse, err))
        return;
    if (reparse)
        return; // SKILL.md symlink/junction ya da ara reparse: listelenmez

    std::string text;
    unsigned long long size = 0;
    bool trunc = false;
    if (!read_text_limited(md, kScanBytes, text, size, trunc, err))
        return; // okunamayan SKILL.md listeye girmez (Hermes de atlar)

    const SkillMeta meta = skills_parse_skill_md(text);
    FoundSkill f;
    f.dir = dir;
    f.rel = rel;
    f.name = meta.name.empty() ? last_component(rel) : meta.name;
    f.name = skills_clip_text(f.name, kMaxNameBytes);
    f.description = skills_clip_text(meta.description, kMaxDescBytes);
    f.category = category_of(rel);
    f.note = meta.note;
    if (!f.name.empty())
        out.skills.push_back(f);
}

void walk_skills(const std::wstring &dir, const std::string &rel_prefix, int depth,
                 const ToolContext &ctx, ScanResult &out) {
    if (!out.error.empty())
        return;
    if (cancelled(ctx)) {
        out.error = "islem iptal edildi";
        return;
    }
    std::vector<FsDirEntry> entries;
    bool trunc = false;
    std::string err;
    if (!fs_list_directory(dir, kMaxDirEntries, entries, trunc, err, ctx.cancel_flag)) {
        if (cancelled(ctx)) {
            out.error = "islem iptal edildi";
            return;
        }
        return; // erisilemeyen alt klasor taramayi durdurmaz
    }
    if (trunc)
        out.truncated = true;

    bool has_skill_md = false;
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i].type == "file" && entries[i].name == "SKILL.md")
            has_skill_md = true;

    if (has_skill_md && !rel_prefix.empty())
        record_skill(dir, rel_prefix, out);

    if (depth >= kMaxDepth)
        return;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].type != "dir")
            continue;
        if (excluded_dir(entries[i].name))
            continue;
        if (has_skill_md && support_dir(entries[i].name))
            continue; // beceri paketinin destek klasorleri ayri beceri degildir
        const std::string child_rel =
            rel_prefix.empty() ? entries[i].name : rel_prefix + "/" + entries[i].name;
        const std::wstring child_dir = dir + L"\\" + fs_wide_from_utf8(entries[i].name);
        // R10-K04: reparse (junction/symlink/mount point) alt agaca hic girilmez.
        FsPathFlags child_flags;
        std::string child_err;
        if (!fs_check_reparse(child_dir, child_flags, child_err))
            continue; // denetlenemeyen alt klasor taranmaz (fail-closed)
        if (child_flags.target_reparse)
            continue;
        walk_skills(child_dir, child_rel, depth + 1, ctx, out);
    }
}

bool skill_less(const FoundSkill &a, const FoundSkill &b) {
    if (a.category != b.category)
        return a.category < b.category;
    if (a.name != b.name)
        return a.name < b.name;
    return a.rel < b.rel;
}

bool scan_skills(const ToolContext &ctx, ScanResult &out) {
    const std::wstring root = skills_root_w();
    if (root.empty()) {
        out.error = "RASAT_HOME ayarlanmadi (skills_set_home cagrilmali)";
        return false;
    }
    bool exists = false;
    bool is_dir = false;
    std::string err;
    if (!fs_path_exists(root, exists, is_dir, err)) {
        out.error = err;
        return false;
    }
    if (!exists || !is_dir)
        return true; // beceri klasoru yok: bos liste (hata degil)
    out.root_exists = true;
    walk_skills(root, std::string(), 0, ctx, out);
    if (!out.error.empty())
        return false;
    std::sort(out.skills.begin(), out.skills.end(), skill_less);
    return true;
}

std::vector<std::string> linked_files(const std::wstring &dir) {
    std::vector<std::string> out;
    const char *const dirs[] = {"references", "templates", "assets", "scripts"};
    for (size_t d = 0; d < sizeof dirs / sizeof dirs[0]; ++d) {
        const std::wstring sub = dir + L"\\" + fs_wide_from_utf8(dirs[d]);
        bool exists = false;
        bool is_dir = false;
        std::string err;
        if (!fs_path_exists(sub, exists, is_dir, err) || !exists || !is_dir)
            continue;
        // R10-U02: destek klasoru reparse ise icerigi listelenmez. Denetim
        // skills_root -> alt klasor araliginda yapilir (ust reparse yanlis
        // pozitif uretmez).
        bool sub_reparse = true;
        if (!reparse_under_root(sub, sub_reparse, err) || sub_reparse)
            continue;
        std::vector<FsDirEntry> entries;
        bool trunc = false;
        if (!fs_list_directory(sub, kMaxLinkedFiles, entries, trunc, err, 0))
            continue;
        for (size_t i = 0; i < entries.size() && out.size() < kMaxLinkedFiles; ++i) {
            if (entries[i].type != "file")
                continue;
            bool entry_reparse = true;
            std::string entry_err;
            const std::wstring file = sub + L"\\" + fs_wide_from_utf8(entries[i].name);
            if (!reparse_under_root(file, entry_reparse, entry_err) || entry_reparse)
                continue; // reparse dosya adi bile sizdirilmaz
            out.push_back(std::string(dirs[d]) + "/" + entries[i].name);
        }
    }
    return out;
}

// ---------------------------------------------------------------- argumanlar

bool parse_args(const std::string &args_json, cJSON *&root, std::string &err) {
    root = 0;
    if (json_has_nul_escape(args_json)) {
        err = "argumanlarda NUL ya da gecersiz u-kacisi var; reddedildi";
        return false;
    }
    if (args_json.empty()) {
        root = cJSON_CreateObject();
        if (!root) {
            err = "bellek yetersiz";
            return false;
        }
        return true;
    }
    root = cJSON_Parse(args_json.c_str());
    if (!root) {
        err = "gecersiz JSON argumani";
        return false;
    }
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        root = 0;
        err = "argumanlar JSON nesnesi olmali";
        return false;
    }
    return true;
}

bool opt_string(cJSON *root, const char *key, std::string &out, bool &present, std::string &err) {
    present = false;
    cJSON *it = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!it)
        return true;
    if (!cJSON_IsString(it) || !it->valuestring) {
        err = std::string("\"") + key + "\" alani (string) olmali";
        return false;
    }
    out = it->valuestring;
    present = true;
    return true;
}

// ---------------------------------------------------------------- listeleme

std::string list_json(const std::vector<const FoundSkill *> &rows, size_t n,
                      const std::vector<std::string> &categories, bool truncated,
                      const std::string &dir_u8) {
    cJSON *o = cJSON_CreateObject();
    if (!o)
        return oom_result();
    cJSON_AddBoolToObject(o, "ok", 1);
    cJSON_AddStringToObject(o, "dir", dir_u8.c_str());
    cJSON *arr = cJSON_AddArrayToObject(o, "skills");
    if (!arr) {
        cJSON_Delete(o);
        return oom_result();
    }
    for (size_t i = 0; i < n; ++i) {
        cJSON *e = cJSON_CreateObject();
        if (!e)
            break;
        cJSON_AddStringToObject(e, "name", rows[i]->name.c_str());
        cJSON_AddStringToObject(e, "description", rows[i]->description.c_str());
        if (!rows[i]->category.empty())
            cJSON_AddStringToObject(e, "category", rows[i]->category.c_str());
        cJSON_AddStringToObject(e, "path", rows[i]->rel.c_str());
        if (!rows[i]->note.empty())
            cJSON_AddStringToObject(e, "note", rows[i]->note.c_str());
        cJSON_AddItemToArray(arr, e);
    }
    cJSON_AddNumberToObject(o, "count", (double)n);
    cJSON_AddBoolToObject(o, "truncated", (truncated || n < rows.size()) ? 1 : 0);
    cJSON *cats = cJSON_AddArrayToObject(o, "categories");
    if (cats) {
        for (size_t i = 0; i < categories.size(); ++i) {
            cJSON *c = cJSON_CreateString(categories[i].c_str());
            if (!c)
                break;
            cJSON_AddItemToArray(cats, c);
        }
    }
    return json_take(o);
}

std::string list_impl(const std::string &args_json, const ToolContext &ctx) {
    cJSON *root = 0;
    std::string err;
    if (!parse_args(args_json, root, err))
        return json_error(err);
    std::string category;
    bool has_category = false;
    const bool okarg = opt_string(root, "category", category, has_category, err);
    cJSON_Delete(root);
    if (!okarg)
        return json_error(err);
    if (category.size() > kMaxRelBytes)
        return json_error("\"category\" cok uzun");

    ScanResult scan;
    if (!scan_skills(ctx, scan))
        return json_error(scan.error);

    std::vector<const FoundSkill *> rows;
    rows.reserve(scan.skills.size());
    std::vector<std::string> categories;
    for (size_t i = 0; i < scan.skills.size(); ++i) {
        const FoundSkill &s = scan.skills[i];
        if (has_category && s.category != category)
            continue;
        rows.push_back(&s);
        bool seen = false;
        for (size_t k = 0; k < categories.size(); ++k)
            if (categories[k] == s.category)
                seen = true;
        if (!seen && !s.category.empty())
            categories.push_back(s.category);
    }
    std::sort(categories.begin(), categories.end());

    const std::wstring root_w = skills_root_w();
    const std::string dir_u8 = fs_utf8_from_wide(root_w);
    const size_t budget = output_budget(ctx);

    std::string json = list_json(rows, rows.size(), categories, scan.truncated, dir_u8);
    if (json.size() <= budget)
        return json;

    // Butce: metadata (dir/kategoriler) her zaman kalir, satirlar ikili aramayla azalir.
    size_t lo = 0;
    size_t hi = rows.size();
    std::string best = list_json(rows, 0, categories, true, dir_u8);
    while (lo < hi) {
        const size_t mid = lo + (hi - lo + 1) / 2;
        std::string cand = list_json(rows, mid, categories, true, dir_u8);
        if (cand.size() <= budget) {
            lo = mid;
            best.swap(cand);
        } else {
            hi = mid - 1;
        }
    }
    return best;
}

// ---------------------------------------------------------------- goruntuleme

bool find_skill(const std::string &name, const ScanResult &scan, const FoundSkill *&chosen,
                std::string &err) {
    chosen = 0;
    const std::string want = lower_ascii(name);
    std::vector<const FoundSkill *> hits;
    for (size_t i = 0; i < scan.skills.size(); ++i)
        if (lower_ascii(scan.skills[i].rel) == want)
            hits.push_back(&scan.skills[i]);
    if (hits.empty()) {
        for (size_t i = 0; i < scan.skills.size(); ++i) {
            const FoundSkill &s = scan.skills[i];
            if (s.name == name || lower_ascii(last_component(s.rel)) == want)
                hits.push_back(&s);
        }
    }
    if (hits.empty()) {
        std::string avail;
        for (size_t i = 0; i < scan.skills.size() && i < 20; ++i) {
            if (i)
                avail += ", ";
            avail += scan.skills[i].name;
        }
        err = "beceri bulunamadi: " + name;
        if (!avail.empty())
            err += " (mevcut: " + avail + ")";
        if (!scan.root_exists)
            err += " (beceri klasoru yok: " + fs_utf8_from_wide(skills_root_w()) + ")";
        return false;
    }
    if (hits.size() > 1) {
        err = "beceri adi belirsiz: " + name + " (";
        for (size_t i = 0; i < hits.size() && i < 10; ++i) {
            if (i)
                err += ", ";
            err += hits[i]->rel;
        }
        if (hits.size() > 10)
            err += ", ...";
        err += "); tam goreli yolu kullanin";
        return false;
    }
    chosen = hits[0];
    return true;
}

std::string view_impl(const std::string &args_json, const ToolContext &ctx) {
    cJSON *root = 0;
    std::string err;
    if (!parse_args(args_json, root, err))
        return json_error(err);
    std::string name;
    bool has_name = false;
    std::string file_path;
    bool has_file = false;
    bool ok = opt_string(root, "name", name, has_name, err);
    if (ok)
        ok = opt_string(root, "file_path", file_path, has_file, err);
    cJSON_Delete(root);
    if (!ok)
        return json_error(err);
    if (!has_name || name.empty())
        return json_error("\"name\" alani (string) gerekli");
    if (!check_rel_path(name, "name", err))
        return json_error(err);
    if (has_file && file_path.empty())
        return json_error("\"file_path\" bos olamaz");

    ScanResult scan;
    if (!scan_skills(ctx, scan))
        return json_error(scan.error);
    const FoundSkill *skill = 0;
    if (!find_skill(name, scan, skill, err))
        return json_error(err);

    // R10-K04 Escape B: denetim skills_root -> hedef araliginda yapilir. Ust
    // klasordeki mesru reparse noktasi ic denetimi KAPATMAZ; kategori/beceri
    // klasorundeki her reparse noktasi kesin reddedilir.
    bool dir_reparse = true;
    if (!reparse_under_root(skill->dir, dir_reparse, err))
        return json_error(err);
    if (dir_reparse)
        return json_error("beceri klasoru skills kokune gore reparse point iceriyor; reddedildi: " +
                          skill->rel);

    const size_t budget = output_budget(ctx);
    const size_t cbudget = content_budget(budget);

    if (has_file) {
        if (!check_rel_path(file_path, "file_path", err))
            return json_error(err);
        const std::wstring target = join_w(skill->dir, file_path);
        if (target.empty())
            return json_error("file_path cozulemedi");
        if (!under_dir(target, skill->dir))
            return json_error("file_path beceri klasoru disina cikiyor; reddedildi");

        bool file_reparse = true;
        if (!reparse_under_root(target, file_reparse, err))
            return json_error(err);
        if (file_reparse)
            return json_error("file_path reparse point'tan geciyor; reddedildi: " + file_path);

        bool exists = false;
        bool is_dir = false;
        if (!fs_path_exists(target, exists, is_dir, err))
            return json_error(err);
        if (!exists || is_dir) {
            cJSON *o = cJSON_CreateObject();
            if (!o)
                return oom_result();
            std::string msg = "bagli dosya bulunamadi: " + file_path;
            if (is_dir)
                msg = "file_path bir dosya degil (klasor): " + file_path;
            cJSON_AddBoolToObject(o, "ok", 0);
            cJSON_AddStringToObject(o, "error", msg.c_str());
            const std::vector<std::string> files = linked_files(skill->dir);
            cJSON *arr = cJSON_AddArrayToObject(o, "available_files");
            if (arr) {
                for (size_t i = 0; i < files.size(); ++i) {
                    cJSON *it = cJSON_CreateString(files[i].c_str());
                    if (!it)
                        break;
                    cJSON_AddItemToArray(arr, it);
                }
            }
            return json_take(o);
        }

        std::string text;
        unsigned long long size = 0;
        bool truncated = false;
        if (!read_text_limited(target, kMaxSkillBytes, text, size, truncated, err))
            return json_error(err);
        if (text.size() > cbudget) {
            text = utf8_truncate(text, cbudget);
            truncated = true;
        }
        cJSON *o = cJSON_CreateObject();
        if (!o)
            return oom_result();
        cJSON_AddBoolToObject(o, "ok", 1);
        cJSON_AddStringToObject(o, "name", skill->name.c_str());
        cJSON_AddStringToObject(o, "file", file_path.c_str());
        cJSON_AddStringToObject(o, "path", skill->rel.c_str());
        cJSON_AddNumberToObject(o, "bytes", (double)size);
        cJSON_AddBoolToObject(o, "truncated", truncated ? 1 : 0);
        cJSON_AddStringToObject(o, "content", text.c_str());
        return json_take(o);
    }

    std::string text;
    unsigned long long size = 0;
    bool truncated = false;
    const std::wstring md = skill->dir + L"\\SKILL.md";
    bool md_reparse = true;
    if (!reparse_under_root(md, md_reparse, err))
        return json_error(err);
    if (md_reparse)
        return json_error("SKILL.md reparse point'tan geciyor; reddedildi: " + skill->rel);
    if (!read_text_limited(md, kMaxSkillBytes, text, size, truncated, err))
        return json_error(err);

    const SkillMeta meta = skills_parse_skill_md(text);
    std::string content = text;
    if (content.size() > cbudget) {
        content = utf8_truncate(content, cbudget);
        truncated = true;
    }

    cJSON *o = cJSON_CreateObject();
    if (!o)
        return oom_result();
    cJSON_AddBoolToObject(o, "ok", 1);
    const std::string out_name =
        meta.name.empty() ? skill->name : skills_clip_text(meta.name, kMaxNameBytes);
    cJSON_AddStringToObject(o, "name", out_name.c_str());
    cJSON_AddStringToObject(o, "description",
                            skills_clip_text(meta.description, kMaxDescBytes).c_str());
    if (!skill->category.empty())
        cJSON_AddStringToObject(o, "category", skill->category.c_str());
    cJSON_AddStringToObject(o, "path", skill->rel.c_str());
    cJSON_AddNumberToObject(o, "bytes", (double)size);
    cJSON_AddBoolToObject(o, "truncated", truncated ? 1 : 0);

    const std::vector<std::string> files = linked_files(skill->dir);
    if (!files.empty()) {
        cJSON *arr = cJSON_AddArrayToObject(o, "linked_files");
        if (arr) {
            for (size_t i = 0; i < files.size(); ++i) {
                cJSON *it = cJSON_CreateString(files[i].c_str());
                if (!it)
                    break;
                cJSON_AddItemToArray(arr, it);
            }
        }
    }
    std::string note = meta.note;
    if (truncated) {
        if (!note.empty())
            note += "; ";
        note += "icerik kirpildi (256 KB ya da cikti butcesi siniri)";
    }
    if (!note.empty())
        cJSON_AddStringToObject(o, "note", note.c_str());
    cJSON_AddStringToObject(o, "content", content.c_str());
    return json_take(o);
}

} // namespace

void skills_set_home(const std::string &home_utf8) {
    std::string clean = home_utf8;
    while (!clean.empty() && (clean[clean.size() - 1] == '\\' || clean[clean.size() - 1] == '/'))
        clean.erase(clean.size() - 1);
    EnterCriticalSection(&g_home_rt.cs);
    g_home_rt.home = clean;
    LeaveCriticalSection(&g_home_rt.cs);
}

std::string skills_root_dir() {
    const std::wstring root = skills_root_w();
    return root.empty() ? std::string() : fs_utf8_from_wide(root);
}

std::string skills_prompt_index(size_t max_bytes) {
    try {
        ToolContext ctx;
        ScanResult scan;
        if (!scan_skills(ctx, scan))
            return std::string();
        std::vector<SkillEntry> entries;
        entries.reserve(scan.skills.size());
        for (size_t i = 0; i < scan.skills.size(); ++i) {
            SkillEntry e;
            e.name = scan.skills[i].name;
            e.description = scan.skills[i].description;
            e.category = scan.skills[i].category;
            e.path = scan.skills[i].rel;
            entries.push_back(e);
        }
        return skills_index_text(entries, max_bytes);
    } catch (...) {
        return std::string();
    }
}

std::string skills_list_tool(const std::string &args_json, const ToolContext &ctx) {
    try {
        return list_impl(args_json, ctx);
    } catch (const std::bad_alloc &) {
        return oom_result();
    } catch (...) {
        return internal_result();
    }
}

std::string skill_view_tool(const std::string &args_json, const ToolContext &ctx) {
    try {
        return view_impl(args_json, ctx);
    } catch (const std::bad_alloc &) {
        return oom_result();
    } catch (...) {
        return internal_result();
    }
}

} // namespace rasat
