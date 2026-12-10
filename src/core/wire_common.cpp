// Rasat Agent — kablo yardimcilari (v0.1).
#include "wire.h"

namespace rasat {

const char *wire_endpoint_path(WireApi w) {
    switch (w) {
    case WireApi::AnthropicMessages: return "/messages";
    case WireApi::Responses: return "/responses";
    default: return "/chat/completions";
    }
}

const char *wire_api_name(WireApi w) {
    switch (w) {
    case WireApi::AnthropicMessages: return "anthropic_messages";
    case WireApi::Responses: return "codex_responses";
    default: return "chat_completions";
    }
}

} // namespace rasat
