// Rasat Agent — oturum JSONL satır kodlama/çözme (v0.0.4) uygulaması.
// Platformdan bağımsız: <windows.h> yok, dosya/saat erişimi yok, istisna fırlatmaz
// (bellek yetersizliği bool dönüşüyle bildirilir; cJSON NULL dönerse hata metni üretilir).
#include "core/session_log.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "cJSON.h"
#include "core/text.h"

namespace rasat {
namespace {

// Satır bayt sınırı: kSessionMaxLineBytes (session_log.h). YAZMA ve OKUMA aynı
// sabiti kullanır; sınırı aşan mesaj kısaltılıp işaretlenir (simetri).
const char *const kTruncationMarker = " [kisaltildi]";
// seq için üst sınır (double tam sayı hassasiyeti).
const double kMaxSeq = 9.0e15;
const double kMaxTimestamp = 1.0e15;

const char *const kInternalKeys[] = {"t", "seq", "timestamp", "message_uid"};

bool is_internal_key(const char *key) {
    if (key == 0)
        return false;
    for (size_t i = 0; i < sizeof(kInternalKeys) / sizeof(kInternalKeys[0]); ++i) {
        if (std::strcmp(key, kInternalKeys[i]) == 0)
            return true;
    }
    return false;
}

// Nesnenin üst düzeyinde dahili alan var mı? Varsa adı döner.
bool internal_key_present(const cJSON *obj, const char *&which) {
    for (const cJSON *it = obj != 0 ? obj->child : 0; it != 0; it = it->next) {
        if (is_internal_key(it->string)) {
            which = it->string;
            return true;
        }
    }
    return false;
}

bool is_lower_hex(const std::string &s) {
    if (s.size() != 32)
        return false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}

void add_warning(SessionLoad &out, long long line, const std::string &text) {
    SessionWarning w;
    w.line = line;
    w.text = text;
    out.warnings.push_back(w);
}

// JSON satırının "seq" alanı: 1'den büyük ya da eşit, tam sayı.
bool json_seq(const cJSON *root, long long &seq_out) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(root, "seq");
    if (!cJSON_IsNumber(it))
        return false;
    const double d = it->valuedouble;
    if (!(d >= 1.0) || d > kMaxSeq)
        return false;
    const long long v = (long long)d;
    if ((double)v != d)
        return false;
    seq_out = v;
    return true;
}

// JSON satırının "timestamp" alanı: UTC saniye, negatif olamaz (NaN elenir).
bool json_timestamp(const cJSON *root, double &ts_out) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(root, "timestamp");
    if (!cJSON_IsNumber(it))
        return false;
    const double d = it->valuedouble;
    if (!(d >= 0.0) || d > kMaxTimestamp)
        return false;
    ts_out = d;
    return true;
}

bool non_empty_string(const cJSON *it) {
    return cJSON_IsString(it) && it->valuestring != 0 && it->valuestring[0] != '\0';
}

// R27-U6: nesne ağacında (iç içe dahil) yinelenen anahtar var mı? cJSON hepsini
// bağlı listede tutar; son-kazanır ayrıştırıcılar (Python/API) ilk değeri yutar.
// Yükleyici tek başına fail-closed olmalı: çağıran zinciri bu denetimi atlayamaz.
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
            std::sort(keys.begin(), keys.end(),
                      [](const char *a, const char *b) { return std::strcmp(a, b) < 0; });
            for (size_t i = 1; i < keys.size(); ++i) {
                if (std::strcmp(keys[i - 1], keys[i]) == 0)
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

// Satırı (sonunda '\n' olmadan) serileştirir; satır sonu kaçmamışsa hata.
bool serialize_line(cJSON *line, std::string &out, std::string &error) {
    char *s = cJSON_PrintUnformatted(line);
    if (s == 0) {
        error = "bellek yetersiz: satır serileştirilemedi";
        return false;
    }
    out.assign(s);
    cJSON_free(s);
    if (out.find('\n') != std::string::npos || out.find('\r') != std::string::npos) {
        out.clear();
        error = "satırda ham satır sonu oluştu";
        return false;
    }
    return true;
}

// Ağaçtaki en uzun metin değerini (iç içe diziler dahil) bulur.
void find_longest_string(cJSON *node, cJSON *&parent, cJSON *&victim, size_t &best) {
    for (cJSON *it = node->child; it != 0; it = it->next) {
        if (cJSON_IsString(it) && it->valuestring != 0) {
            const size_t len = std::strlen(it->valuestring);
            if (len > best) {
                best = len;
                victim = it;
                parent = node;
            }
        }
        if (it->child != 0)
            find_longest_string(it, parent, victim, best);
    }
}

// Sınırı aşan satırı kısaltır: en uzun metin değeri UTF-8 sınırından kesilir ve
// kısaltma işareti eklenir. Böylece yazılan satır her zaman sınırın altında ve
// geri okunabilir kalır (r10-O03).
bool shrink_line(cJSON *line, size_t over) {
    cJSON *parent = 0;
    cJSON *victim = 0;
    size_t best = 0;
    find_longest_string(line, parent, victim, best);
    if (victim == 0 || parent == 0 || best == 0)
        return false;
    size_t cut = over + over / 8 + 64;
    if (cut > best)
        cut = best;
    std::string t = utf8_truncate(std::string(victim->valuestring), best - cut);
    t += kTruncationMarker;
    cJSON *rep = cJSON_CreateString(t.c_str());
    if (rep == 0)
        return false;
    bool ok = false;
    if (cJSON_IsObject(parent))
        ok = cJSON_ReplaceItemInObjectCaseSensitive(parent, victim->string, rep) != 0;
    else
        ok = cJSON_ReplaceItemViaPointer(parent, victim, rep) != 0;
    if (!ok) {
        cJSON_Delete(rep);
        return false;
    }
    return true;
}

// Dahili alanları atıp satırı (sonunda '\n' olmadan) üretir. Satır
// kSessionMaxLineBytes sınırını aşarsa kısaltılıp işaretlenir; kısaltılamazsa
// satır yazılmaz (diske okunamayan satır düşmez).
bool join_line(cJSON *line, std::string &out, std::string &error) {
    for (int pass = 0; pass < 16; ++pass) {
        if (!serialize_line(line, out, error)) {
            cJSON_Delete(line);
            return false;
        }
        if (out.size() <= kSessionMaxLineBytes) {
            cJSON_Delete(line);
            return true;
        }
        if (!shrink_line(line, out.size() - kSessionMaxLineBytes))
            break;
    }
    cJSON_Delete(line);
    out.clear();
    error = "satır sınırı aşıldı ve kısaltılamadı (yazılmadı)";
    return false;
}

bool check_seq_timestamp(long long seq, double timestamp_utc, std::string &error) {
    if (seq < 1) {
        error = "seq 1'den küçük olamaz";
        return false;
    }
    if (!(timestamp_utc >= 0.0) || timestamp_utc > kMaxTimestamp) {
        error = "timestamp geçersiz (UTC saniye, negatif olamaz)";
        return false;
    }
    return true;
}

} // namespace

std::string format_session_timestamp(double timestamp_utc) {
    if (!(timestamp_utc > 0.0))
        timestamp_utc = 0.0;
    if (timestamp_utc > kMaxTimestamp)
        timestamp_utc = kMaxTimestamp;
    unsigned long long sec = (unsigned long long)timestamp_utc;
    double frac = timestamp_utc - (double)sec;
    long long ms = (long long)(frac * 1000.0 + 0.5);
    if (ms >= 1000) {
        ++sec;
        ms -= 1000;
    }
    char buf[48];
    std::snprintf(buf, sizeof buf, "%llu.%03lld", sec, (long long)ms);
    return std::string(buf);
}

bool valid_message_uid(const std::string &uid) { return is_lower_hex(uid); }

bool encode_msg_line(const std::string &api_message_json, long long seq, double timestamp_utc,
                     const std::string &message_uid, std::string &line_utf8, std::string &error) {
    line_utf8.clear();
    error.clear();
    if (!check_seq_timestamp(seq, timestamp_utc, error))
        return false;
    if (!valid_message_uid(message_uid)) {
        error = "message_uid 32 küçük hex olmalı";
        return false;
    }
    if (api_message_json.empty()) {
        error = "mesaj JSON'u boş";
        return false;
    }
    if (api_message_json.find('\0') != std::string::npos) {
        error = "mesaj JSON'unda NUL baytı var";
        return false;
    }

    const char *end = 0;
    cJSON *msg = cJSON_ParseWithLengthOpts(api_message_json.c_str(), api_message_json.size() + 1,
                                           &end, 1);
    if (msg == 0) {
        error = "mesaj JSON'u çözülemedi";
        return false;
    }
    if (!cJSON_IsObject(msg)) {
        cJSON_Delete(msg);
        error = "mesaj JSON'u nesne değil";
        return false;
    }
    const char *bad = 0;
    if (internal_key_present(msg, bad)) {
        error = std::string("mesajda dahili alan var: ") + (bad != 0 ? bad : "?");
        cJSON_Delete(msg);
        return false;
    }
    if (!non_empty_string(cJSON_GetObjectItemCaseSensitive(msg, "role"))) {
        cJSON_Delete(msg);
        error = "mesajda geçerli \"role\" alanı yok";
        return false;
    }

    cJSON *line = cJSON_CreateObject();
    if (line == 0) {
        cJSON_Delete(msg);
        error = "bellek yetersiz: satır oluşturulamadı";
        return false;
    }
    bool ok = cJSON_AddStringToObject(line, "t", "msg") != 0;
    ok = ok && cJSON_AddNumberToObject(line, "seq", (double)seq) != 0;
    ok = ok && cJSON_AddNumberToObject(line, "timestamp", timestamp_utc) != 0;
    ok = ok && cJSON_AddStringToObject(line, "message_uid", message_uid.c_str()) != 0;
    for (cJSON *it = msg->child; it != 0 && ok; it = it->next) {
        if (it->string == 0) {
            ok = false;
            break;
        }
        cJSON *dup = cJSON_Duplicate(it, 1);
        if (dup == 0) {
            ok = false;
            break;
        }
        if (!cJSON_AddItemToObject(line, it->string, dup)) {
            cJSON_Delete(dup);
            ok = false;
        }
    }
    cJSON_Delete(msg);
    if (!ok) {
        cJSON_Delete(line);
        error = "bellek yetersiz: satır oluşturulamadı";
        return false;
    }
    return join_line(line, line_utf8, error);
}

bool encode_event_line(const char *type, const std::string &fields_json, long long seq,
                       double timestamp_utc, std::string &line_utf8, std::string &error) {
    line_utf8.clear();
    error.clear();
    if (type == 0 || (std::strcmp(type, "meta") != 0 && std::strcmp(type, "event") != 0)) {
        error = "t yalnız \"meta\" ya da \"event\" olabilir";
        return false;
    }
    if (!check_seq_timestamp(seq, timestamp_utc, error))
        return false;

    cJSON *fields = 0;
    if (!fields_json.empty()) {
        if (fields_json.find('\0') != std::string::npos) {
            error = "ek alanlar JSON'unda NUL baytı var";
            return false;
        }
        const char *end = 0;
        fields = cJSON_ParseWithLengthOpts(fields_json.c_str(), fields_json.size() + 1, &end, 1);
        if (fields == 0) {
            error = "ek alanlar JSON'u çözülemedi";
            return false;
        }
        if (!cJSON_IsObject(fields)) {
            cJSON_Delete(fields);
            error = "ek alanlar JSON'u nesne değil";
            return false;
        }
        const char *bad = 0;
        if (internal_key_present(fields, bad)) {
            error = std::string("ek alanlarda dahili alan var: ") + (bad != 0 ? bad : "?");
            cJSON_Delete(fields);
            return false;
        }
    }

    cJSON *line = cJSON_CreateObject();
    if (line == 0) {
        cJSON_Delete(fields);
        error = "bellek yetersiz: satır oluşturulamadı";
        return false;
    }
    bool ok = cJSON_AddStringToObject(line, "t", type) != 0;
    ok = ok && cJSON_AddNumberToObject(line, "seq", (double)seq) != 0;
    ok = ok && cJSON_AddNumberToObject(line, "timestamp", timestamp_utc) != 0;
    for (cJSON *it = (fields != 0 ? fields->child : 0); it != 0 && ok; it = it->next) {
        cJSON *dup = (it->string != 0) ? cJSON_Duplicate(it, 1) : 0;
        if (dup == 0) {
            ok = false;
            break;
        }
        if (!cJSON_AddItemToObject(line, it->string, dup)) {
            cJSON_Delete(dup);
            ok = false;
        }
    }
    cJSON_Delete(fields);
    if (!ok) {
        cJSON_Delete(line);
        error = "bellek yetersiz: satır oluşturulamadı";
        return false;
    }
    return join_line(line, line_utf8, error);
}

SessionLoad load_session_text(const std::string &text_utf8) {
    SessionLoad out;
    std::set<std::string> seen_uids;
    long long prev_seq = 0;
    bool have_seq = false;
    size_t pos = 0;
    long long line_no = 0;

    while (pos < text_utf8.size()) {
        const size_t nl = text_utf8.find('\n', pos);
        const bool terminated = nl != std::string::npos;
        std::string line = text_utf8.substr(pos, terminated ? nl - pos : std::string::npos);
        pos = terminated ? nl + 1 : text_utf8.size();
        ++line_no;
        out.line_count = line_no;

        // Yarım son satır: '\n' yok. JSON çözülse bile "tamam" sayılmaz (elektrik/USB
        // kesintisinde son satır güvenilmez); önceki satırlar korunur.
        if (!terminated) {
            out.truncated_tail = true;
            ++out.skipped;
            add_warning(out, line_no, "dosya sonu yarım satır ('\\n' ile bitmiyor), atlandı");
            break;
        }
        // CRLF ile yazılmış dosyada satır sonu '\r'siz değerlendirilir.
        while (!line.empty() && line[line.size() - 1] == '\r')
            line.erase(line.size() - 1);

        if (line.empty()) {
            ++out.skipped;
            add_warning(out, line_no, "boş satır atlandı");
            continue;
        }
        if (line.size() > kSessionMaxLineBytes) {
            ++out.skipped;
            add_warning(out, line_no, "satır 8 MiB sınırını aşıyor, atlandı");
            continue;
        }
        if (line.find('\0') != std::string::npos) {
            ++out.skipped;
            add_warning(out, line_no, "satırda NUL baytı var, atlandı");
            continue;
        }

        const char *end = 0;
        cJSON *root = cJSON_ParseWithLengthOpts(line.c_str(), line.size() + 1, &end, 1);
        if (root == 0) {
            ++out.skipped;
            add_warning(out, line_no, "JSON çözülemedi, satır atlandı");
            continue;
        }
        if (!cJSON_IsObject(root)) {
            cJSON_Delete(root);
            ++out.skipped;
            add_warning(out, line_no, "JSON nesnesi değil, satır atlandı");
            continue;
        }

        const cJSON *jt = cJSON_GetObjectItemCaseSensitive(root, "t");
        if (!non_empty_string(jt)) {
            cJSON_Delete(root);
            ++out.skipped;
            add_warning(out, line_no, "\"t\" alanı yok ya da geçersiz, satır atlandı");
            continue;
        }
        const std::string t(jt->valuestring);

        long long seq = 0;
        if (!json_seq(root, seq)) {
            cJSON_Delete(root);
            ++out.skipped;
            add_warning(out, line_no, "\"seq\" geçersiz (1'den büyük tam sayı olmalı), satır atlandı");
            continue;
        }
        double ts = 0.0;
        if (!json_timestamp(root, ts)) {
            cJSON_Delete(root);
            ++out.skipped;
            add_warning(out, line_no, "\"timestamp\" geçersiz (UTC saniye), satır atlandı");
            continue;
        }

        if (have_seq && seq <= prev_seq) {
            char buf[128];
            std::snprintf(buf, sizeof buf,
                          "seq sırası bozuk: %lld (önceki %lld); kayıt korundu", seq, prev_seq);
            add_warning(out, line_no, buf);
        }
        if (seq > out.last_seq)
            out.last_seq = seq;
        have_seq = true;
        prev_seq = seq;

        // R27-U6: yinelenen anahtar taşıyan satır (iç içe dahil) atlanır;
        // seq takibi yukarıda korunduğu için ekleme seq'i sürekliliğini yitirmez.
        if (object_has_duplicate_keys(root)) {
            cJSON_Delete(root);
            ++out.skipped;
            add_warning(out, line_no, "satır yinelenen JSON anahtarı taşıyor, atlandı");
            continue;
        }

        if (t == "meta" || t == "event") {
            cJSON_Delete(root);
            continue;
        }
        if (t != "msg") {
            cJSON_Delete(root);
            ++out.skipped;
            add_warning(out, line_no, "bilinmeyen \"t\" değeri, satır atlandı");
            continue;
        }

        const cJSON *ju = cJSON_GetObjectItemCaseSensitive(root, "message_uid");
        if (!non_empty_string(ju) || !valid_message_uid(std::string(ju->valuestring))) {
            cJSON_Delete(root);
            ++out.skipped;
            add_warning(out, line_no, "\"message_uid\" geçersiz (32 küçük hex), satır atlandı");
            continue;
        }
        const std::string uid(ju->valuestring);
        // R27-U6: rol whitelist'i yükleyicinin kendisinde (system/developer dahil).
        {
            const cJSON *jr = cJSON_GetObjectItemCaseSensitive(root, "role");
            const std::string role = non_empty_string(jr) ? std::string(jr->valuestring) : std::string();
            if (role != "user" && role != "assistant" && role != "tool") {
                cJSON_Delete(root);
                ++out.skipped;
                add_warning(out, line_no,
                            "msg satırında rol user/assistant/tool değil, satır atlandı");
                continue;
            }
        }
        // Redaksiyon hatası yer tutucusu (redact.cpp kRedactionErrorLine) geçmişe
        // sistem mesajı olarak geri yüklenmez.
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "redaction_error"))) {
            cJSON_Delete(root);
            ++out.skipped;
            add_warning(out, line_no, "redaksiyon hatası kaydı, satır atlandı");
            continue;
        }
        if (!seen_uids.insert(uid).second) {
            cJSON_Delete(root);
            ++out.skipped;
            add_warning(out, line_no, "message_uid tekrar etti (" + uid + "), satır atlandı");
            continue;
        }

        // Dahili alanlar API mesajına sızmaz.
        for (size_t i = 0; i < sizeof(kInternalKeys) / sizeof(kInternalKeys[0]); ++i)
            cJSON_DeleteItemFromObjectCaseSensitive(root, kInternalKeys[i]);

        char *s = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        if (s == 0) {
            ++out.skipped;
            add_warning(out, line_no, "mesaj serileştirilemedi, satır atlandı");
            continue;
        }
        out.messages.push_back(std::string(s));
        cJSON_free(s);
    }

    return out;
}

} // namespace rasat
