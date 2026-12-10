#ifndef RASAT_CORE_CHAT_H
#define RASAT_CORE_CHAT_H

#include <string>

namespace rasat {

// OpenAI uyumlu /chat/completions istek govdesi (stream: false).
std::string build_chat_request(const std::string &model, const std::string &question);

// choices[0].message.content dondurur. Basarisizsa error_msg dolar.
bool parse_chat_response(const std::string &body, std::string &content, std::string &error_msg);

// Hata govdesinden kisa bir aciklama cikarir (JSON ise error.message, degilse kirpilmis metin).
std::string brief_error(const std::string &body, size_t max_len);

} // namespace rasat

#endif
