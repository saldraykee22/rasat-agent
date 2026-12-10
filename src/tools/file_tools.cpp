#include "file_tools.h"

#include <new>

#include "cJSON.h"
#include "core/json_guard.h"
#include "platform/fs_win32.h"

namespace rasat {

namespace {

// Oturum ici okuma kaydi (tek surec, tek kayit).
FileReadRegistry g_reads;

const size_t kMaxDirEntries = 500;
const long long kMaxLineOffset = 1000000000LL; // arguman tavani (tasma korumasi)

const char *kOomResult = "{\"ok\":false,\"error\":\"bellek yetersiz\"}";
const char *kInternalResult = "{\"ok\":false,\"error\":\"beklenmeyen ic hata\"}";

// Y-U1: yakalama yolu (bad_alloc) heap tahsisi YAPMAMALI; tahsis ikinci bir
// bad_alloc ile std::terminate'e goturebilir. Yedek literal SSO sinirinin
// (libstdc++ 15 bayt) altinda tutulur; static_assert bunu derleme aninda kilar.
const char kOomShort[] = "{\"ok\":false}";
static_assert(sizeof(kOomShort) - 1 < 16, "OOM yedegi SSO sinirinda kalmali");

std::string oom_result() {
    try {
        return std::string(kOomResult);
    } catch (...) {
        return std::string(kOomShort);
    }
}

std::string internal_result() {
    try {
        return std::string(kInternalResult);
    } catch (...) {
        return std::string(kOomShort);
    }
}

bool cancelled(const ToolContext &ctx) {
    return ctx.cancel_flag != 0 && *ctx.cancel_flag != 0;
}

std::string json_error(const std::string &message) {
    cJSON *o = cJSON_CreateObject();
    if (!o)
        return oom_result();
    cJSON_AddBoolToObject(o, "ok", 0);
    cJSON_AddStringToObject(o, "error", message.c_str());
    char *s = cJSON_PrintUnformatted(o);
    std::string out = s ? std::string(s) : std::string("{\"ok\":false,\"error\":\"serilestirme hatasi\"}");
    if (s)
        cJSON_free(s);
    cJSON_Delete(o);
    return out;
}

std::string json_take(cJSON *o) {
    if (!o)
        return oom_result();
    char *s = cJSON_PrintUnformatted(o);
    std::string out = s ? std::string(s) : std::string("{\"ok\":false,\"error\":\"serilestirme hatasi\"}");
    if (s)
        cJSON_free(s);
    cJSON_Delete(o);
    return out;
}

std::string encoding_name(FsEncoding enc) {
    switch (enc) {
    case FS_ENC_UTF16LE:
        return "utf-16le";
    case FS_ENC_ANSI:
        return "ansi";
    default:
        return "utf-8";
    }
}

bool get_path(cJSON *root, std::string &out, std::string &err) {
    // U2: yalniz tam ad eslesir ("PATH" / "Path" kabul edilmez).
    cJSON *jp = cJSON_GetObjectItemCaseSensitive(root, "path");
    if (!cJSON_IsString(jp) || !jp->valuestring) {
        err = "\"path\" alani (string) gerekli";
        return false;
    }
    out = jp->valuestring;
    if (out.empty()) {
        err = "yol bos olamaz";
        return false;
    }
    return true;
}

// O7: NaN/sonsuz ve aralik disi sayilar guvenli araliga kirpilir; (long long)
// donusumu tasmaz.
long long get_ll(cJSON *root, const char *key, long long defv, long long lo, long long hi) {
    cJSON *it = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsNumber(it))
        return defv;
    double d = it->valuedouble;
    if (!(d == d)) // NaN
        return defv;
    if (d < (double)lo)
        return lo;
    if (d > (double)hi)
        return hi;
    return (long long)d;
}

size_t output_budget(const ToolContext &ctx) {
    return ctx.max_output_bytes ? (size_t)ctx.max_output_bytes : (size_t)32768;
}

std::string dir_json(const std::vector<FsDirEntry> &entries, size_t n, bool base_truncated,
                     const FsPathFlags &flags, const std::string &abs_utf8,
                     const std::string &given) {
    cJSON *o = cJSON_CreateObject();
    if (!o)
        return oom_result();
    cJSON_AddBoolToObject(o, "ok", 1);
    cJSON_AddBoolToObject(o, "is_directory", 1);
    cJSON_AddBoolToObject(o, "reparse", (flags.target_reparse || flags.ancestor_reparse) ? 1 : 0);
    cJSON_AddStringToObject(o, "path", abs_utf8.c_str());
    if (given != abs_utf8)
        cJSON_AddStringToObject(o, "requested_path", given.c_str());
    cJSON *arr = cJSON_AddArrayToObject(o, "entries");
    if (!arr) {
        cJSON_Delete(o);
        return oom_result();
    }
    for (size_t i = 0; i < n; ++i) {
        cJSON *e = cJSON_CreateObject();
        if (!e)
            break;
        cJSON_AddStringToObject(e, "name", entries[i].name.c_str());
        cJSON_AddStringToObject(e, "type", entries[i].type.c_str());
        cJSON_AddNumberToObject(e, "size", (double)entries[i].size);
        cJSON_AddItemToArray(arr, e);
    }
    bool cut = base_truncated || n < entries.size();
    cJSON_AddBoolToObject(o, "truncated", cut ? 1 : 0);
    return json_take(o);
}

std::string dir_result(const std::wstring &abs, const std::string &given, const ToolContext &ctx) {
    FsPathFlags flags;
    std::string err;
    if (!fs_check_reparse(abs, flags, err))
        return json_error(err);
    std::vector<FsDirEntry> entries;
    bool truncated = false;
    if (!fs_list_directory(abs, kMaxDirEntries, entries, truncated, err, ctx.cancel_flag))
        return json_error(err);

    std::string abs_utf8 = fs_utf8_from_wide(abs);
    const size_t budget = output_budget(ctx);
    const size_t total = entries.size();

    // Yaygin durum: tum girdiler sigar (tek serilestirme).
    std::string json = dir_json(entries, total, truncated, flags, abs_utf8, given);
    if (json.size() <= budget || total == 0)
        return json;

    // Taban: bos entries listesi (metadata her zaman doner).
    std::string best = dir_json(entries, 0, true, flags, abs_utf8, given);
    if (best.size() > budget)
        return best;

    // R6-O3: ikili arama ile butceye sigan EN BUYUK girdi sayisi bulunur
    // (sabit bayt kestirimi uzun dosya adlarinda tum girdileri atiyordu).
    size_t lo = 0;
    size_t hi = total - 1;
    while (lo < hi) {
        size_t mid = lo + (hi - lo + 1) / 2;
        std::string cand = dir_json(entries, mid, truncated, flags, abs_utf8, given);
        if (cand.size() <= budget) {
            lo = mid;
            best.swap(cand);
        } else {
            hi = mid - 1;
        }
    }
    return best;
}

// Y-O7: JSON kacis orani icerige gore degistigi icin ("\u0007" 6x buyur) sabit
// bir cikarma yetersiz; icerik butcesi olcumle belirlenir.
std::string read_json(const FsTextFile &tf, const std::string &abs_utf8, const FsPathFlags &flags,
                      long long offset, long long limit, size_t content_budget) {
    FsReadText r;
    // 0 = "icerik yok". fs_format_slice'te max_bytes 0 "sinirsiz" demek oldugu
    // icin 1 verilir: hicbir satir ("N|..." >= 3 bayt) sigmaz.
    fs_format_slice(tf.text, offset, limit, content_budget == 0 ? 1 : content_budget, r);
    r.encoding = tf.encoding;

    cJSON *o = cJSON_CreateObject();
    if (!o)
        return oom_result();
    cJSON_AddBoolToObject(o, "ok", 1);
    cJSON_AddBoolToObject(o, "is_directory", 0);
    cJSON_AddBoolToObject(o, "reparse", (flags.target_reparse || flags.ancestor_reparse) ? 1 : 0);
    cJSON_AddStringToObject(o, "path", abs_utf8.c_str());
    cJSON_AddStringToObject(o, "encoding", encoding_name(r.encoding).c_str());
    cJSON_AddNumberToObject(o, "total_lines", (double)r.total_lines);
    cJSON_AddNumberToObject(o, "first_line", (double)r.first_line);
    cJSON_AddNumberToObject(o, "last_line", (double)r.last_line);
    cJSON_AddBoolToObject(o, "truncated", r.truncated ? 1 : 0);
    cJSON_AddStringToObject(o, "content", r.content.c_str());
    return json_take(o);
}

std::string read_text_result(const std::wstring &abs, long long offset, long long limit,
                             const ToolContext &ctx) {
    FsPathFlags flags;
    std::string err;
    if (!fs_check_reparse(abs, flags, err))
        return json_error(err);

    // O7: dosya ve kimlik tek sefer okunur; butce bellek icinde ayarlanir.
    FsTextFile tf;
    if (!fs_read_text_all(abs, tf, err, ctx.cancel_flag))
        return json_error(err);
    if (tf.stamp_valid)
        g_reads.remember(abs, tf.stamp);

    const size_t budget = output_budget(ctx);
    // R6-U4: sabit 64 B tavani kaldirildi; asim olursa ikili arama zaten kucultur.
    size_t content_budget = budget > 128 ? budget - 128 : budget;
    std::string abs_utf8 = fs_utf8_from_wide(abs);

    // Yaygin durum: tam icerik butcesi sigar (tek bicimleme).
    std::string json = read_json(tf, abs_utf8, flags, offset, limit, content_budget);
    if (json.size() <= budget)
        return json;

    // Taban: iceriksiz JSON (metadata her zaman doner).
    std::string best = read_json(tf, abs_utf8, flags, offset, limit, 0);
    if (best.size() > budget || content_budget == 0)
        return best;

    // Ikili arama: budget'a sigan EN BUYUK icerik butcesi. Eskiden asimda
    // dogrudan 1'e dusuluyor ve sigacak satirlar atiliyordu.
    size_t lo = 0;
    size_t hi = content_budget;
    for (int attempt = 0; attempt < 24 && hi > lo; ++attempt) {
        size_t mid = lo + (hi - lo + 1) / 2;
        std::string cand = read_json(tf, abs_utf8, flags, offset, limit, mid);
        if (cand.size() <= budget) {
            lo = mid;
            best.swap(cand);
        } else {
            hi = mid - 1;
        }
    }
    return best;
}

std::string read_file_impl(const std::string &args_json, const ToolContext &ctx) {
    if (json_has_nul_escape(args_json))
        return json_error("argumanlarda NUL ya da gecersiz u-kacisi var; reddedildi");
    cJSON *root = cJSON_Parse(args_json.c_str());
    if (!root)
        return json_error("gecersiz JSON argumani");
    std::string path_utf8;
    std::string err;
    if (!get_path(root, path_utf8, err)) {
        cJSON_Delete(root);
        return json_error(err);
    }
    long long offset = get_ll(root, "offset", 1, 1, kMaxLineOffset);
    long long limit = get_ll(root, "limit", 2000, 1, kMaxLineOffset);
    cJSON_Delete(root);

    if (cancelled(ctx))
        return json_error("islem iptal edildi");

    std::wstring abs;
    if (!fs_resolve_path(ctx.cwd_utf8, path_utf8, abs, err))
        return json_error(err);
    bool exists = false, is_dir = false;
    if (!fs_path_exists(abs, exists, is_dir, err))
        return json_error(err);
    if (!exists)
        return json_error("yol bulunamadi: " + path_utf8);
    if (is_dir)
        return dir_result(abs, path_utf8, ctx);
    return read_text_result(abs, offset, limit, ctx);
}

std::string list_dir_impl(const std::string &args_json, const ToolContext &ctx) {
    if (json_has_nul_escape(args_json))
        return json_error("argumanlarda NUL ya da gecersiz u-kacisi var; reddedildi");
    cJSON *root = cJSON_Parse(args_json.c_str());
    if (!root)
        return json_error("gecersiz JSON argumani");
    std::string path_utf8;
    std::string err;
    if (!get_path(root, path_utf8, err)) {
        cJSON_Delete(root);
        return json_error(err);
    }
    cJSON_Delete(root);

    if (cancelled(ctx))
        return json_error("islem iptal edildi");

    std::wstring abs;
    if (!fs_resolve_path(ctx.cwd_utf8, path_utf8, abs, err))
        return json_error(err);
    bool exists = false, is_dir = false;
    if (!fs_path_exists(abs, exists, is_dir, err))
        return json_error(err);
    if (!exists)
        return json_error("yol bulunamadi: " + path_utf8);
    if (!is_dir)
        return json_error("yol bir klasor degil: " + path_utf8);
    return dir_result(abs, path_utf8, ctx);
}

std::string write_file_impl(const std::string &args_json, const ToolContext &ctx) {
    if (json_has_nul_escape(args_json))
        return json_error("argumanlarda NUL ya da gecersiz u-kacisi var; reddedildi");
    cJSON *root = cJSON_Parse(args_json.c_str());
    if (!root)
        return json_error("gecersiz JSON argumani");
    std::string path_utf8;
    std::string err;
    if (!get_path(root, path_utf8, err)) {
        cJSON_Delete(root);
        return json_error(err);
    }
    cJSON *jc = cJSON_GetObjectItemCaseSensitive(root, "content");
    if (!cJSON_IsString(jc) || !jc->valuestring) {
        cJSON_Delete(root);
        return json_error("\"content\" alani (string) gerekli");
    }
    std::string content = jc->valuestring;
    cJSON_Delete(root);

    if (cancelled(ctx))
        return json_error("islem iptal edildi");

    std::wstring abs;
    if (!fs_resolve_path(ctx.cwd_utf8, path_utf8, abs, err))
        return json_error(err);
    // Junction/reparse point: yazma reddedilir (okuma izinli, "reparse": true).
    FsPathFlags flags;
    if (!fs_check_reparse(abs, flags, err))
        return json_error(err);
    if (flags.target_reparse || flags.ancestor_reparse)
        return json_error("yol junction/reparse point iceriyor; yazma reddedildi: " + path_utf8);

    bool exists = false, is_dir = false;
    if (!fs_path_exists(abs, exists, is_dir, err))
        return json_error(err);
    if (exists && is_dir)
        return json_error("yol bir klasor; write_file yalniz dosya yazar: " + path_utf8);

    if (exists) {
        FsFileStamp stamp;
        if (!fs_stamp_file(abs, stamp, err, ctx.cancel_flag))
            return json_error(err);
        if (!g_reads.matches(abs, stamp)) {
            return json_error("dosya bu oturumda read_file ile okunmadi ya da okunduktan sonra "
                              "diskte degisti; once read_file ile okuyun: " + path_utf8);
        }
    }

    unsigned long long written = 0;
    if (!fs_write_file_atomic(abs, content, written, err))
        return json_error(err);

    // Proje karari 2: basarili yazmadan sonra kayit yeni kimlikle tazelenir
    // (ardisik yazmaya izin verir; disaridan degisiklik yine yakalanir).
    FsFileStamp fresh;
    std::string serr;
    if (fs_stamp_file(abs, fresh, serr, ctx.cancel_flag) && fresh.valid)
        g_reads.remember(abs, fresh);
    else
        g_reads.erase(abs);

    cJSON *o = cJSON_CreateObject();
    if (!o)
        return json_error("bellek yetersiz");
    cJSON_AddBoolToObject(o, "ok", 1);
    cJSON_AddStringToObject(o, "path", fs_utf8_from_wide(abs).c_str());
    if (path_utf8 != fs_utf8_from_wide(abs))
        cJSON_AddStringToObject(o, "requested_path", path_utf8.c_str());
    cJSON_AddNumberToObject(o, "bytes", (double)written);
    return json_take(o);
}

} // namespace

std::string tool_read_file(const std::string &args_json, const ToolContext &ctx) {
    // K7: sozlesme geregi istisna disari sizmaz.
    try {
        return read_file_impl(args_json, ctx);
    } catch (const std::bad_alloc &) {
        return oom_result();
    } catch (...) {
        return internal_result();
    }
}

std::string tool_list_dir(const std::string &args_json, const ToolContext &ctx) {
    try {
        return list_dir_impl(args_json, ctx);
    } catch (const std::bad_alloc &) {
        return oom_result();
    } catch (...) {
        return internal_result();
    }
}

std::string tool_write_file(const std::string &args_json, const ToolContext &ctx) {
    try {
        return write_file_impl(args_json, ctx);
    } catch (const std::bad_alloc &) {
        return oom_result();
    } catch (...) {
        return internal_result();
    }
}

void tool_files_reset_session() {
    // Y-U5: yeni oturum -> once-oku kaydi sifirlanir; kayit bos oldugunda
    // var olan dosyaya yazma reddedilir (fail-closed: once read_file).
    g_reads.clear();
}

} // namespace rasat
