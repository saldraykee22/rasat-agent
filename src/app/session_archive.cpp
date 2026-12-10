// Rasat Agent — oturum arşivi (v0.1) uygulaması.
//  - list_sessions: RASAT_HOME\sessions\*.jsonl listesi (en yeni önce).
//  - setup_resumed_session: var olan oturum dosyasına seq devamıyla yazım.
// Sözleşme: src/app/session_archive.h (imzalar proje kararıdır).
//
// Güvenlik: liste ve sürdürme, oturum dosyalarına YALNIZ platform/session_file'ın
// güvenli yollarından erişir (mutlak yol, taban altı, reparse/sert bağ/klasör reddi,
// 64 MiB sınırı). Liste için dosyanın ilk kSessionHeadBytes baytı okunur; büyük
// dosyalarda mesaj sayısı bu baştaki "msg" satırlarından TAHMİN edilir (raporda not).
#include "app/session_archive.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "cJSON.h"
#include "core/i18n.h"
#include "core/redact.h"
#include "core/session_log.h"
#include "core/text.h"
#include "platform/session_file.h"
#include "platform/winenv.h"

namespace rasat {
namespace {

// Liste için okunan baş bayt sayısı: 64 MiB dosyalar listeyi kilitlemesin.
const size_t kSessionHeadBytes = 256u * 1024u;
// Sıralamadan sonra en yeni max_count dosyaya ek olarak okunacak küçük marj:
// eşit zaman damgası / silinen dosya yarışında liste eksik kalmasın (r19-U03).
const size_t kListReadMargin = 8;
// Başlık üst sınırı (karakter).
const size_t kTitleMaxChars = 50;
const char *empty_title() { return L("(empty session)", "(bos oturum)"); }
// seq/timestamp sınırları: core/session_log.cpp ile AYNI (json_seq/json_timestamp).
const double kMaxSeq = 9.0e15;
const double kMaxTimestamp = 1.0e15;

bool is_lower_hex(const std::string &s) {
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}

// Oturum kimliği: 16 küçük hex (dosya adı <id>.jsonl). Boş, uzun, '..' içeren ve
// büyük harfli adlar reddedilir.
bool valid_session_id(const std::string &id) {
    return id.size() == 16 && is_lower_hex(id);
}

// UTF-8 kod noktası sayısına göre kırpar (çok baytlı karakter bölünmez).
std::string truncate_chars(const std::string &s, size_t max_chars) {
    size_t i = 0;
    size_t count = 0;
    while (i < s.size() && count < max_chars) {
        unsigned cp = 0;
        const size_t n = utf8_decode(s, i, cp);
        if (n == 0) { // geçersiz bayt tek karakter sayılır (kayıpsız ilerleme)
            ++i;
            ++count;
            continue;
        }
        i += n;
        ++count;
    }
    return s.substr(0, i);
}

// Başlık metni: tek satır (ilk satır), kontrol karakterleri boşluğa, kırpılmış,
// gizli değerlerden arındırılmış ve <= kTitleMaxChars karakter.
std::string make_title(const std::string &content, const std::string &api_key) {
    size_t end = 0;
    while (end < content.size() && content[end] != '\n' && content[end] != '\r')
        ++end;
    std::string line = content.substr(0, end);
    for (size_t i = 0; i < line.size(); ++i) {
        const unsigned char c = (unsigned char)line[i];
        if (c < 0x20 || c == 0x7F)
            line[i] = ' ';
    }
    line = trim(line);
    if (line.empty())
        return std::string(empty_title());
    // r10-K05: oturum dosyası zaten redakte; başlık yine de zorunlu olarak redakte.
    line = redact_secrets(line, api_key);
    line = trim(line);
    if (line.empty())
        return std::string(empty_title());
    return truncate_chars(line, kTitleMaxChars);
}

// ---------------------------------------------------------------- r19-K01 sertleştirme
// cJSON yinelenen anahtarların hepsini tutar ve cJSON_GetObjectItem yalnız İLK
// eşleşmeyi okur; OpenAI/DeepSeek ve Python/Go/Node son-kazanır uygular. Fark gizli
// role:"system" enjeksiyonuna ve dahili alan sızmasına yol açar: böyle bir satır
// taşıyan oturum dosyası güvenilmez sayılır (fail-closed).

bool key_less(const char *a, const char *b) { return std::strcmp(a, b) < 0; }

// Nesne ağacında (iç içe nesneler dahil) yinelenen anahtar var mı?
bool object_has_duplicate_keys(const cJSON *node) {
    if (node == 0)
        return false;
    if (cJSON_IsObject(node)) {
        std::vector<const char *> keys;
        for (const cJSON *it = node->child; it != 0; it = it->next) {
            if (it->string != 0)
                keys.push_back(it->string);
        }
        if (keys.size() > 1) {
            std::vector<const char *> sorted = keys;
            std::sort(sorted.begin(), sorted.end(), key_less);
            for (size_t i = 1; i < sorted.size(); ++i) {
                if (std::strcmp(sorted[i - 1], sorted[i]) == 0)
                    return true;
            }
        }
    }
    for (const cJSON *it = node->child; it != 0; it = it->next) {
        if (object_has_duplicate_keys(it))
            return true;
    }
    return false;
}

// TAM satırlarda (sonu '\n' ile biten) yinelenen anahtar arar. Bulursa 1 tabanlı
// satır numarasını verip true döner. Çözülemeyen satırlar yükleyici tarafından
// zaten atıldığı için burada da atlanır.
bool find_duplicate_key_line(const std::string &text, long long &line_no) {
    line_no = 0;
    size_t pos = 0;
    long long n = 0;
    while (pos < text.size()) {
        const size_t nl = text.find('\n', pos);
        if (nl == std::string::npos)
            break; // yarım son satır: yükleyici atar
        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        ++n;
        while (!line.empty() && line[line.size() - 1] == '\r')
            line.erase(line.size() - 1);
        if (line.empty() || line.find('\0') != std::string::npos)
            continue;
        cJSON *root = cJSON_ParseWithLengthOpts(line.c_str(), line.size() + 1, 0, 1);
        if (root == 0)
            continue;
        const bool dup = object_has_duplicate_keys(root);
        cJSON_Delete(root);
        if (dup) {
            line_no = n;
            return true;
        }
    }
    return false;
}

struct HeadScan {
    std::string title;        // ilk role:user mesajından; yoksa "(bos oturum)"
    size_t msg_lines = 0;     // kabul edilen "msg" satırı sayısı (sistem istemi hariç)
    bool unacceptable = false; // yinelenen anahtar: dosya güvenilmez (listelenmez)
};

bool is_lower_hex32(const std::string &s) {
    if (s.size() != 32)
        return false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}

bool non_empty_string(const cJSON *it) {
    return cJSON_IsString(it) && it->valuestring != 0 && it->valuestring[0] != '\0';
}

// Baş metnini TEK cJSON geçişiyle gezer (r19-U03): ilk kullanıcı mesajının
// başlığını, kabul edilen msg satırı sayısını ve yinelenen anahtar varlığını
// birlikte çıkarır. Kabul kuralları core/session_log.cpp:load_session_text ile
// AYNIdır (t/seq/timestamp/message_uid/redaction_error/uid tekrarı); böylece
// listedeki mesaj sayısı sürdürmede yüklenecek geçmişle tutarlı kalır.
HeadScan scan_head(const std::string &head, const std::string &api_key) {
    HeadScan out;
    out.title = empty_title();
    bool have_title = false;
    std::set<std::string> seen_uids;
    size_t pos = 0;
    while (pos < head.size()) {
        const size_t nl = head.find('\n', pos);
        if (nl == std::string::npos)
            break; // yarım son satır: başlık/sayım için güvenilmez
        std::string line = head.substr(pos, nl - pos);
        pos = nl + 1;
        while (!line.empty() && line[line.size() - 1] == '\r')
            line.erase(line.size() - 1);
        if (line.empty() || line.find('\0') != std::string::npos)
            continue;
        if (line.size() > kSessionMaxLineBytes)
            continue;
        cJSON *root = cJSON_ParseWithLengthOpts(line.c_str(), line.size() + 1, 0, 1);
        if (root == 0)
            continue;
        if (!cJSON_IsObject(root)) {
            cJSON_Delete(root);
            continue;
        }
        if (object_has_duplicate_keys(root)) {
            cJSON_Delete(root);
            out.unacceptable = true;
            return out;
        }
        const cJSON *jt = cJSON_GetObjectItemCaseSensitive(root, "t");
        if (!non_empty_string(jt)) {
            cJSON_Delete(root);
            continue;
        }
        const std::string t(jt->valuestring);
        const cJSON *jseq = cJSON_GetObjectItemCaseSensitive(root, "seq");
        bool seq_ok = cJSON_IsNumber(jseq) && jseq->valuedouble >= 1.0 &&
                      jseq->valuedouble <= kMaxSeq &&
                      (double)(long long)jseq->valuedouble == jseq->valuedouble;
        const cJSON *jts = cJSON_GetObjectItemCaseSensitive(root, "timestamp");
        const bool ts_ok = cJSON_IsNumber(jts) && jts->valuedouble >= 0.0 &&
                           jts->valuedouble <= kMaxTimestamp;
        if (!seq_ok || !ts_ok) {
            cJSON_Delete(root);
            continue;
        }
        if (t != "msg") {
            cJSON_Delete(root); // meta/event ya da bilinmeyen t: sayılmaz
            continue;
        }
        const cJSON *ju = cJSON_GetObjectItemCaseSensitive(root, "message_uid");
        if (!non_empty_string(ju) || !is_lower_hex32(std::string(ju->valuestring))) {
            cJSON_Delete(root);
            continue;
        }
        const cJSON *jrole = cJSON_GetObjectItemCaseSensitive(root, "role");
        if (!non_empty_string(jrole)) {
            cJSON_Delete(root);
            continue;
        }
        // R27-U6: load_session_text ile aynı rol whitelist'i (sistem istemi hariç
        // sözleşmesi korunur: system artık kabul edilen satır değil).
        const std::string role_s(jrole->valuestring);
        if (role_s != "user" && role_s != "assistant" && role_s != "tool") {
            cJSON_Delete(root);
            continue;
        }
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "redaction_error"))) {
            cJSON_Delete(root);
            continue;
        }
        if (!seen_uids.insert(std::string(ju->valuestring)).second) {
            cJSON_Delete(root); // idempotent yükleme: tekrar eden uid atlanır
            continue;
        }
        ++out.msg_lines;
        if (!have_title && role_s == "user") {
            const cJSON *content = cJSON_GetObjectItemCaseSensitive(root, "content");
            if (cJSON_IsString(content) && content->valuestring != 0) {
                out.title = make_title(std::string(content->valuestring), api_key);
                have_title = true;
            }
        }
        cJSON_Delete(root);
    }
    return out;
}

bool summary_newest_first(const SessionSummary &a, const SessionSummary &b) {
    if (a.modified_unix != b.modified_unix)
        return a.modified_unix > b.modified_unix;
    return a.id < b.id; // eşit zaman: deterministik sıra
}
std::string message_role(const std::string &json) {
    const char *end = 0;
    cJSON *o = cJSON_ParseWithLengthOpts(json.c_str(), json.size() + 1, &end, 1);
    if (o == 0)
        return std::string();
    std::string role;
    if (cJSON_IsObject(o)) {
        const cJSON *it = cJSON_GetObjectItemCaseSensitive(o, "role");
        if (cJSON_IsString(it) && it->valuestring != 0)
            role = it->valuestring;
    }
    cJSON_Delete(o);
    return role;
}

} // namespace

bool list_sessions(const Target &t, size_t max_count, std::vector<SessionSummary> &out,
                   std::string &error) {
    out.clear();
    error.clear();
    if (max_count == 0)
        return true;
    if (t.home.empty()) {
        error = L("RASAT_HOME (exe folder) could not be determined", "RASAT_HOME (exe klasörü) belirlenemedi");
        return false;
    }
    const std::string dir8 = join_path(t.home, "sessions");
    const std::wstring wdir = wide_from_utf8(dir8);
    if (wdir.empty()) {
        error = L("invalid session folder path", "oturum klasörü yolu geçersiz");
        return false;
    }
    const std::wstring wpattern = long_path_w(wdir) + L"\\*.jsonl";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wpattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        // Klasör yok: hata değil, boş liste (sessions henüz oluşmamış olabilir).
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
            return true;
        error = std::string(L("session folder could not be listed (Win32 ", "oturum klasörü listelenemedi (Win32 ")) + std::to_string((unsigned long)e) + ")";
        return false;
    }
    std::vector<SessionSummary> found;
    // r19-U03: ÖNCE dosya zamanına göre sırala, SONRA yalnız en yeni max_count
    // (+ küçük marj) dosyayı aç/ayrıştır. Eski davranış her .jsonl dosyasını açıp
    // 3 kez ayrıştırıyordu (GUI bunu her tur sonunda UI iş parçacığında çağırır).
    struct Candidate {
        std::string name;
        std::string id;
        unsigned long long file_time;
    };
    std::vector<Candidate> cands;
    do {
        const std::wstring wname(fd.cFileName);
        if (wname == L"." || wname == L"..")
            continue;
        const std::string name = utf8_from_wide(wname);
        // Yalnız <16 hex>.jsonl; başka adlar (yedek, geçici) listelenmez.
        if (name.size() != 22 || name.compare(16, 6, ".jsonl") != 0)
            continue;
        const std::string id = name.substr(0, 16);
        if (!valid_session_id(id))
            continue;
        Candidate c;
        c.name = name;
        c.id = id;
        ULARGE_INTEGER u;
        u.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        u.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        c.file_time = (unsigned long long)u.QuadPart;
        cands.push_back(c);
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    const size_t parse_limit = (max_count > (size_t)-1 - kListReadMargin)
                                   ? (size_t)-1
                                   : max_count + kListReadMargin;
    std::sort(cands.begin(), cands.end(), [](const Candidate &a, const Candidate &b) {
        if (a.file_time != b.file_time)
            return a.file_time > b.file_time;
        return a.id < b.id;
    });
    if (cands.size() > parse_limit)
        cands.resize(parse_limit);

    for (size_t ci = 0; ci < cands.size(); ++ci) {
        const std::string abs = join_path(dir8, cands[ci].name.c_str());
        std::string head;
        unsigned long long size = 0;
        unsigned long long mtime = 0;
        std::string why;
        // Okunamayan dosya (reparse, sert bağ, klasör, 64 MiB üstü, erişim) atlanır.
        if (!read_session_head(t.home, abs, kSessionHeadBytes, head, size, mtime, why))
            continue;
        // Tek ayrıştırma (satır başına bir cJSON): başlık + mesaj sayısı + yinelenen
        // anahtar taraması birlikte. Yinelenen anahtarlı dosya listelenmez.
        const HeadScan scan = scan_head(head, t.cfg.api_key);
        if (scan.unacceptable)
            continue;
        SessionSummary s;
        s.id = cands[ci].id;
        s.modified_unix = mtime;
        s.title = scan.title;
        // 256 KiB'tan büyük dosyada sayı baştaki satırlardan tahmindir (raporda not).
        s.message_count = scan.msg_lines;
        found.push_back(s);
    }

    std::sort(found.begin(), found.end(), summary_newest_first);
    if (found.size() > max_count)
        found.resize(max_count);
    out.swap(found);
    return true;
}

bool setup_resumed_session(const Target &t, const std::string &cwd_utf8,
                           const std::string &session_id, AgentConfig &cfg, AgentUi &ui,
                           std::vector<std::string> &notes,
                           std::vector<std::string> &history_out, std::string &error) {
    history_out.clear();
    error.clear();
    if (!valid_session_id(session_id)) {
        error = L("invalid session id (16 lowercase hex expected)", "geçersiz oturum kimliği (16 küçük hex bekleniyor)");
        return false;
    }
    if (t.home.empty()) {
        error = L("RASAT_HOME (exe folder) could not be determined", "RASAT_HOME (exe klasörü) belirlenemedi");
        return false;
    }
    const std::string path =
        join_path(join_path(t.home, "sessions"), (session_id + ".jsonl").c_str());
    if (!path_exists(path)) {
        error = std::string(L("session file not found: ", "oturum dosyası bulunamadı: ")) + session_id;
        return false;
    }

    std::shared_ptr<SessionWriteState> w(new SessionWriteState());
    std::string e;
    // open(): var olan dosyayı ekleme konumunda açar; yarım kuyruğa dokunmaz
    // (R27-U5: '\n', ilk başarılı eklemede yazılır).
    if (!w->file.open(t.home, path, e, &notes)) {
        error = std::string(L("session file could not be opened: ", "oturum dosyası açılamadı: ")) + sanitize_output(e);
        return false;
    }
    std::string raw;
    if (!w->file.read_all(raw, e)) {
        w->file.close();
        error = std::string(L("session file could not be read: ", "oturum dosyası okunamadı: ")) + sanitize_output(e);
        return false;
    }
    // r19-K01: yinelenen JSON anahtarı taşıyan dosya fail-closed reddedilir. cJSON
    // ilk anahtarı okurken API son değeri uygular; aradaki fark gizli bir
    // role:"system" enjeksiyonu (ve dahili alan sızması) demektir.
    long long dup_line = 0;
    if (find_duplicate_key_line(raw, dup_line)) {
        w->file.close();
        error = std::string(L("session file rejected: line ", "oturum dosyası reddedildi: satır ")) + std::to_string(dup_line) + L(" contains a duplicate JSON key", " yinelenen JSON anahtarı taşıyor");
        return false;
    }
    const SessionLoad load = load_session_text(raw);
    w->seq = load.last_seq;
    if (load.truncated_tail)
        notes.push_back(L("the session file ended with a partial line; that line was skipped", "oturum dosyası yarım satırla bitiyordu; o satır atlandı"));
    if (load.skipped > 0)
        notes.push_back(std::string(L("session file: ", "oturum dosyasında ")) + std::to_string(load.skipped) + L(" unreadable line(s) were skipped", " satır okunamadı, atlandı"));

    // history_out: dosya sırasıyla API mesajları; sistem istemi HARİÇ (AgentSession
    // kendi sistem istemini kurar).
    for (size_t i = 0; i < load.messages.size(); ++i) {
        if (message_role(load.messages[i]) == "system")
            continue;
        history_out.push_back(load.messages[i]);
    }

    setup_agent_common(t, cwd_utf8, cfg, notes);
    bind_session_writer(t, w, ui);
    // r19-O03 (madde 2): sürdürmede disk yazıcısı, restore_history BAŞARILI olana
    // kadar kapalıdır. Böylece (a) başarısız sürdürme (bozuk/kötü niyetli dosya)
    // diske hiçbir şey yazmaz, dosya şişmez; (b) başarılı sürdürmede arşivde zaten
    // bulunan gizli sistem istemi satırı TEKRAR yazılmaz. Yazıcı, AgentSession'ın
    // restore sonucunu bildiren ui.on_restore_done çağrısıyla açılır.
    {
        std::shared_ptr<bool> armed(new bool(false));
        const std::function<void(const std::string &)> sink = ui.on_history;
        if (sink) {
            ui.on_history = [sink, armed](const std::string &message_json) {
                if (!*armed)
                    return;
                if (message_role(message_json) == "system")
                    return; // oturum arşivinde sistem istemi satırı zaten var
                sink(message_json);
            };
            ui.on_restore_done = [armed](bool ok) {
                if (ok)
                    *armed = true;
            };
        }
    }
    return true;
}

} // namespace rasat
