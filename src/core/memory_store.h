// Rasat Agent — sinirli, dosya tabanli secilmis hafiza deposu (Hermes v0.23.6 uyumlu).
// Saf mantik: <windows.h> icermez. Ayirici "\n§\n", codepoint tabanli butce,
// tehdit taramasi, drift korumasi ve oturum basi dondurulmus sistem istemi snapshot'i.
#ifndef RASAT_CORE_MEMORY_STORE_H
#define RASAT_CORE_MEMORY_STORE_H

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace rasat {

extern const char *const kMemoryEntryDelimiter; // "\n\xC2\xA7\n" ("\n§\n")
const size_t kDefaultMemoryCharLimit = 2200;
const size_t kDefaultUserCharLimit = 1375;
const int kMaxConsolidationFailuresPerTurn = 3;

struct MemoryOp {
    std::string action;   // "add", "patch", "remove", "replace"
    std::string content;  // add / replace / patch yeni metni (veya new_text takma adi)
    std::string old_text; // patch / remove / replace hedef alt dizesi
    std::string matched_entry;
    bool has_matched_entry = false;
    std::string target;   // istege bagli oge hedefi (ust duzey target ile ayni olmali)
    bool has_target = false;
};

struct MemoryResult {
    bool ok = false;
    bool done = false;
    std::string target;
    std::string message;
    std::string error;
    std::string failure_class; // "none", "over_budget", "no_match", "ambiguous", "scan_blocked",
                               // "drift", "read_failed", "would_empty", "invalid_args",
                               // "missing_content", "missing_old_text", "retry_cap", "disabled",
                               // "stale_entry"
    std::string usage;
    size_t entry_count = 0;
    std::string note;
    std::string replaced_entry;
    std::string removed_entry;
    std::string patched_entry_before;
    std::string patched_entry_after;
    std::string drift_backup;
    std::string remediation;
    std::vector<std::string> current_entries;
    std::vector<std::string> closest_entries;
    std::vector<std::string> matches;
    std::vector<std::pair<int, std::string> > replaced_entries;
    std::vector<std::pair<int, std::string> > removed_entries;
    std::vector<std::pair<int, std::string> > patched_entries;
    std::vector<std::pair<int, std::string> > patched_entries_after;
};

// Platform bagimsiz depolama arayuzu (Win32 kilidi + atomik yazma memory_tool.cpp'de).
class MemoryStorage {
public:
    virtual ~MemoryStorage() {}
    virtual bool lock(const std::string &target, std::string &err) = 0;
    virtual void unlock(const std::string &target) = 0;
    // Dosya yoksa exists_out=false, raw_out="", return true.
    // Dosya var ama okunamiyor/UTF-8 degilse exists_out=true, return false.
    virtual bool read_raw(const std::string &target, std::string &raw_out, bool &exists_out) = 0;
    virtual bool write_raw(const std::string &target, const std::string &utf8_text,
                           std::string &err) = 0;
    virtual std::string write_drift_backup(const std::string &target, const std::string &raw) = 0;
    virtual std::string filename_for(const std::string &target) const = 0;
    virtual std::string last_error() const { return std::string(); }
};

// UTF-8 codepoint sayaci ve yardimcilari.
size_t utf8_codepoint_len(const std::string &s);
std::string utf8_codepoint_prefix(const std::string &s, size_t max_cp);
std::string format_thousands(size_t n);
std::string normalize_memory_newlines(const std::string &s);

// Girdi ayristirma / birlestirme / tekillestirme (Hermes ENTRY_DELIMITER = "\n§\n").
std::vector<std::string> parse_memory_entries(const std::string &raw);
std::vector<std::string> dedup_memory_entries(const std::vector<std::string> &entries);
std::string join_memory_entries(const std::vector<std::string> &entries);

// Tehdit ve enjeksiyon taramasi (Hermes approval/threat_patterns.py strict kapsami).
std::vector<std::string> scan_memory_threats(const std::string &content);
std::string first_memory_threat_error(const std::string &content);
std::string sanitize_memory_entry(const std::string &entry, const std::string &filename,
                                  const std::string &target);

class MemoryStore {
public:
    MemoryStore(size_t memory_char_limit = kDefaultMemoryCharLimit,
                size_t user_char_limit = kDefaultUserCharLimit,
                bool memory_enabled = true,
                bool user_profile_enabled = true);

    void configure(size_t memory_char_limit, size_t user_char_limit,
                   bool memory_enabled, bool user_profile_enabled);

    bool target_enabled(const std::string &target) const;
    size_t char_limit(const std::string &target) const;
    size_t char_count(const std::string &target) const;
    std::string usage_str(const std::string &target) const;
    std::string usage_pct_str(const std::string &target, size_t current) const;

    const std::vector<std::string> &entries_for(const std::string &target) const;
    std::vector<std::string> sanitized_entries_for(const std::string &target) const;
    void set_entries(const std::string &target, const std::vector<std::string> &entries);

    // Oturum basi yukleme: live listeleri ve dondurulmus snapshot'i doldurur.
    // Okuma hatasinda mevcut live/snapshot bozulmaz, false doner.
    bool load_from_storage(MemoryStorage &storage, std::vector<std::string> *notes_out = 0);
    void load_from_raw(const std::string &target, const std::string &raw,
                       const std::string &filename);
    void clear();

    // Oturum ici frozen snapshot (mid-session yazimlar snapshot'i degistirmez).
    std::string format_for_system_prompt(const std::string &target) const;
    std::string format_system_prompt_blocks() const;

    void reset_consolidation_failures();
    int consolidation_failures() const { return consolidation_failures_; }

    // Mutasyon islemleri (depolama kilidi altinda yeniden okur, uygular, atomik yazar).
    MemoryResult add(MemoryStorage &storage, const std::string &target, const std::string &content);
    MemoryResult replace(MemoryStorage &storage, const std::string &target,
                         const std::string &old_text, const std::string &new_content,
                         const std::string *matched_entry = 0);
    MemoryResult patch(MemoryStorage &storage, const std::string &target,
                       const std::string &old_text, const std::string &new_text,
                       const std::string *matched_entry = 0);
    MemoryResult remove(MemoryStorage &storage, const std::string &target,
                        const std::string &old_text, const std::string *matched_entry = 0);
    MemoryResult apply_batch(MemoryStorage &storage, const std::string &target,
                             const std::vector<MemoryOp> &operations);

private:
    std::vector<std::string> memory_entries_;
    std::vector<std::string> user_entries_;
    size_t memory_char_limit_;
    size_t user_char_limit_;
    bool memory_enabled_;
    bool user_profile_enabled_;
    std::string snapshot_memory_;
    std::string snapshot_user_;
    int consolidation_failures_;

    MemoryResult check_target(const std::string &target,
                              const std::vector<MemoryOp> *operations = 0) const;
    MemoryResult consolidation_failure(const MemoryResult &r);
    MemoryResult failure_with_entries(const std::string &target, const std::string &message,
                                      const std::string &failure_class);
    MemoryResult add_overflow(const std::string &target, const std::string &content, size_t limit);
    MemoryResult batch_failure(const std::string &target, const std::string &message,
                               const std::string &failure_class,
                               const std::vector<std::string> &closest);
    MemoryResult success_response(const std::string &target, const std::string &message,
                                  const MemoryResult &extra);
    std::string render_block(const std::string &target,
                             const std::vector<std::string> &entries) const;

    template <typename Fn>
    MemoryResult mutate(MemoryStorage &storage, const std::string &target, bool skip_drift, Fn fn);

    MemoryResult edit_entry(MemoryStorage &storage, const std::string &target,
                            const std::string &old_text, const std::string *new_content,
                            const std::string *matched_entry);
    bool locate_entry(const std::string &target, const std::vector<std::string> &entries,
                      const std::string &old_text, const std::string &verb,
                      const std::string *matched_entry, size_t &idx_out,
                      MemoryResult &err_out);
    std::vector<std::string> sanitize_entry_list(const std::string &target,
                                                 const std::vector<std::string> &entries) const;
};

} // namespace rasat

#endif
