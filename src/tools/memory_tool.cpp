#include "tools/memory_tool.h"

#include <windows.h>

#include <cstdio>
#include <ctime>
#include <new>
#include <string>
#include <vector>

#include "cJSON.h"
#include "core/json_guard.h"
#include "core/memory_store.h"
#include "core/text.h"
#include "core/yaml_min.h" // R15: detail::trusted_home_dir_check (tek home denetimi)
#include "platform/fs_win32.h"
#include "platform/winenv.h"

namespace rasat {
namespace {

const char *const kOomResult = "{\"ok\":false,\"error\":\"bellek yetersiz\"}";
const char *const kInternalResult = "{\"ok\":false,\"error\":\"beklenmeyen ic hata\"}";
const char kOomShort[] = "{\"ok\":false}";
static_assert(sizeof(kOomShort) - 1 < 16, "OOM yedegi SSO sinirinda kalmali");

const char *const kReplaceRemovedMsg =
    "'replace' is not available; use 'patch'. old_text is the exact span to change and "
    "content is its new text; the rest of the entry is kept. To rewrite a whole entry, "
    "set old_text to the whole entry. Nothing was written.";

const char *const kPatchDropHint =
    "To drop text inside an entry, patch a longer span that contains it; "
    "'remove' deletes the whole entry.";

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

struct CsLockGuard {
    CRITICAL_SECTION *cs;
    explicit CsLockGuard(CRITICAL_SECTION *c) : cs(c) { EnterCriticalSection(cs); }
    ~CsLockGuard() { LeaveCriticalSection(cs); }
    CsLockGuard(const CsLockGuard &) = delete;
    CsLockGuard &operator=(const CsLockGuard &) = delete;
};

struct MemoryToolRuntime {
    CRITICAL_SECTION cs;
    std::string home_override;
    bool home_rejected;
    MemoryStore store;
    bool session_loaded;
    std::vector<std::string> last_warnings;

    MemoryToolRuntime() : home_rejected(false), session_loaded(false) {
        InitializeCriticalSection(&cs);
    }
    ~MemoryToolRuntime() { DeleteCriticalSection(&cs); }
};

// XP/2000 kurali: fonksiyon-ici static yerine ad alani duzeyi nesne.
MemoryToolRuntime g_rt;

// R15: tek uygulama yaml_min.h::detail::trusted_home_dir_check'tedir;
// yaml_min.cpp::is_trusted_home_dir de ayni islevi cagirir (iki kopya ayrisamaz).
bool is_trusted_memory_home(const std::string &home_dir) {
    std::string reason;
    return detail::trusted_home_dir_check(home_dir, reason);
}

std::string resolve_home_unlocked() {
    if (g_rt.home_rejected)
        return std::string();
    if (!g_rt.home_override.empty())
        return is_trusted_memory_home(g_rt.home_override) ? g_rt.home_override : std::string();
    // Oturum kurulumu her zaman set_home(t.home) cagirir; buraya yalniz kurulum
    // disi kullanim duser. O durumda da ayni tek kural gecerlidir
    // (RASAT_HOME > exe yani); goreli/UNC deger reddedilir.
    std::string home;
    std::string home_err;
    if (!fs_resolve_home(std::string(), home, home_err))
        return std::string();
    return is_trusted_memory_home(home) ? home : std::string();
}

void ensure_dir_tree_w(const std::wstring &dir) {
    if (dir.empty())
        return;
    size_t start = 0;
    if (dir.size() >= 2 && dir[1] == L':')
        start = 2;
    for (size_t i = start; i <= dir.size(); ++i) {
        if (i == dir.size() || dir[i] == L'\\' || dir[i] == L'/') {
            if (i > start) {
                std::wstring sub = dir.substr(0, i);
                CreateDirectoryW(sub.c_str(), NULL);
            }
        }
    }
}

bool reparse_blocked_w(const std::wstring &abs_path, std::string &err) {
    FsPathFlags flags;
    if (!fs_check_reparse(abs_path, flags, err))
        return true;
    if (flags.target_reparse || flags.ancestor_reparse) {
        err = "yol junction/reparse point iceriyor; islem reddedildi";
        return true;
    }
    return false;
}

class Win32MemoryStorage : public MemoryStorage {
public:
    explicit Win32MemoryStorage(const std::string &home_utf8)
        : home_(home_utf8), lock_handle_(INVALID_HANDLE_VALUE) {}

    ~Win32MemoryStorage() {
        if (lock_handle_ != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov;
            ZeroMemory(&ov, sizeof ov);
            UnlockFileEx(lock_handle_, 0, 1, 0, &ov);
            CloseHandle(lock_handle_);
            lock_handle_ = INVALID_HANDLE_VALUE;
        }
    }

    std::string filename_for(const std::string &target) const override {
        return (target == "user") ? "USER.md" : "MEMORY.md";
    }

    std::string last_error() const override { return last_err_; }

    bool resolve_target(const std::string &target, std::wstring &abs_out, std::string &err) const {
        if (home_.empty()) {
            err = "gecersiz veya guvensiz hafiza ev klasoru (yalniz mutlak yerel yol kabul edilir)";
            return false;
        }
        std::string rel = std::string("memories\\") + filename_for(target);
        return fs_resolve_path(home_, rel, abs_out, err);
    }

    bool lock(const std::string &target, std::string &err) override {
        if (lock_handle_ != INVALID_HANDLE_VALUE)
            return true;
        std::wstring abs;
        if (!resolve_target(target, abs, err))
            return false;
        std::wstring lock_abs = abs + L".lock";
        if (lock_abs.size() > MAX_PATH - 1) {
            err = "kilit yolu cok uzun (MAX_PATH siniri)";
            return false;
        }
        if (reparse_blocked_w(lock_abs, err))
            return false;
        std::wstring parent = parent_dir_w(lock_abs);
        if (!parent.empty())
            ensure_dir_tree_w(parent);
        if (reparse_blocked_w(lock_abs, err))
            return false;

        HANDLE h = CreateFileW(lock_abs.c_str(), GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            err = "kilit dosyasi acilamadi";
            return false;
        }
        OVERLAPPED ov;
        ZeroMemory(&ov, sizeof ov);
        if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &ov)) {
            CloseHandle(h);
            err = "dosya kilidi alinamadi";
            return false;
        }
        lock_handle_ = h;
        return true;
    }

    void unlock(const std::string & /*target*/) override {
        if (lock_handle_ == INVALID_HANDLE_VALUE)
            return;
        OVERLAPPED ov;
        ZeroMemory(&ov, sizeof ov);
        UnlockFileEx(lock_handle_, 0, 1, 0, &ov);
        CloseHandle(lock_handle_);
        lock_handle_ = INVALID_HANDLE_VALUE;
    }

    bool read_raw(const std::string &target, std::string &raw_out, bool &exists_out) override {
        raw_out.clear();
        exists_out = false;
        last_err_.clear();
        std::wstring abs;
        if (!resolve_target(target, abs, last_err_))
            return false;
        const std::wstring home_w = fs_wide_from_utf8(home_);
        if (home_w.empty()) {
            last_err_ = "gecersiz veya guvensiz hafiza ev klasoru";
            return false;
        }
        bool rep = false;
        if (!fs_check_reparse_between(home_w, abs, rep, last_err_))
            return false;
        if (rep) {
            last_err_ = "yol junction/reparse point iceriyor; okuma reddedildi";
            exists_out = true;
            return false;
        }
        bool exists = false;
        bool is_dir = false;
        if (!fs_path_exists(abs, exists, is_dir, last_err_))
            return false;
        if (!exists)
            return true;
        exists_out = true;
        if (is_dir) {
            last_err_ = "hafiza hedefi bir klasor";
            return false;
        }
        FsTextFile tf;
        // v0.0.5: reparse denetimi ile okuma arasindaki TOCTOU penceresi
        // daraltilir. MEMORY.md/USER.md tek handle uzerinden dogrulanip okunur;
        // arada reparse noktasina/sert baga cevrilse bile icerik yuklenmez.
        {
            std::string raw;
            bool too_large = false;
            if (!fs_read_file_checked(abs, 64ull * 1024ull * 1024ull, raw, last_err_, &too_large)) {
                if (last_err_.empty())
                    last_err_ = too_large ? "hafiza dosyasi boyut sinirini asiyor"
                                          : "hafiza dosyasi okunamadi";
                return false;
            }
            // Hermes _read_raw_checked: yalniz gecerli UTF-8 (veya UTF-8 BOM);
            // bozuk UTF-8 -> read_failed.
            FsEncoding enc = FS_ENC_UTF8;
            if (!fs_decode_text(raw, tf.text, enc, last_err_))
                return false;
            tf.encoding = enc;
        }
        if (tf.encoding != FS_ENC_UTF8) {
            last_err_ = "hafiza dosyasi gecerli UTF-8 degil";
            return false;
        }
        raw_out = normalize_memory_newlines(tf.text);
        return true;
    }

    bool write_raw(const std::string &target, const std::string &utf8_text,
                   std::string &err) override {
        std::wstring abs;
        if (!resolve_target(target, abs, err))
            return false;
        unsigned long long written = 0;
        return fs_write_file_atomic(abs, utf8_text, written, err);
    }

    std::string write_drift_backup(const std::string &target, const std::string &raw) override {
        std::wstring abs;
        std::string err;
        if (!resolve_target(target, abs, err))
            return filename_for(target) + ".bak (BACKUP FAILED \xE2\x80\x94 file unchanged on disk)";
        long long ts = (long long)std::time(0);
        for (int n = 0; n < 10000; ++n) {
            char sbuf[64];
            if (n == 0)
                std::snprintf(sbuf, sizeof sbuf, ".bak.%lld", ts);
            else
                std::snprintf(sbuf, sizeof sbuf, ".bak.%lld.%d", ts, n);
            std::wstring wsuf = fs_wide_from_utf8(std::string(sbuf));
            std::wstring bak_w = abs + wsuf;
            std::string bak_u = fs_utf8_from_wide(bak_w);
            if (bak_w.size() > MAX_PATH - 1)
                return bak_u + " (BACKUP FAILED \xE2\x80\x94 file unchanged on disk)";
            std::string rerr;
            if (reparse_blocked_w(bak_w, rerr))
                return bak_u + " (BACKUP FAILED \xE2\x80\x94 file unchanged on disk)";

            HANDLE h = CreateFileW(bak_w.c_str(), GENERIC_WRITE, 0, NULL, CREATE_NEW,
                                   FILE_ATTRIBUTE_NORMAL, NULL);
            if (h == INVALID_HANDLE_VALUE) {
                DWORD e = GetLastError();
                if (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS)
                    continue;
                return bak_u + " (BACKUP FAILED \xE2\x80\x94 file unchanged on disk)";
            }
            DWORD total_written = 0;
            bool ok = true;
            while (total_written < raw.size()) {
                DWORD chunk = (DWORD)(raw.size() - total_written);
                DWORD w = 0;
                if (!WriteFile(h, raw.data() + total_written, chunk, &w, NULL) || w == 0) {
                    ok = false;
                    break;
                }
                total_written += w;
            }
            if (ok && !FlushFileBuffers(h))
                ok = false;
            CloseHandle(h);
            if (!ok) {
                DeleteFileW(bak_w.c_str());
                return bak_u + " (BACKUP FAILED \xE2\x80\x94 file unchanged on disk)";
            }
            return bak_u;
        }
        return filename_for(target) + ".bak (BACKUP FAILED \xE2\x80\x94 file unchanged on disk)";
    }

private:
    std::string home_;
    HANDLE lock_handle_;
    std::string last_err_;
};

void ensure_loaded_unlocked() {
    if (g_rt.session_loaded)
        return;
    g_rt.last_warnings.clear();
    Win32MemoryStorage storage(resolve_home_unlocked());
    g_rt.store.load_from_storage(storage, &g_rt.last_warnings);
    g_rt.session_loaded = true;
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

std::string json_error(const std::string &msg) {
    cJSON *o = cJSON_CreateObject();
    if (!o)
        return oom_result();
    cJSON_AddBoolToObject(o, "ok", 0);
    cJSON_AddStringToObject(o, "error", msg.c_str());
    return json_take(o);
}

void add_string_array(cJSON *parent, const char *key, const std::vector<std::string> &items) {
    if (items.empty())
        return;
    cJSON *arr = cJSON_AddArrayToObject(parent, key);
    if (!arr)
        return;
    for (size_t i = 0; i < items.size(); ++i)
        cJSON_AddItemToArray(arr, cJSON_CreateString(items[i].c_str()));
}

void add_indexed_map(cJSON *parent, const char *key,
                     const std::vector<std::pair<int, std::string> > &items) {
    if (items.empty())
        return;
    cJSON *obj = cJSON_AddObjectToObject(parent, key);
    if (!obj)
        return;
    for (size_t i = 0; i < items.size(); ++i) {
        char kbuf[32];
        std::snprintf(kbuf, sizeof kbuf, "%d", items[i].first);
        cJSON_AddStringToObject(obj, kbuf, items[i].second.c_str());
    }
}

std::string serialize_result(const MemoryResult &r) {
    cJSON *o = cJSON_CreateObject();
    if (!o)
        return oom_result();
    cJSON_AddBoolToObject(o, "ok", r.ok ? 1 : 0);
    if (r.done)
        cJSON_AddBoolToObject(o, "done", 1);
    if (!r.target.empty())
        cJSON_AddStringToObject(o, "target", r.target.c_str());
    if (r.ok) {
        cJSON_AddStringToObject(o, "usage", r.usage.c_str());
        cJSON_AddNumberToObject(o, "entry_count", (double)r.entry_count);
        if (!r.message.empty())
            cJSON_AddStringToObject(o, "message", r.message.c_str());
        if (!r.replaced_entry.empty())
            cJSON_AddStringToObject(o, "replaced_entry", r.replaced_entry.c_str());
        if (!r.removed_entry.empty())
            cJSON_AddStringToObject(o, "removed_entry", r.removed_entry.c_str());
        if (!r.patched_entry_before.empty())
            cJSON_AddStringToObject(o, "patched_entry_before", r.patched_entry_before.c_str());
        if (!r.patched_entry_after.empty())
            cJSON_AddStringToObject(o, "patched_entry_after", r.patched_entry_after.c_str());
        if (!r.drift_backup.empty())
            cJSON_AddStringToObject(o, "drift_backup", r.drift_backup.c_str());
        add_indexed_map(o, "replaced_entries", r.replaced_entries);
        add_indexed_map(o, "patched_entries", r.patched_entries);
        add_indexed_map(o, "patched_entries_after", r.patched_entries_after);
        add_indexed_map(o, "removed_entries", r.removed_entries);
        if (!r.note.empty())
            cJSON_AddStringToObject(o, "note", r.note.c_str());
    } else {
        cJSON_AddStringToObject(o, "error", r.error.c_str());
        if (!r.usage.empty())
            cJSON_AddStringToObject(o, "usage", r.usage.c_str());
        if (!r.drift_backup.empty())
            cJSON_AddStringToObject(o, "drift_backup", r.drift_backup.c_str());
        if (!r.remediation.empty())
            cJSON_AddStringToObject(o, "remediation", r.remediation.c_str());
        add_string_array(o, "current_entries", r.current_entries);
        add_string_array(o, "closest_entries", r.closest_entries);
        add_string_array(o, "matches", r.matches);
    }
    return json_take(o);
}

bool get_opt_str(cJSON *obj, const char *key, std::string &out, bool &is_valid) {
    is_valid = true;
    cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!it || cJSON_IsNull(it)) {
        out.clear();
        return false;
    }
    if (!cJSON_IsString(it) || !it->valuestring) {
        is_valid = false;
        out.clear();
        return false;
    }
    out = it->valuestring;
    return true;
}

std::string memory_tool_impl(const std::string &args_json, const ToolContext &ctx) {
    if (ctx.cancel_flag != 0 && *ctx.cancel_flag != 0)
        return json_error("islem iptal edildi");

    MemoryCallParsed parsed = parse_memory_ops(args_json);
    if (!parsed.ok)
        return json_error(parsed.error);

    CsLockGuard guard(&g_rt.cs);
    ensure_loaded_unlocked();

    if (!g_rt.store.target_enabled(parsed.target)) {
        std::string label = (parsed.target == "user") ? "USER.md" : "MEMORY.md";
        cJSON *o = cJSON_CreateObject();
        if (!o)
            return oom_result();
        cJSON_AddBoolToObject(o, "ok", 0);
        cJSON_AddStringToObject(o, "error",
                                ("Built-in " + label + " writes are disabled in memory config.").c_str());
        cJSON_AddStringToObject(o, "target", parsed.target.c_str());
        return json_take(o);
    }

    Win32MemoryStorage storage(resolve_home_unlocked());

    if (!parsed.legacy_single) {
        MemoryResult res = g_rt.store.apply_batch(storage, parsed.target, parsed.ops);
        return serialize_result(res);
    }

    const MemoryOp &op = parsed.ops[0];
    if (op.action == "add" && trim(op.content).empty())
        return json_error("Content is required for 'add' action.");
    if ((op.action == "remove" || op.action == "patch") && trim(op.old_text).empty()) {
        cJSON *o = cJSON_CreateObject();
        if (!o)
            return oom_result();
        cJSON_AddBoolToObject(o, "ok", 0);
        std::string msg = "'" + op.action +
                          "' needs old_text -- a short unique substring of the entry to " +
                          op.action + ". None was provided. Reissue the " + op.action +
                          " with old_text set to part of one of the current_entries below.";
        cJSON_AddStringToObject(o, "error", msg.c_str());
        add_string_array(o, "current_entries", g_rt.store.sanitized_entries_for(parsed.target));
        cJSON_AddStringToObject(o, "usage", g_rt.store.usage_str(parsed.target).c_str());
        return json_take(o);
    }
    if (op.action == "patch" && trim(op.content).empty())
        return json_error(
            std::string("content (the new text for the old_text span) is required for 'patch' "
                        "action. ") +
            kPatchDropHint);

    MemoryResult res;
    if (op.action == "add")
        res = g_rt.store.add(storage, parsed.target, op.content);
    else if (op.action == "patch")
        res = g_rt.store.patch(storage, parsed.target, op.old_text, op.content);
    else
        res = g_rt.store.remove(storage, parsed.target, op.old_text);
    return serialize_result(res);
}

} // namespace

MemoryCallParsed parse_memory_ops(const std::string &args_json) {
    MemoryCallParsed out;
    if (json_has_nul_escape(args_json)) {
        out.error = "argumanlarda NUL ya da gecersiz u-kacisi var; reddedildi";
        return out;
    }

    const char *end = 0;
    cJSON *root = cJSON_ParseWithLengthOpts(args_json.c_str(), args_json.size() + 1, &end, 1);
    if (!root || !cJSON_IsObject(root)) {
        if (root)
            cJSON_Delete(root);
        out.error = "gecersiz JSON argumani";
        return out;
    }

    cJSON *jt = cJSON_GetObjectItemCaseSensitive(root, "target");
    if (!jt || cJSON_IsNull(jt)) {
        cJSON_Delete(root);
        out.error =
            "Missing required target. Retry with target='memory' or target='user' at the top "
            "level. For a batch, remove target from every operation; use separate calls for "
            "different stores. Nothing was written or staged.";
        return out;
    }
    if (!cJSON_IsString(jt) || !jt->valuestring) {
        cJSON_Delete(root);
        out.error = "Invalid memory target. Use 'memory' or 'user'.";
        return out;
    }
    out.target = jt->valuestring;
    if (out.target != "memory" && out.target != "user") {
        cJSON_Delete(root);
        out.error = "Invalid memory target '" + out.target + "'. Use 'memory' or 'user'.";
        return out;
    }

    bool action_ok = true, content_ok = true, new_text_ok = true, old_ok = true;
    std::string action, content, new_text, old_text;
    bool has_action_field = get_opt_str(root, "action", action, action_ok);
    get_opt_str(root, "content", content, content_ok);
    get_opt_str(root, "new_text", new_text, new_text_ok);
    get_opt_str(root, "old_text", old_text, old_ok);
    if (!action_ok || !content_ok || !new_text_ok || !old_ok) {
        cJSON_Delete(root);
        out.error = "action, content, new_text and old_text must be strings.";
        return out;
    }

    cJSON *jops = cJSON_GetObjectItemCaseSensitive(root, "operations");
    bool has_ops_field = (jops != 0 && !cJSON_IsNull(jops));
    if (has_ops_field && has_action_field) {
        cJSON_Delete(root);
        out.error = "Ambiguous arguments: specify either 'operations' or top-level 'action', not both.";
        return out;
    }

    if (has_ops_field) {
        if (!cJSON_IsArray(jops)) {
            cJSON_Delete(root);
            out.error = "operations must be a list of {action, content?, old_text?} objects.";
            return out;
        }
        int cnt = cJSON_GetArraySize(jops);
        if (cnt <= 0) {
            cJSON_Delete(root);
            out.error = "operations list is empty.";
            return out;
        }
        if ((size_t)cnt > kMaxMemoryBatchOps) {
            cJSON_Delete(root);
            char mbuf[64];
            std::snprintf(mbuf, sizeof mbuf, "Too many operations in one memory call (max %zu).",
                          kMaxMemoryBatchOps);
            out.error = mbuf;
            return out;
        }
        for (int i = 0; i < cnt; ++i) {
            cJSON *item = cJSON_GetArrayItem(jops, i);
            if (!cJSON_IsObject(item)) {
                cJSON_Delete(root);
                out.error = "operations items must be JSON objects.";
                return out;
            }
            bool aok = true, cok = true, ntok = true, ook = true, tok = true;
            std::string oa, oc, ont, oold, otarget;
            get_opt_str(item, "action", oa, aok);
            get_opt_str(item, "content", oc, cok);
            get_opt_str(item, "new_text", ont, ntok);
            get_opt_str(item, "old_text", oold, ook);
            bool has_ot = get_opt_str(item, "target", otarget, tok);
            if (!aok || !cok || !ntok || !ook || !tok) {
                cJSON_Delete(root);
                out.error = "operation fields must be strings.";
                return out;
            }
            if (oa == "replace") {
                cJSON_Delete(root);
                out.error = kReplaceRemovedMsg;
                return out;
            }
            if (oa != "add" && oa != "patch" && oa != "remove") {
                cJSON_Delete(root);
                char ebuf[128];
                std::snprintf(ebuf, sizeof ebuf,
                              "Operation %d: unknown action '%s'. Use add, patch, or remove.",
                              i + 1, oa.c_str());
                out.error = ebuf;
                return out;
            }
            if (has_ot && !otarget.empty() && otarget != out.target) {
                cJSON_Delete(root);
                char tbuf[32];
                std::snprintf(tbuf, sizeof tbuf, "%d", i + 1);
                out.error = std::string("Operation ") + tbuf +
                            " names a different target than the one at the top level. "
                            "One call writes one store: retry with separate calls for different "
                            "stores. Nothing was written or staged.";
                return out;
            }
            MemoryOp op;
            op.action = oa;
            op.content = oc.empty() ? ont : oc;
            op.old_text = oold;
            op.target = otarget;
            op.has_target = has_ot;
            out.ops.push_back(op);
        }
        cJSON_Delete(root);
        out.legacy_single = false;
        out.ok = true;
        return out;
    }

    cJSON_Delete(root);
    if (action.empty()) {
        out.error =
            "Missing required parameter: 'operations', a list of {action: add/patch/remove, "
            "content?, old_text?} changes; a single change is a one-item list.";
        return out;
    }
    if (action == "replace") {
        out.error = kReplaceRemovedMsg;
        return out;
    }
    if (action != "add" && action != "patch" && action != "remove") {
        out.error = "Unknown action '" + action + "'. Use: add, patch, remove";
        return out;
    }

    MemoryOp op;
    op.action = action;
    op.content = content.empty() ? new_text : content;
    op.old_text = old_text;
    out.ops.push_back(op);
    out.legacy_single = true;
    out.ok = true;
    return out;
}

std::string format_memory_approval_summary(const MemoryCallParsed &parsed) {
    if (!parsed.ok || parsed.ops.empty())
        return std::string();
    std::string out = parsed.target + ":";
    for (size_t i = 0; i < parsed.ops.size(); ++i) {
        const MemoryOp &op = parsed.ops[i];
        out += (i == 0) ? " " : "; ";
        out += op.action;
        if (op.action == "add") {
            out += " \"";
            out += op.content;
            out += "\"";
        } else if (op.action == "patch") {
            out += " \"";
            out += op.old_text;
            out += "\" -> \"";
            out += op.content;
            out += "\"";
        } else if (op.action == "remove") {
            out += " \"";
            out += op.old_text;
            out += "\"";
        }
    }
    return out;
}

std::string memory_tool(const std::string &args_json, const ToolContext &ctx) {
    try {
        return memory_tool_impl(args_json, ctx);
    } catch (const std::bad_alloc &) {
        return oom_result();
    } catch (...) {
        return internal_result();
    }
}

void memory_tool_set_home(const std::string &home_utf8) {
    CsLockGuard guard(&g_rt.cs);
    g_rt.store.clear();
    g_rt.last_warnings.clear();
    g_rt.session_loaded = false;
    if (home_utf8.empty()) {
        g_rt.home_override.clear();
        g_rt.home_rejected = false;
    } else if (!is_trusted_memory_home(home_utf8)) {
        g_rt.home_override.clear();
        g_rt.home_rejected = true;
    } else {
        g_rt.home_override = home_utf8;
        g_rt.home_rejected = false;
    }
}

std::string memory_tool_get_home() {
    CsLockGuard guard(&g_rt.cs);
    return resolve_home_unlocked();
}

void memory_tool_init_session(size_t memory_char_limit, size_t user_char_limit,
                              bool memory_enabled, bool user_profile_enabled,
                              std::vector<std::string> *notes_out) {
    CsLockGuard guard(&g_rt.cs);
    g_rt.store.configure(memory_char_limit, user_char_limit, memory_enabled, user_profile_enabled);
    g_rt.store.clear();
    g_rt.last_warnings.clear();
    Win32MemoryStorage storage(resolve_home_unlocked());
    g_rt.store.load_from_storage(storage, &g_rt.last_warnings);
    g_rt.session_loaded = true;
    if (notes_out != 0) {
        for (size_t i = 0; i < g_rt.last_warnings.size(); ++i)
            notes_out->push_back(g_rt.last_warnings[i]);
    }
}

std::vector<std::string> memory_tool_warnings() {
    CsLockGuard guard(&g_rt.cs);
    return g_rt.last_warnings;
}

void memory_tool_reset_turn() {
    CsLockGuard guard(&g_rt.cs);
    g_rt.store.reset_consolidation_failures();
}

std::string memory_tool_system_prompt_block() {
    CsLockGuard guard(&g_rt.cs);
    ensure_loaded_unlocked();
    return g_rt.store.format_system_prompt_blocks();
}

void memory_tool_reset_session() {
    CsLockGuard guard(&g_rt.cs);
    g_rt.store.clear();
    g_rt.last_warnings.clear();
    g_rt.session_loaded = false;
}

MemoryStore memory_tool_store_copy() {
    CsLockGuard guard(&g_rt.cs);
    ensure_loaded_unlocked();
    return g_rt.store;
}

MemorySnapshot memory_tool_snapshot(const std::string &target) {
    MemorySnapshot snap;
    try {
        CsLockGuard guard(&g_rt.cs);
        ensure_loaded_unlocked();
        snap.enabled = g_rt.store.target_enabled(target);
        snap.limit_chars = g_rt.store.char_limit(target);
        snap.used_chars = g_rt.store.char_count(target);
        snap.entries = g_rt.store.sanitized_entries_for(target);
        snap.entry_count = snap.entries.size();
    } catch (...) {
        snap.enabled = false;
        snap.entries.clear();
        snap.entry_count = 0;
    }
    return snap;
}

} // namespace rasat
