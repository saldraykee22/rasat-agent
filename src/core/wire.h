// Rasat Agent — kablo (wire) cevirici sozlesmesi (v0.1). Sabit sozlesme.
//
// Ic bicim OpenAI chat.completions olarak KALIR: agent_loop istegi chat.completions
// govdesi olarak kurar, StreamAccumulator chat.completions SSE akisi okur. Bu katman
// tasima sinirinda calisir:
//   istek : chat.completions govdesi  -> hedef API govdesi (translate_request_*)
//   akis  : hedef API SSE baytlari    -> sentetik chat.completions SSE baytlari
//           ("data: {choices:[{index:0,delta:{...},finish_reason:...}]}\n\n" ... "data: [DONE]\n\n")
// Boylece onay kapisi, arac dogrulamasi, boyut sinirlari ve redaksiyon degismeden
// tum kablo turlerinde gecerlidir.
#ifndef RASAT_CORE_WIRE_H
#define RASAT_CORE_WIRE_H

#include <cstddef>
#include <memory>
#include <string>

#include "chat_transport.h"

namespace rasat {

enum class WireApi {
    ChatCompletions,   // POST {base}/chat/completions  (OpenAI uyumlu; mevcut yol)
    AnthropicMessages, // POST {base}/messages          (Anthropic Messages API)
    Responses          // POST {base}/responses         (OpenAI Responses API)
};

// "/chat/completions" | "/messages" | "/responses"
const char *wire_endpoint_path(WireApi w);
// "chat_completions" | "anthropic_messages" | "codex_responses" (Hermes api_mode adlari)
const char *wire_api_name(WireApi w);

// chat.completions istek govdesini (model, messages[system/user/assistant(+tool_calls)/tool],
// tools[function], tool_choice, stream, stream_options, max_tokens/temperature varsa) hedef
// API govdesine cevirir. Akis her zaman acik ("stream": true). Taninmayan/cevrilemeyen
// yapi -> false + Turkce hata (sessizce dusurme yok). Gizli deger hata metnine yazilmaz.
bool translate_request_anthropic(const std::string &chat_request_json, std::string &out_json,
                                 std::string &error);
bool translate_request_responses(const std::string &chat_request_json, std::string &out_json,
                                 std::string &error);

// Hedef API SSE baytlarini (rastgele bolunmus) alip chat.completions SSE baytlarini out'a
// yazar. Arac cagrilari: her cagri icin once id+name (index sabit, 0'dan artan), sonra
// arguments parcalari. Bitis: tek bir finish_reason ("stop" | "tool_calls" | "length" |
// "content_filter") ve ardindan "data: [DONE]". Kullanim bilgisi varsa "usage" chunk'i.
// Saglayici hata olayi -> chat.completions hata chunk'i {"error":{"message":...}} (StreamAccumulator
// bunu reddeder). Bozuk/taninmayan olay -> failed()=true ve akisa hata chunk'i; finish uretilmez.
// Boyut sinirlari StreamAccumulator ile ayni (tek olay 1 MB); asimda failed().
class StreamTranslator {
public:
    virtual ~StreamTranslator() {}
    // false donerse (out false dondu ya da failed) akis kesilmeli.
    virtual bool feed(const char *data, size_t len, const BodySink &out) = 0;
    // Akis sonu: yarim olay islenir; finish gorulmediyse finish URETILMEZ (kesik akis
    // StreamAccumulator'da truncated() olarak kalir). Idempotent.
    virtual void end(const BodySink &out) = 0;
    virtual bool failed() const = 0;
    virtual std::string error() const = 0;
};

std::unique_ptr<StreamTranslator> make_anthropic_stream_translator();
std::unique_ptr<StreamTranslator> make_responses_stream_translator();

} // namespace rasat

#endif
