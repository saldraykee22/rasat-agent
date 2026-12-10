#include "chat.h"

#include <cstring>

#include "cJSON.h"
#include "text.h"

namespace rasat {

std::string build_chat_request(const std::string &model, const std::string &question) {
    cJSON *root = cJSON_CreateObject();
    if (root == 0)
        return std::string();
    cJSON_AddStringToObject(root, "model", model.c_str());
    cJSON *msgs = cJSON_AddArrayToObject(root, "messages");
    if (msgs != 0) {
        cJSON *m = cJSON_CreateObject();
        if (m != 0) {
            cJSON_AddStringToObject(m, "role", "user");
            cJSON_AddStringToObject(m, "content", question.c_str());
            cJSON_AddItemToArray(msgs, m);
        }
    }
    cJSON_AddBoolToObject(root, "stream", 0);

    char *printed = cJSON_PrintUnformatted(root);
    std::string out;
    if (printed != 0) {
        out.assign(printed);
        cJSON_free(printed);
    }
    cJSON_Delete(root);
    return out;
}

static const cJSON *obj_get(const cJSON *o, const char *name) {
    if (o == 0 || !cJSON_IsObject(o))
        return 0;
    return cJSON_GetObjectItemCaseSensitive(o, name);
}

static bool json_string(const cJSON *it, std::string &out) {
    if (it == 0 || !cJSON_IsString(it) || it->valuestring == 0)
        return false;
    out.assign(it->valuestring);
    return true;
}

std::string brief_error(const std::string &body, size_t max_len) {
    cJSON *root = cJSON_Parse(body.c_str());
    if (root != 0) {
        const cJSON *err = obj_get(root, "error");
        std::string msg;
        if (err != 0 && cJSON_IsObject(err)) {
            const cJSON *m = obj_get(err, "message");
            if (!json_string(m, msg)) {
                const cJSON *code = obj_get(err, "code");
                json_string(code, msg);
            }
        } else if (err != 0 && cJSON_IsString(err)) {
            json_string(err, msg);
        }
        if (msg.empty()) {
            const cJSON *m = obj_get(root, "message");
            json_string(m, msg);
        }
        cJSON_Delete(root);
        if (!msg.empty()) {
            // UTF-8 sinirinda kirp: cok baytli karakteri ortadan bolme.
            if (msg.size() > max_len)
                return utf8_truncate(msg, max_len) + "...";
            return msg;
        }
    }
    std::string out = body;
    if (out.size() > max_len)
        out = utf8_truncate(out, max_len) + "...";
    return out;
}

bool parse_chat_response(const std::string &body, std::string &content, std::string &error_msg) {
    content.clear();
    error_msg.clear();
    cJSON *root = cJSON_Parse(body.c_str());
    if (root == 0) {
        error_msg = "yanit gecerli JSON degil (" + std::to_string(body.size()) + " bayt)";
        return false;
    }
    const cJSON *err = obj_get(root, "error");
    if (err != 0) {
        std::string msg = brief_error(body, 400);
        cJSON_Delete(root);
        error_msg = "API hatasi: " + (msg.empty() ? std::string("bilinmeyen") : msg);
        return false;
    }
    const cJSON *choices = obj_get(root, "choices");
    if (choices == 0 || !cJSON_IsArray(choices) || cJSON_GetArraySize(choices) < 1) {
        cJSON_Delete(root);
        error_msg = "yanitta choices[0] yok";
        return false;
    }
    const cJSON *first = cJSON_GetArrayItem(choices, 0);
    const cJSON *message = obj_get(first, "message");
    if (message == 0) {
        cJSON_Delete(root);
        error_msg = "yanitta choices[0].message yok";
        return false;
    }
    const cJSON *c = obj_get(message, "content");
    if (!json_string(c, content)) {
        cJSON_Delete(root);
        error_msg = "choices[0].message.content metin degil";
        return false;
    }
    cJSON_Delete(root);
    return true;
}

} // namespace rasat
