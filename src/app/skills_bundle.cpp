// Rasat Agent — hazir beceri (bundled skills) senkronu. Ayrintili sozlesme:
// src/app/skills_bundle.h. Kural kaynagi: Hermes Agent v0.23.6 tools/skills_sync.py
// (.bundled_manifest + "ad:hash" + icerik hash'i; kullanici kopyasi ezilmez).
//
// Platformdan bagimsizlik: <windows.h> yok, tum disk isi platform/fs_win32.cpp
// uzerinden. Yazma guvenligi fs_write_file_atomic'te (reparse reddi, atomik tasima),
// okuma fs_read_file_checked'te (reparse + hard link reddi, boyut tavani).
#include "app/skills_bundle.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "core/i18n.h"
#include "core/skills.h"
#include "platform/fs_win32.h"
#include "platform/winenv.h"

namespace rasat {
namespace {

const size_t kMaxFileBytes = 1024 * 1024;       // tek dosya tavani (sozlesme: 1 MB)
const size_t kMaxTotalBytes = 20 * 1024 * 1024; // toplam tavan (sozlesme: 20 MB)
const size_t kMaxManifestBytes = 512 * 1024;    // .bundled_manifest tavani
const size_t kScanMetaBytes = 4096;             // SKILL.md on yuzu icin okuma
const size_t kMaxEntries = 2048;                // tek klasor girdisi
const int kMaxDepth = 8;                        // agac derinligi
const size_t kMaxNameBytes = 64;                // manifest adi (Hermes MAX_NAME_LENGTH)
const char kManifestName[] = ".bundled_manifest";

// ---------------------------------------------------------------- kucuk yardimcilar

bool is_sep(char c) { return c == '\\' || c == '/'; }

std::string trimmed(const std::string &s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n'))
        ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n'))
        --e;
    return s.substr(b, e - b);
}

std::string strip_trailing_sep(std::string s) {
    while (!s.empty() && is_sep(s[s.size() - 1]))
        s.erase(s.size() - 1);
    return s;
}

// Karsilastirma icin yol normalizasyonu: ayirici birlestirme, '.'/'..' daraltma,
// kucuk harf. Yalniz "kaynak == hedef" hizli cikisinda kullanilir (guvenlik kapisi
// degildir; yanlis eslesme yalnizca gereksiz kopyayi engeller).
std::string normalized_for_compare(const std::string &path) {
    std::vector<std::string> comps;
    std::string cur;
    const std::string p = strip_trailing_sep(path);
    for (size_t i = 0; i <= p.size(); ++i) {
        const bool end = i == p.size();
        if (!end && !is_sep(p[i])) {
            char c = p[i];
            if (c >= 'A' && c <= 'Z')
                c = (char)(c - 'A' + 'a');
            cur += c;
            continue;
        }
        if (cur.empty()) {
            // kok ayirici / tekrar eden ayirici: bilesen yok
        } else if (cur == ".") {
            // yok say
        } else if (cur == "..") {
            if (!comps.empty() && comps.back() != "..")
                comps.pop_back();
            else
                comps.push_back(cur);
        } else {
            comps.push_back(cur);
        }
        cur.clear();
    }
    std::string out;
    for (size_t i = 0; i < comps.size(); ++i) {
        if (i)
            out += "\\";
        out += comps[i];
    }
    return out;
}

// Manifest anahtari / beceri adi olarak guvenli mi? (yol degildir; yine de kati tutulur)
bool safe_name(const std::string &name) {
    if (name.empty() || name.size() > kMaxNameBytes)
        return false;
    if (name == "." || name == "..")
        return false;
    if (name[name.size() - 1] == '.' || name[name.size() - 1] == ' ')
        return false;
    for (size_t i = 0; i < name.size(); ++i) {
        const unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c == 0x7F)
            return false;
        if (c == ':' || c == '\\' || c == '/' || c == '<' || c == '>' || c == '"' || c == '|' ||
            c == '?' || c == '*')
            return false;
    }
    return true;
}

// fs_list_directory'den gelen ad: bilesen olarak guvenli mi? ('..' ve ayirici yok)
bool safe_component(const std::string &name) {
    if (name.empty() || name.size() > 200 || name == "." || name == "..")
        return false;
    if (name[name.size() - 1] == ' ' || name[name.size() - 1] == '.')
        return false;
    for (size_t i = 0; i < name.size(); ++i) {
        const unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c == 0x7F)
            return false;
        if (c == ':' || c == '\\' || c == '/' || c == '<' || c == '>' || c == '"' || c == '|' ||
            c == '?' || c == '*')
            return false;
    }
    return true;
}

// Beceri agacinda taranmayan klasorler (skills_tools.cpp ile ayni politika).
bool excluded_dir(const std::string &name) {
    return name == ".git" || name == ".github" || name == ".hub" || name == ".archive" ||
           name == ".curator_backups" || name == ".locks" || name == ".hermes-dist" ||
           name == ".venv" || name == "venv" || name == "node_modules" ||
           name == "site-packages" || name == "__pycache__" || name == ".tox" || name == ".nox" ||
           name == ".pytest_cache" || name == ".mypy_cache" || name == ".ruff_cache";
}

std::string last_component(const std::string &rel) {
    const size_t p = rel.find_last_of('/');
    return p == std::string::npos ? rel : rel.substr(p + 1);
}

std::string decimal(unsigned long long v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%llu", v);
    return std::string(buf);
}

std::string hex16(unsigned long long v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%016llx", v);
    return std::string(buf);
}

bool is_hex(const std::string &s) {
    if (s.empty() || s.size() > 64)
        return false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    }
    return true;
}

// ---------------------------------------------------------------- hash

void fnv_bytes(unsigned long long &h, const void *data, size_t n) {
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < n; ++i) {
        h ^= (unsigned long long)p[i];
        h *= 1099511628211ULL;
    }
}

struct TreeFile {
    std::string rel;                 // beceri klasorune goreli, '/' ayirici
    unsigned long long size = 0;     // listeleme sirasindaki boyut (sinir denetimi icin)
};

bool rel_less(const TreeFile &a, const TreeFile &b) { return a.rel < b.rel; }

// Beceri klasoru altindaki tum dosyalari toplar (sirali). base: guven capasi
// (bundle koku ya da skills koku -> fs_check_reparse_between ile ust mesru reparse
// noktalari yanlis pozitif uretmez). Reparse/guvensiz ad -> fail-closed hata.
bool collect_tree(const std::wstring &dir, const std::wstring &base, const std::string &prefix,
                  int depth, std::vector<TreeFile> &out, std::string &err) {
    std::vector<FsDirEntry> entries;
    bool truncated = false;
    std::string lerr;
    if (!fs_list_directory(dir, kMaxEntries, entries, truncated, lerr, 0)) {
        err = lerr.empty() ? L("folder could not be listed", "klasor listelenemedi") : lerr;
        return false;
    }
    if (truncated) {
        err = L("folder entry limit exceeded", "klasor girdi siniri asildi");
        return false;
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        if (!safe_component(entries[i].name)) {
            err = L("unsafe file name: ", "guvensiz dosya adi: ") + entries[i].name;
            return false;
        }
        const std::wstring child = dir + L"\\" + fs_wide_from_utf8(entries[i].name);
        bool reparse = true;
        std::string rerr;
        if (!fs_check_reparse_between(base, child, reparse, rerr)) {
            err = rerr.empty() ? L("reparse check could not be performed", "reparse denetimi yapilamadi") : rerr;
            return false;
        }
        if (reparse) {
            err = L("reparse point (junction/symlink): ", "reparse (junction/symlink) noktasi: ") + entries[i].name;
            return false;
        }
        const std::string rel =
            prefix.empty() ? entries[i].name : prefix + "/" + entries[i].name;
        if (entries[i].type == "dir") {
            if (excluded_dir(entries[i].name))
                continue;
            if (depth + 1 > kMaxDepth) {
                err = L("folder depth limit exceeded: ", "klasor derinligi siniri asildi: ") + rel;
                return false;
            }
            if (!collect_tree(child, base, rel, depth + 1, out, err))
                return false;
        } else if (entries[i].type == "file") {
            TreeFile f;
            f.rel = rel;
            f.size = entries[i].size;
            out.push_back(f);
        }
    }
    return true;
}

// Beceri agacinin kimligi: sirali goreli yollar + boyut + ham baytlar (FNV-1a 64).
// Ham bayt okunur (kodlama cozulmez): kopya birebir ayni baytlari tasir.
bool hash_tree(const std::wstring &dir, const std::wstring &base, std::string &hex,
               std::string &err) {
    hex.clear();
    std::vector<TreeFile> files;
    if (!collect_tree(dir, base, std::string(), 0, files, err))
        return false;
    std::sort(files.begin(), files.end(), rel_less);
    unsigned long long h = 1469598103934665603ULL;
    for (size_t i = 0; i < files.size(); ++i) {
        std::string data;
        std::string rerr;
        bool too_large = false;
        const std::wstring path = dir + L"\\" + fs_wide_from_utf8(files[i].rel);
        if (!fs_read_file_checked(path, kMaxFileBytes, data, rerr, &too_large)) {
            err = (too_large ? L("file exceeds the 1 MB limit: ", "dosya 1 MB sinirini asiyor: ") : L("file could not be read: ", "dosya okunamadi: ")) +
                  files[i].rel;
            return false;
        }
        fnv_bytes(h, files[i].rel.data(), files[i].rel.size());
        const char nul = 0;
        fnv_bytes(h, &nul, 1);
        const std::string size_text = decimal((unsigned long long)data.size());
        fnv_bytes(h, size_text.data(), size_text.size());
        fnv_bytes(h, &nul, 1);
        if (!data.empty())
            fnv_bytes(h, data.data(), data.size());
    }
    hex = hex16(h);
    return true;
}

// ---------------------------------------------------------------- kopyalama

// Beceriyi hedefe yazar. Once TUM dosyalar denetlenir (tek dosya 1 MB, toplam 20 MB,
// guvensiz ad) — boyut/denetim hatasinda HICBIR dosya yazilmaz (yarim beceri olmaz).
// Her hedef dosya icin skills koku -> hedef araliginda reparse denetimi yapilir.
bool copy_tree(const std::wstring &src_dir, const std::wstring &dst_dir,
               const std::wstring &bundle_base, const std::wstring &dest_base, size_t &total,
               std::string &err) {
    std::vector<TreeFile> files;
    if (!collect_tree(src_dir, bundle_base, std::string(), 0, files, err))
        return false;
    std::sort(files.begin(), files.end(), rel_less);

    size_t need = 0;
    for (size_t i = 0; i < files.size(); ++i) {
        if (files[i].size > kMaxFileBytes) {
            err = L("file exceeds the 1 MB limit: ", "dosya 1 MB sinirini asiyor: ") + files[i].rel;
            return false;
        }
        need += (size_t)files[i].size;
        if (need > kMaxTotalBytes || total + need > kMaxTotalBytes) {
            err = L("total 20 MB limit exceeded (file: ", "toplam 20 MB siniri asildi (dosya: ") + files[i].rel + ")";
            return false;
        }
    }

    for (size_t i = 0; i < files.size(); ++i) {
        std::string data;
        std::string rerr;
        bool too_large = false;
        const std::wstring src = src_dir + L"\\" + fs_wide_from_utf8(files[i].rel);
        if (!fs_read_file_checked(src, kMaxFileBytes, data, rerr, &too_large)) {
            err = (too_large ? L("file exceeds the 1 MB limit: ", "dosya 1 MB sinirini asiyor: ") : L("bundle file could not be read: ", "paket dosyasi okunamadi: ")) +
                  files[i].rel;
            return false;
        }
        const std::wstring target = dst_dir + L"\\" + fs_wide_from_utf8(files[i].rel);
        bool reparse = true;
        std::string perr;
        if (!fs_check_reparse_between(dest_base, target, reparse, perr)) {
            err = perr.empty() ? L("target path could not be checked", "hedef yol denetlenemedi") : perr;
            return false;
        }
        if (reparse) {
            err = L("target path goes through a reparse point (junction/symlink): ", "hedef reparse (junction/symlink) noktasindan geciyor: ") + files[i].rel;
            return false;
        }
        unsigned long long written = 0;
        if (!fs_write_file_atomic(target, data, written, rerr)) {
            err = rerr.empty() ? L("file could not be written: ", "dosya yazilamadi: ") + files[i].rel : rerr;
            return false;
        }
        total += (size_t)written;
    }
    return true;
}

// ---------------------------------------------------------------- manifest

struct ManifestEntry {
    std::string name;
    std::string hash; // bos = v1 kaydi (hash yok; ilk senkronda taban cizilir)
};

bool manifest_less(const ManifestEntry &a, const ManifestEntry &b) { return a.name < b.name; }

std::string manifest_text(const std::vector<ManifestEntry> &entries) {
    std::vector<ManifestEntry> sorted = entries;
    std::sort(sorted.begin(), sorted.end(), manifest_less);
    std::string out;
    for (size_t i = 0; i < sorted.size(); ++i)
        out += sorted[i].name + ":" + sorted[i].hash + "\n";
    return out;
}

// Bozuk/okunamayan manifest islem hatasi DEGILDIR: bos kabul edilir (var olan
// beceriler "kullanici becerisi" sayilir -> korunur; eksikler kurulur).
void read_manifest(const std::wstring &path, std::vector<ManifestEntry> &out, bool &exists,
                   std::string &raw) {
    out.clear();
    exists = false;
    raw.clear();
    bool path_exists_flag = false;
    bool is_dir = false;
    std::string perr;
    if (fs_path_exists(path, path_exists_flag, is_dir, perr) && path_exists_flag && !is_dir)
        exists = true;
    if (!exists)
        return;
    std::string data;
    std::string rerr;
    bool too_large = false;
    if (!fs_read_file_checked(path, kMaxManifestBytes, data, rerr, &too_large))
        return; // okunamaz (reparse/hard link/bozuk): bos kabul
    raw = data;
    size_t start = 0;
    while (start <= data.size()) {
        size_t nl = data.find('\n', start);
        if (nl == std::string::npos)
            nl = data.size();
        std::string line = trimmed(data.substr(start, nl - start));
        if (start == 0 && line.size() >= 3 && (unsigned char)line[0] == 0xEF &&
            (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF)
            line = trimmed(line.substr(3)); // UTF-8 BOM
        if (!line.empty() && line[0] != '#') {
            const size_t colon = line.find(':');
            std::string name = colon == std::string::npos ? line : trimmed(line.substr(0, colon));
            std::string hash = colon == std::string::npos ? std::string() : trimmed(line.substr(colon + 1));
            if (!is_hex(hash))
                hash.clear(); // bozuk hash -> v1 gibi davran (taban cizme yolu)
            if (safe_name(name)) {
                bool seen = false;
                for (size_t i = 0; i < out.size(); ++i)
                    if (out[i].name == name)
                        seen = true;
                if (!seen) {
                    ManifestEntry e;
                    e.name = name;
                    e.hash = hash;
                    out.push_back(e);
                }
            }
        }
        if (nl == data.size())
            break;
        start = nl + 1;
    }
}

const std::string *find_origin(const std::vector<ManifestEntry> &entries, const std::string &name) {
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i].name == name)
            return &entries[i].hash;
    return 0;
}

void set_origin(std::vector<ManifestEntry> &entries, const std::string &name,
                const std::string &hash) {
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].name == name) {
            entries[i].hash = hash;
            return;
        }
    }
    ManifestEntry e;
    e.name = name;
    e.hash = hash;
    entries.push_back(e);
}

// ---------------------------------------------------------------- kesif

struct BundledSkill {
    std::string rel;  // bundle kokune goreli ("creative/humanizer")
    std::string name; // frontmatter name (guvenli degilse klasor adi)
    std::wstring dir;
};

std::string read_skill_name(const std::wstring &md_path, const std::string &fallback) {
    std::string text;
    std::string err;
    bool too_large = false;
    if (!fs_read_file_checked(md_path, kScanMetaBytes, text, err, &too_large))
        return fallback;
    const SkillMeta meta = skills_parse_skill_md(text);
    const std::string name = meta.name.empty() ? fallback : meta.name;
    return skills_clip_text(name, kMaxNameBytes);
}

bool has_skill_md(const std::vector<FsDirEntry> &entries) {
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i].type == "file" && entries[i].name == "SKILL.md")
            return true;
    return false;
}

// Bundle agacini tarar: SKILL.md iceren her klasor bir beceridir; beceri
// klasorunun altina (references/templates/...) ayrica inilmez.
void discover(const std::wstring &bundle_base, const std::wstring &dir, const std::string &prefix,
              int depth, std::vector<BundledSkill> &out) {
    std::vector<FsDirEntry> entries;
    bool truncated = false;
    std::string err;
    if (!fs_list_directory(dir, kMaxEntries, entries, truncated, err, 0))
        return;
    if (!prefix.empty() && has_skill_md(entries)) {
        BundledSkill s;
        s.rel = prefix;
        s.name = read_skill_name(dir + L"\\SKILL.md", last_component(prefix));
        s.dir = dir;
        out.push_back(s);
        return;
    }
    if (depth >= kMaxDepth)
        return;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].type != "dir")
            continue;
        if (!safe_component(entries[i].name) || excluded_dir(entries[i].name))
            continue;
        const std::wstring child = dir + L"\\" + fs_wide_from_utf8(entries[i].name);
        bool reparse = true;
        std::string rerr;
        if (!fs_check_reparse_between(bundle_base, child, reparse, rerr) || reparse)
            continue; // reparse alt agaca girilmez (fail-closed)
        const std::string rel =
            prefix.empty() ? entries[i].name : prefix + "/" + entries[i].name;
        discover(bundle_base, child, rel, depth + 1, out);
    }
}

bool skill_less(const BundledSkill &a, const BundledSkill &b) { return a.rel < b.rel; }

} // namespace

const char *skills_bundle_state_text(SkillsBundleState state, bool dry_run) {
    switch (state) {
    case SB_STATE_INSTALLED:
        return dry_run ? L("will be installed", "kurulacak") : L("installed", "kuruldu");
    case SB_STATE_UPDATED:
        return dry_run ? L("will be updated", "guncellenecek") : L("updated", "guncellendi");
    case SB_STATE_CURRENT:
        return L("up to date", "guncel");
    case SB_STATE_KEPT_MODIFIED:
        return L("kept (modified)", "korundu (degistirilmis)");
    case SB_STATE_KEPT_USER:
        return L("kept (user skill)", "korundu (kullanici becerisi)");
    case SB_STATE_USER_DELETED:
        return L("deleted by user", "kullanici sildi");
    case SB_STATE_ERROR:
        return L("error", "hata");
    case SB_STATE_UNKNOWN:
        break;
    }
    return L("unknown", "bilinmiyor");
}

SkillsBundleResult skills_bundle_sync_from(const std::string &bundle_dir_utf8,
                                           const std::string &home_utf8, bool dry_run) {
    SkillsBundleResult r;
    r.dry_run = dry_run;
    const std::string bundle = strip_trailing_sep(trimmed(bundle_dir_utf8));
    const std::string home = strip_trailing_sep(trimmed(home_utf8));
    r.bundle_dir = bundle;
    if (home.empty()) {
        r.error = L("RASAT_HOME is empty; bundled skills were not synced", "RASAT_HOME bos; hazir beceriler senkronlanmadi");
        r.notes.push_back(r.error);
        return r;
    }
    r.skills_dir = home + "\\skills";
    if (bundle.empty()) {
        r.error = L("no bundled skill folder was specified", "hazir beceri klasoru belirtilmedi");
        return r;
    }
    // Release yerlesimi: bundle = <exe>\skills = RASAT_HOME\skills. Kendine kopyalama yok.
    if (normalized_for_compare(bundle) == normalized_for_compare(r.skills_dir)) {
        r.bundle_found = true;
        r.same_dir = true;
        return r;
    }

    const std::wstring bundle_w = fs_wide_from_utf8(bundle);
    const std::wstring skills_root_w = fs_wide_from_utf8(r.skills_dir);
    if (bundle_w.empty() || skills_root_w.empty()) {
        r.error = L("path could not be converted from UTF-8 to UTF-16", "yol UTF-8 -> UTF-16 cevrilemedi");
        r.notes.push_back(L("bundled skills: ", "hazir beceriler: ") + r.error);
        return r;
    }
    bool exists = false;
    bool is_dir = false;
    std::string perr;
    if (!fs_path_exists(bundle_w, exists, is_dir, perr)) {
        r.error = perr.empty() ? L("bundled skill folder could not be checked", "hazir beceri klasoru denetlenemedi") : perr;
        r.notes.push_back(L("bundled skills: ", "hazir beceriler: ") + r.error);
        return r;
    }
    if (!exists || !is_dir)
        return r; // paket yok: sessiz (gelistirme derlemesi)
    r.bundle_found = true;

    const std::wstring manifest_path = skills_root_w + L"\\" + fs_wide_from_utf8(kManifestName);
    std::vector<ManifestEntry> manifest;
    bool manifest_exists = false;
    std::string manifest_raw;
    read_manifest(manifest_path, manifest, manifest_exists, manifest_raw);

    std::vector<BundledSkill> skills;
    discover(bundle_w, bundle_w, std::string(), 0, skills);
    std::sort(skills.begin(), skills.end(), skill_less);

    size_t total = 0;
    std::vector<std::string> seen_names;
    for (size_t i = 0; i < skills.size(); ++i) {
        SkillsBundleItem item;
        item.rel = skills[i].rel;
        item.name = skills[i].name;
        if (!safe_name(item.name))
            item.name = last_component(item.rel);

        bool dup = false;
        for (size_t k = 0; k < seen_names.size(); ++k)
            if (seen_names[k] == item.name)
                dup = true;
        if (dup) {
            item.state = SB_STATE_ERROR;
            item.note = L("second skill with the same name; first entry used", "ayni adli ikinci beceri; ilk kayit kullanildi");
            ++r.failed;
            r.items.push_back(item);
            continue;
        }
        seen_names.push_back(item.name);

        std::string bundle_hash;
        std::string herr;
        if (!hash_tree(skills[i].dir, bundle_w, bundle_hash, herr)) {
            item.state = SB_STATE_ERROR;
            item.note = L("bundle could not be read: ", "paket okunamadi: ") + herr;
            ++r.failed;
            r.items.push_back(item);
            continue;
        }

        const std::wstring dest = skills_root_w + L"\\" + fs_wide_from_utf8(skills[i].rel);
        bool dest_exists = false;
        bool dest_is_dir = false;
        std::string derr;
        if (!fs_path_exists(dest, dest_exists, dest_is_dir, derr)) {
            item.state = SB_STATE_ERROR;
            item.note = derr.empty() ? L("target path could not be checked", "hedef yol denetlenemedi") : derr;
            ++r.failed;
            r.items.push_back(item);
            continue;
        }
        const std::string *origin = find_origin(manifest, item.name);

        if (!dest_exists && origin != 0) {
            // Kullanici sildi: geri eklenmez (Hermes ile ayni).
            item.state = SB_STATE_USER_DELETED;
            ++r.deleted;
            r.items.push_back(item);
            continue;
        }
        if (dest_exists && !dest_is_dir) {
            item.state = SB_STATE_ERROR;
            item.note = L("a file with the same name exists at the target (a skill folder was expected)", "hedefte ayni adli dosya var (beceri klasoru bekleniyordu)");
            ++r.failed;
            r.items.push_back(item);
            continue;
        }

        if (!dest_exists) {
            if (dry_run) {
                item.state = SB_STATE_INSTALLED;
            } else {
                std::string cerr;
                if (!copy_tree(skills[i].dir, dest, bundle_w, skills_root_w, total, cerr)) {
                    item.state = SB_STATE_ERROR;
                    item.note = cerr;
                    ++r.failed;
                } else {
                    item.state = SB_STATE_INSTALLED;
                    ++r.copied;
                    set_origin(manifest, item.name, bundle_hash);
                }
            }
            r.items.push_back(item);
            continue;
        }

        // Hedef var.
        if (origin != 0 && !origin->empty() && *origin == bundle_hash) {
            // Hizli yol: paket degismedi -> kullanici kopyasi hic hash'lenmez, kopya yok.
            item.state = SB_STATE_CURRENT;
            ++r.unchanged;
            r.items.push_back(item);
            continue;
        }

        std::string user_hash;
        std::string uerr;
        const bool user_hash_ok = hash_tree(dest, skills_root_w, user_hash, uerr);

        if (origin == 0) {
            // Manifest'te yok: ayni adli kullanici becerisi olabilir. Ezme yok.
            if (user_hash_ok && user_hash == bundle_hash) {
                // Birebir ayni kopya: yalniz taban hash'i yazilir (ileride guncellenebilsin).
                item.state = SB_STATE_CURRENT;
                ++r.unchanged;
                if (!dry_run)
                    set_origin(manifest, item.name, bundle_hash);
            } else {
                item.state = SB_STATE_KEPT_USER;
                ++r.kept;
            }
            r.items.push_back(item);
            continue;
        }

        if (origin->empty()) {
            // v1 kaydi (hash yok): kullanici kopyasindan taban ciz (ezme yok).
            item.state = SB_STATE_CURRENT;
            ++r.unchanged;
            if (!dry_run && user_hash_ok)
                set_origin(manifest, item.name, user_hash);
            r.items.push_back(item);
            continue;
        }

        if (!user_hash_ok) {
            // Kullanici kopyasi okunamadi (hard link/reparse/bozuk): korunur.
            item.state = SB_STATE_KEPT_MODIFIED;
            item.note = uerr;
            ++r.kept;
            r.items.push_back(item);
            continue;
        }
        if (user_hash != *origin) {
            // Kullanici duzenledi: uzerine yazilmaz.
            item.state = SB_STATE_KEPT_MODIFIED;
            ++r.kept;
            r.items.push_back(item);
            continue;
        }

        // Paket degisti, kullanici kopyasi bozulmamis -> guncelle.
        if (dry_run) {
            item.state = SB_STATE_UPDATED;
        } else {
            std::string cerr;
            if (!copy_tree(skills[i].dir, dest, bundle_w, skills_root_w, total, cerr)) {
                item.state = SB_STATE_ERROR;
                item.note = cerr;
                ++r.failed;
            } else {
                item.state = SB_STATE_UPDATED;
                ++r.updated;
                set_origin(manifest, item.name, bundle_hash);
            }
        }
        r.items.push_back(item);
    }

    // Manifest: yalniz degistiyse ve gercek calistirmada yazilir.
    const std::string text = manifest_text(manifest);
    if (!dry_run && !manifest.empty() && text != manifest_raw) {
        unsigned long long written = 0;
        std::string werr;
        if (fs_write_file_atomic(manifest_path, text, written, werr)) {
            r.manifest_written = true;
        } else if (r.error.empty()) {
            r.error = L("manifest could not be written: ", "manifest yazilamadi: ") + werr;
        }
    }

    if (!dry_run) {
        if (r.copied || r.updated) {
            char buf[160];
            std::snprintf(buf, sizeof buf,
                          L("bundled skills: %llu new, %llu updated (rasat skills sync)",
                            "hazir beceriler: %llu yeni, %llu guncellendi (rasat skills sync)"),
                          (unsigned long long)r.copied, (unsigned long long)r.updated);
            r.notes.push_back(std::string(buf));
        }
        if (r.failed) {
            char buf[160];
            std::snprintf(buf, sizeof buf,
                          L("bundled skills: %llu skill(s) could not be installed (details: rasat "
                            "skills sync)",
                            "hazir beceriler: %llu beceri kurulamadi (ayrinti: rasat skills sync)"),
                          (unsigned long long)r.failed);
            r.notes.push_back(std::string(buf));
        }
        if (!r.error.empty())
            r.notes.push_back(L("bundled skills: ", "hazir beceriler: ") + r.error);
    }
    return r;
}

SkillsBundleResult skills_bundle_sync(const std::string &home_utf8, bool dry_run) {
    const std::string home = strip_trailing_sep(trimmed(home_utf8));
    // Kaynak her zaman exe'nin yanindaki skills\ klasorudur; home yalniz HEDEFtir
    // (home == exe klasoru ise _from kendine kopyalamayi atlar).
    std::string bundle;
    const std::string exe = exe_dir();
    if (!exe.empty())
        bundle = strip_trailing_sep(exe) + "\\skills";
    return skills_bundle_sync_from(bundle, home, dry_run);
}

} // namespace rasat
