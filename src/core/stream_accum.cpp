#include "stream_accum.h"

#include "cJSON.h"
#include "json_guard.h"

namespace rasat {

namespace {

// Saglayici index'leri icin makul ust sinir (1e30 gibi degerler reddedilir).
const double kMaxProviderIndex = 65535.0;
// arguments canli dogrulama esigi: bundan buyuk tamponlarda her parcada JSON
// yeniden ayristirmak O(n^2) olur; nihai dogrulama finalize_arguments()'ta.
const size_t kLiveValidateLimit = 65536;

const cJSON *obj_get(const cJSON *o, const char *name) {
    if (o == 0 || !cJSON_IsObject(o))
        return 0;
    return cJSON_GetObjectItemCaseSensitive(o, name);
}

bool get_string(const cJSON *it, std::string &out) {
    if (it == 0 || !cJSON_IsString(it) || it->valuestring == 0)
        return false;
    out.assign(it->valuestring);
    return true;
}

// Negatif, kesirli, asan veya sayi olmayan degerleri reddeder (double->int UB yok).
bool get_count(const cJSON *it, long long &out) {
    if (it == 0 || !cJSON_IsNumber(it))
        return false;
    const double d = cJSON_GetNumberValue(it);
    if (!(d >= 0.0) || d > 9.0e15) // NaN/inf/negatif reddedilir
        return false;
    const long long v = (long long)d;
    if ((double)v != d)
        return false;
    out = v;
    return true;
}

bool is_blank(const std::string &s) {
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            return false;
    }
    return true;
}

// arguments tek basina gecerli bir JSON NESNESI mi? Onarim yapilmaz.
// Ilkel degerler ("null", "123", "[...]") araç argumani sayilmaz (U4).
// Gomulu NUL reddedilir; sondan bosluk disinda artik bayt kalirsa gecersizdir.
bool is_valid_json_object(const std::string &text) {
    if (text.empty())
        return false;
    if (text.find('\0') != std::string::npos)
        return false;
    // R7-K02: dis JSON'da cift kacisli gelen \\u0000 / \\u000g burada tek kacisa
    // donusur; ic arguman nesnesi de NUL/gecersiz u-kacisina karsi denetlenir.
    if (json_has_nul_escape(text))
        return false;
    const char *end = 0;
    cJSON *root = cJSON_ParseWithLengthOpts(text.data(), text.size() + 1, &end, 1);
    if (root == 0)
        return false;
    const bool ok = cJSON_IsObject(root) != 0;
    cJSON_Delete(root);
    return ok;
}

// {"error":{"message":...}}, {"error":"..."} biciminden kisa mesaj.
// error alani yok/null/false/bos ise "" (sahte hata uretilmez, O1).
std::string error_message(const cJSON *root) {
    const cJSON *err = obj_get(root, "error");
    if (err == 0 || cJSON_IsNull(err) || cJSON_IsFalse(err))
        return std::string();
    std::string msg;
    if (cJSON_IsString(err)) {
        if (get_string(err, msg))
            return msg; // bos metin: hata yok
        return "bilinmeyen API hatasi";
    }
    if (cJSON_IsObject(err)) {
        if (get_string(obj_get(err, "message"), msg) && !msg.empty())
            return msg;
        if (get_string(obj_get(err, "code"), msg) && !msg.empty())
            return msg;
        return "bilinmeyen API hatasi";
    }
    return "bilinmeyen API hatasi";
}

// "event: error" olayinin data govdesinden okunabilir mesaj.
std::string sse_error_text(const std::string &data) {
    if (data.empty() || data.find('\0') != std::string::npos)
        return "bilinmeyen API hatasi";
    const char *end = 0;
    cJSON *root = cJSON_ParseWithLengthOpts(data.data(), data.size() + 1, &end, 1);
    if (root == 0) {
        std::string raw = data.substr(0, 200);
        return raw.empty() ? std::string("bilinmeyen API hatasi") : raw;
    }
    std::string msg = error_message(root);
    cJSON_Delete(root);
    if (msg.empty())
        msg = "bilinmeyen API hatasi";
    return msg;
}

bool has_tool_calls_delta(const cJSON *delta) {
    const cJSON *tc = obj_get(delta, "tool_calls");
    if (tc == 0 || cJSON_IsNull(tc))
        return false;
    return !cJSON_IsArray(tc) || cJSON_GetArraySize(tc) > 0; // dizi disi tur da sayilir
}

bool is_executable_finish_reason(const std::string &fr) {
    return fr == "tool_calls" || fr == "stop" || fr == "function_call";
}

} // namespace

StreamAccumulator::StreamAccumulator() {
    parser_.set_handler([this](const SseEvent &ev) { handle_sse_event(ev); });
}

void StreamAccumulator::reset() {
    parser_.reset();
    content_.clear();
    reasoning_.clear();
    finish_reason_.clear();
    error_.clear();
    rejection_reason_.clear();
    rejection_count_ = 0;
    argument_rejection_ = false;
    calls_.clear();
    usage_ = TokenUsage();
    parse_errors_ = 0;
    finish_seen_ = false;
    ended_ = false;
    saw_done_ = false;
}

void StreamAccumulator::set_on_text(TextHandler handler) { on_text_ = handler; }

void StreamAccumulator::feed(const std::string &bytes) { feed(bytes.data(), bytes.size()); }

void StreamAccumulator::feed(const char *bytes, size_t len) {
    if (ended_)
        return;
    parser_.feed(bytes, len);
    if (parser_.overflow()) {
        note_rejection("SSE olay boyutu siniri asildi");
        ended_ = true;
    }
}

void StreamAccumulator::feed_data(const std::string &payload) {
    if (ended_)
        return;
    // Dogrudan feed_data() cagrisi da olay boyutu tavanina uyar (Y-U2).
    if (payload.size() > kMaxEventBytes) {
        abort_stream("SSE olay boyutu siniri asildi");
        return;
    }
    if (payload == "[DONE]") {
        saw_done_ = true;
        ended_ = true;
        if (!finish_seen_)
            note_rejection("akis finish_reason olmadan kesildi");
        finalize_arguments();
        return;
    }
    apply_chunk(payload);
}

void StreamAccumulator::handle_sse_event(const SseEvent &ev) {
    // R6-K3: EOF'ta bos satirla bitmemis olay yarim akistir; yalniz [DONE]
    // sonlandiricisi tolere edilir, digerleri islenmeden reddedilir.
    if (in_eof_flush_) {
        const bool is_message = ev.type.empty() || ev.type == "message";
        if (!(is_message && ev.data == "[DONE]")) {
            if (!ev.data.empty() || !ev.type.empty())
                note_rejection("SSE olayi bos satirla bitmeden akis kapandi");
            return;
        }
    }
    // "event: ping/keepalive" gibi mesaj olmayan olaylar yok sayilir (U5).
    if (!ev.type.empty() && ev.type != "message") {
        if (ev.type == "error") {
            error_ = sse_error_text(ev.data);
            note_rejection("SSE error olayi");
        }
        return;
    }
    if (ev.data.empty())
        return;
    feed_data(ev.data);
}

void StreamAccumulator::end() {
    if (!ended_) {
        in_eof_flush_ = true;
        parser_.finish(); // yarim kalan olay: yalniz [DONE] kabul (R6-K3)
        in_eof_flush_ = false;
    }
    if (parser_.overflow())
        note_rejection("SSE olay boyutu siniri asildi");
    else if (!finish_seen_)
        note_rejection("akis finish_reason olmadan kesildi");
    ended_ = true;
    finalize_arguments();
}

void StreamAccumulator::apply_chunk(const std::string &json) {
    if (ended_)
        return;

    // Gomulu NUL: cJSON C-string sinirinda sessiz kesme yerine reddet (O3).
    if (json.find('\0') != std::string::npos) {
        ++parse_errors_;
        abort_stream("veri icinde NUL bayt");
        return;
    }
    // R6-K1: "\u0000" kacisi cJSON'da NUL'a cozulur; get_string C-string sinirinda
    // kirpar ve gecerli onek calisirdi. Fail-closed reddet.
    if (json_has_nul_escape(json)) {
        ++parse_errors_;
        abort_stream("veri icinde \\u0000 kacisi");
        return;
    }

    const char *end = 0;
    cJSON *root = cJSON_ParseWithLengthOpts(json.data(), json.size() + 1, &end, 1);
    if (root == 0) {
        // Y-K1: bozuk/kopuk parca sessizce atlanmaz; akis fail-closed reddedilir
        // (kalan parcalardan birlesen argumanla araç calistirilmasin).
        ++parse_errors_;
        note_rejection("bozuk JSON parcasi");
        return;
    }

    const std::string em = error_message(root);
    if (!em.empty()) {
        error_ = em;
        note_rejection("API hatasi");
    }

    // usage, bazi saglayicilarda choices:[] olan son parcada gelir.
    const cJSON *usage = obj_get(root, "usage");
    if (usage != 0 && cJSON_IsObject(usage)) {
        usage_.present = true;
        get_count(obj_get(usage, "prompt_tokens"), usage_.prompt_tokens);
        get_count(obj_get(usage, "completion_tokens"), usage_.completion_tokens);
        get_count(obj_get(usage, "total_tokens"), usage_.total_tokens);
    }

    const cJSON *choices = obj_get(root, "choices");
    if (choices != 0 && cJSON_IsArray(choices) && cJSON_GetArraySize(choices) > 0) {
        const cJSON *choice = cJSON_GetArrayItem(choices, 0);
        const cJSON *delta = obj_get(choice, "delta");
        std::string fr;
        const bool has_fr = get_string(obj_get(choice, "finish_reason"), fr) && !fr.empty();

        if (finish_seen_) {
            // K2: finish_reason'dan sonra gelen arac deltalari kabul edilmez.
            if (has_tool_calls_delta(delta))
                note_rejection("finish_reason sonrasi arac cagi delta'si");
        } else {
            if (delta != 0)
                apply_delta(delta);
            if (!ended_ && has_fr) {
                finish_reason_ = fr;
                finish_seen_ = true;
                // "length"/"content_filter"/bilinmeyen: tamamlanmis sayilmaz.
                if (!is_executable_finish_reason(fr))
                    note_rejection("finish_reason:" + fr);
                finalize_arguments();
            }
        }
    }

    cJSON_Delete(root);
}

void StreamAccumulator::apply_delta(const cJSON *delta) {
    std::string piece;

    if (get_string(obj_get(delta, "content"), piece) && !piece.empty()) {
        if (content_.size() + reasoning_.size() + piece.size() > kMaxTextBytes) {
            abort_stream("metin boyutu siniri asildi");
            return;
        }
        content_ += piece;
        if (on_text_)
            on_text_(piece);
    }

    // DeepSeek "reasoning_content", bazi saglayicilar "reasoning" kullanir;
    // ikisi de ayni ayri tampona birlesir, content'e karismaz. Ikisi birlikte
    // gelirse yalniz biri alinir (cift kopya yok, O3).
    // Bos string dolu alternatifi golgelememeli (Y-O3).
    if (get_string(obj_get(delta, "reasoning_content"), piece) && !piece.empty()) {
        if (content_.size() + reasoning_.size() + piece.size() > kMaxTextBytes) {
            abort_stream("metin boyutu siniri asildi");
            return;
        }
        reasoning_ += piece;
    } else if (get_string(obj_get(delta, "reasoning"), piece) && !piece.empty()) {
        if (content_.size() + reasoning_.size() + piece.size() > kMaxTextBytes) {
            abort_stream("metin boyutu siniri asildi");
            return;
        }
        reasoning_ += piece;
    }

    // R6-K2: alan yoksa/null ise arac cagrisi yok; dizi disi tur ya da nesne disi
    // eleman sessizce atlanmaz (aksi halde saglam kardes cagri kismi turda calisirdi).
    const cJSON *tool_calls = obj_get(delta, "tool_calls");
    if (tool_calls == 0 || cJSON_IsNull(tool_calls))
        return;
    if (!cJSON_IsArray(tool_calls)) {
        abort_stream("gecersiz tool_calls turu");
        return;
    }

    const int count = cJSON_GetArraySize(tool_calls);
    for (int i = 0; i < count; ++i) {
        const cJSON *tc = cJSON_GetArrayItem(tool_calls, i);
        if (tc == 0 || !cJSON_IsObject(tc)) {
            abort_stream("gecersiz tool_calls elemani");
            return;
        }

        // index: yoksa "yok" sayilir; kesirli/negatif/asan deger reddedilir (O3).
        bool has_index = false;
        int index = -1;
        const cJSON *idx = obj_get(tc, "index");
        if (idx != 0) {
            long long li = 0;
            if (!get_count(idx, li) || (double)li > kMaxProviderIndex) {
                abort_stream("gecersiz tool_calls index");
                return;
            }
            index = (int)li;
            has_index = true;
        }

        std::string id;
        const bool has_id = get_string(obj_get(tc, "id"), id) && !id.empty();

        // K3/Y-O1: id VARSA her zaman once id ile esle. id bulunamazsa index ile
        // esle ama yalniz o slotun id'si henuz bossa. id yoksa index ile; ikisi
        // de yoksa son slot. index'siz id'li parca, index'li son slotu ELE
        // GECIREMEZ.
        ToolCallAccum *slot = 0;
        if (has_id) {
            slot = find_by_id(id);
            if (slot == 0 && has_index) {
                ToolCallAccum *by_index = find_by_index(index);
                if (by_index != 0 && by_index->id.empty())
                    slot = by_index;
            }
            if (slot == 0 && !has_index && !calls_.empty() &&
                calls_.back().index == -1 && calls_.back().id.empty())
                slot = &calls_.back(); // idsiz/indexsiz son cagriya id tamamla
        } else if (has_index) {
            slot = find_by_index(index);
        } else {
            slot = calls_.empty() ? 0 : &calls_.back(); // ikisi de yok: son slot
        }
        if (slot == 0) {
            if (calls_.size() >= kMaxToolCalls) {
                abort_stream("tool_call sayisi siniri asildi");
                return;
            }
            ToolCallAccum fresh;
            fresh.index = has_index ? index : -1;
            calls_.push_back(fresh);
            slot = &calls_.back();
        }
        if (has_id && slot->id.empty())
            slot->id = id;

        const cJSON *fn = obj_get(tc, "function");
        if (fn == 0 || cJSON_IsNull(fn))
            continue;
        if (!cJSON_IsObject(fn)) {
            abort_stream("gecersiz tool_calls function turu");
            return;
        }
        std::string v;
        // name: ATAMA (bazi saglayicilar adi sonradan duzeltir).
        if (get_string(obj_get(fn, "name"), v) && !v.empty())
            slot->name = v;
        // arguments: parca parca gelir, birlestirilir.
        // Y-K2: string disindaki tur (nesne/dizi/sayi/bool) sessizce atlanmaz;
        // aksi halde finalize "{}" uydurup araci bos argumanla calistirirdi.
        const cJSON *arg_it = obj_get(fn, "arguments");
        if (arg_it != 0 && !cJSON_IsNull(arg_it) && !cJSON_IsString(arg_it)) {
            abort_stream("gecersiz tool_calls arguments turu");
            return;
        }
        if (get_string(arg_it, v)) {
            if (slot->arguments.size() + v.size() > kMaxArgumentsBytes) {
                abort_stream("arguments boyutu siniri asildi");
                return;
            }
            slot->arguments += v;
            // K2: canli dogrulama; buyuk tamponda maliyet icin sinirlidir.
            if (slot->arguments.size() <= kLiveValidateLimit)
                slot->invalid_args = !is_valid_json_object(slot->arguments);
            else
                slot->invalid_args = true;
        }
    }
}

ToolCallAccum *StreamAccumulator::find_by_id(const std::string &id) {
    for (size_t i = 0; i < calls_.size(); ++i) {
        if (!calls_[i].id.empty() && calls_[i].id == id)
            return &calls_[i];
    }
    return 0;
}

ToolCallAccum *StreamAccumulator::find_by_index(int index) {
    for (size_t i = calls_.size(); i > 0; --i) {
        if (calls_[i - 1].index == index)
            return &calls_[i - 1];
    }
    return 0;
}

void StreamAccumulator::finalize_arguments() {
    bool any_invalid = false;
    bool any_noname = false;
    for (size_t i = 0; i < calls_.size(); ++i) {
        ToolCallAccum &c = calls_[i];
        // Y-U2: "{}" yalniz tamamlanmis turda uydurulur; finish_reason gelmeden
        // kesilen akista ham arguments (bos) oldugu gibi kalir.
        if (finish_seen_ && is_blank(c.arguments))
            c.arguments = "{}"; // bos arguments gecerli bos nesne sayilir
        c.invalid_args = !is_valid_json_object(c.arguments);
        if (c.invalid_args)
            any_invalid = true;
        if (c.name.empty())
            any_noname = true;
    }
    if (!calls_.empty()) {
        // finalize_arguments finish/[DONE]/end'de tekrar cagrilir: red yalniz bir kez sayilir.
        if ((any_invalid || any_noname) && !argument_rejection_) {
            argument_rejection_ = true;
            note_rejection(any_invalid ? "arguments gecersiz JSON nesnesi" : "arac adi bos");
        }
    }
}

void StreamAccumulator::note_rejection(const std::string &reason) {
    ++rejection_count_;
    if (rejection_reason_.empty())
        rejection_reason_ = reason;
}

void StreamAccumulator::abort_stream(const std::string &reason) {
    note_rejection(reason);
    ended_ = true;
    parser_.abort();
}

bool StreamAccumulator::truncated() const {
    // "length"/"content_filter": saglayici ciktiyi kesti (icerik eksik olabilir).
    if (finish_reason_ == "length" || finish_reason_ == "content_filter")
        return true;
    return ended_ && !finish_seen_;
}

std::vector<ToolCallAccum> StreamAccumulator::executable_tool_calls() const {
    std::vector<ToolCallAccum> out;
    if (!complete() || !error_.empty() || rejected())
        return out;
    // Y-K1: tek bir bozuk JSON parcasi bile akisi calistirilamaz kilar
    // (kalan parcalardan birlesen argumanlarla araç calistirilmaz).
    if (parse_errors_ != 0)
        return out;
    if (!is_executable_finish_reason(finish_reason_))
        return out;
    // Kismi tur calistirilmaz: tum cagrilar gecerli olmali.
    for (size_t i = 0; i < calls_.size(); ++i) {
        if (calls_[i].invalid_args || calls_[i].name.empty())
            return out;
    }
    out = calls_;
    return out;
}

} // namespace rasat
