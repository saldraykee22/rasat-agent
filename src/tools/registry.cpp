// Rasat Agent — yerlesik arac kaydi (v0.0.2) uygulamasi.
// Parametre semalari araclarin GERCEKTEN okudugu alanlardan turetilmistir:
//   terminal_tool.cpp : "command" (zorunlu string), "timeout_ms" (istege bagli sayi)
//   file_tools.cpp    : read_file "path"/"offset"/"limit", write_file "path"/"content",
//                       list_dir "path"  (tumu cJSON_GetObjectItemCaseSensitive ile)
// <windows.h> icermez.
#include "tools/registry.h"

#include <string>
#include <vector>

#include "cJSON.h"
#include "tools/file_tools.h"
#include "tools/memory_tool.h"
#include "tools/skills_tools.h"
#include "tools/terminal_tool.h"

namespace rasat {
namespace {

// v0.0.4 (W1/W2 raporlarindan, Hermes v0.23.6 semalariyla uyumlu)
const char *kMemoryDescription =
    "Save durable facts to persistent memory that survive across sessions. Memory is "
    "injected into every future turn, so keep entries compact and high-signal.\n\n"
    "HOW: make ALL your changes to one target in ONE call via an 'operations' array (each "
    "item: {action, content?, old_text?}). The batch applies atomically and the char limit is "
    "checked only on the FINAL result — so a single call can remove/patch stale entries "
    "to free room AND add new ones, even when an add alone would overflow. The response "
    "reports current/limit chars and confirms completion; one batch call finishes the "
    "update, so don't repeat it.\n\n"
    "WHEN: only for facts that apply to EVERY session regardless of task: who the user "
    "is, stable environment facts, standing conventions with no task home. Anything "
    "learned while doing a task belongs in skills, not memory; memory is injected into every "
    "turn and must stay small.\n\n"
    "IF FULL: an add is rejected with the current entries shown. Reissue as ONE batch that "
    "removes or shortens enough stale entries and adds the new one together.\n\n"
    "TARGETS: 'user' = who the user is (name, role, preferences, style). 'memory' = your "
    "notes (environment, conventions, tool quirks, lessons).\n\n"
    "SKIP: trivial/obvious info, easily re-discovered facts, raw data dumps, task progress, "
    "completed-work logs, temporary TODO state.";

const char *kMemoryParameters =
    "{"
    "\"type\":\"object\","
    "\"properties\":{"
    "\"target\":{"
    "\"type\":\"string\","
    "\"enum\":[\"memory\",\"user\"],"
    "\"description\":\"Which memory store: 'memory' for personal notes, 'user' for user profile.\""
    "},"
    "\"operations\":{"
    "\"type\":\"array\","
    "\"description\":\"Changes applied atomically in one call against the final char budget; a single change is a one-item list.\","
    "\"items\":{"
    "\"type\":\"object\","
    "\"properties\":{"
    "\"action\":{\"type\":\"string\",\"enum\":[\"add\",\"patch\",\"remove\"]},"
    "\"content\":{\"type\":\"string\",\"description\":\"Required for 'add' and 'patch'. For 'add', the new entry. For 'patch', the text that replaces old_text; the rest of the entry is kept.\"},"
    "\"old_text\":{\"type\":\"string\",\"description\":\"REQUIRED for 'patch' and 'remove': text from one entry. 'patch' replaces exactly this span (it must occur once in the entry); 'remove' deletes the whole entry. Omit for 'add'.\"}"
    "},"
    "\"required\":[\"action\"],"
    "\"additionalProperties\":false"
    "}"
    "}"
    "},"
    "\"required\":[\"target\",\"operations\"],"
    "\"additionalProperties\":false"
    "}";

const char *kSkillsListDescription =
    "List available skills (name, description, category) from the skills folder. "
    "Use skill_view(name) to load one. Read-only.";

const char *kSkillsListParameters =
    "{"
    "\"type\":\"object\","
    "\"properties\":{"
    "\"category\":{\"type\":\"string\",\"description\":\"Optional category filter, for example "
    "\\\"software-development\\\".\"}"
    "},"
    "\"required\":[],"
    "\"additionalProperties\":false"
    "}";

const char *kSkillViewDescription =
    "Load one skill: the SKILL.md text plus linked_files (references/, templates/, assets/, "
    "scripts/). Pass file_path to read a single linked file. Paths must stay inside the skill "
    "folder. Read-only.";

const char *kSkillViewParameters =
    "{"
    "\"type\":\"object\","
    "\"properties\":{"
    "\"name\":{\"type\":\"string\",\"description\":\"Skill name from skills_list, for example "
    "\\\"github\\\", or the exact relative path \\\"software-development/github\\\".\"},"
    "\"file_path\":{\"type\":\"string\",\"description\":\"OPTIONAL: relative path of a linked file "
    "inside the skill, for example \\\"references/auth.md\\\". Omit to get SKILL.md.\"}"
    "},"
    "\"required\":[\"name\"],"
    "\"additionalProperties\":false"
    "}";


const char *kTerminalDescription =
    "Run a command line through the Windows cmd.exe shell (XP/2000 syntax, not bash). "
    "Returns exit code, combined output, timing and truncation flags.";

const char *kTerminalParameters =
    "{"
    "\"type\":\"object\","
    "\"properties\":{"
    "\"command\":{\"type\":\"string\",\"description\":\"Full command line for cmd.exe, "
    "for example \\\"dir /b\\\". Single-line cd/chdir is handled without starting a process.\"},"
    "\"timeout_ms\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":3600000,"
    "\"description\":\"Optional timeout in milliseconds (default 120000, upper limit 3600000).\"}"
    "},"
    "\"required\":[\"command\"],"
    "\"additionalProperties\":false"
    "}";

const char *kReadFileDescription =
    "Read a text file from disk and return numbered lines. A directory path lists its entries "
    "instead. Decodes UTF-8, UTF-16LE BOM and ANSI; binary files are rejected.";

const char *kReadFileParameters =
    "{"
    "\"type\":\"object\","
    "\"properties\":{"
    "\"path\":{\"type\":\"string\",\"description\":\"File or directory path; relative paths "
    "resolve against the working folder. Windows path syntax.\"},"
    "\"offset\":{\"type\":\"integer\",\"minimum\":1,"
    "\"description\":\"First line to return, 1-based (default 1).\"},"
    "\"limit\":{\"type\":\"integer\",\"minimum\":1,"
    "\"description\":\"Maximum number of lines to return (default 2000).\"}"
    "},"
    "\"required\":[\"path\"],"
    "\"additionalProperties\":false"
    "}";

const char *kWriteFileDescription =
    "Create or overwrite a text file (UTF-8 without BOM, atomic write). An existing file must "
    "have been read with read_file in this session first. Windows path syntax, not bash.";

const char *kWriteFileParameters =
    "{"
    "\"type\":\"object\","
    "\"properties\":{"
    "\"path\":{\"type\":\"string\",\"description\":\"Target file path; relative paths resolve "
    "against the working folder. Missing parent folders are created.\"},"
    "\"content\":{\"type\":\"string\",\"description\":\"Complete new file content as text.\"}"
    "},"
    "\"required\":[\"path\",\"content\"],"
    "\"additionalProperties\":false"
    "}";

const char *kListDirDescription =
    "List a directory: folders first, then files, each with type and size. "
    "Windows path syntax, not bash.";

const char *kListDirParameters =
    "{"
    "\"type\":\"object\","
    "\"properties\":{"
    "\"path\":{\"type\":\"string\",\"description\":\"Directory path; relative paths resolve "
    "against the working folder. Use \\\".\\\" for the working folder.\"}"
    "},"
    "\"required\":[\"path\"],"
    "\"additionalProperties\":false"
    "}";

std::vector<ToolSpec> make_tools() {
    std::vector<ToolSpec> tools;
    tools.reserve(7);
    ToolSpec t;

    t.name = "terminal";
    t.description = kTerminalDescription;
    t.parameters = kTerminalParameters;
    t.risk = ToolRisk::Exec;
    t.fn = &tool_terminal;
    tools.push_back(t);

    t.name = "read_file";
    t.description = kReadFileDescription;
    t.parameters = kReadFileParameters;
    t.risk = ToolRisk::ReadOnly;
    t.fn = &tool_read_file;
    tools.push_back(t);

    t.name = "write_file";
    t.description = kWriteFileDescription;
    t.parameters = kWriteFileParameters;
    t.risk = ToolRisk::Write;
    t.fn = &tool_write_file;
    tools.push_back(t);

    t.name = "list_dir";
    t.description = kListDirDescription;
    t.parameters = kListDirParameters;
    t.risk = ToolRisk::ReadOnly;
    t.fn = &tool_list_dir;
    tools.push_back(t);

    // v0.0.4: memory yazar (sistem istemine girecek kalici metin) -> Write: Normal
    // modda onay ister; skills_* salt-okuma.
    t.name = "memory";
    t.description = kMemoryDescription;
    t.parameters = kMemoryParameters;
    t.risk = ToolRisk::Write;
    t.fn = &memory_tool;
    tools.push_back(t);

    t.name = "skills_list";
    t.description = kSkillsListDescription;
    t.parameters = kSkillsListParameters;
    t.risk = ToolRisk::ReadOnly;
    t.fn = &skills_list_tool;
    tools.push_back(t);

    t.name = "skill_view";
    t.description = kSkillViewDescription;
    t.parameters = kSkillViewParameters;
    t.risk = ToolRisk::ReadOnly;
    t.fn = &skill_view_tool;
    tools.push_back(t);

    return tools;
}

std::string print_and_free(cJSON *root) {
    if (root == 0)
        return std::string();
    char *s = cJSON_PrintUnformatted(root);
    std::string out = (s != 0) ? std::string(s) : std::string();
    if (s != 0)
        cJSON_free(s);
    cJSON_Delete(root);
    return out;
}

std::vector<ToolSpec> g_tools;
bool g_tools_ready = false;

// XP/2000 siniri: fonksiyon-ici "static vector" sihirli static korumasi
// (__cxa_guard) bu libstdc++'ta CONDITION_VARIABLE ister; bu yuzden tembel
// baslatma duz bayrakla yapilir (tek is parcacigi, paylasilan durum yok).
void ensure_tools() {
    if (g_tools_ready)
        return;
    g_tools = make_tools();
    g_tools_ready = true;
}

} // namespace

const std::vector<ToolSpec> &builtin_tools() {
    ensure_tools();
    return g_tools;
}

const ToolSpec *find_tool(const std::string &name) {
    const std::vector<ToolSpec> &tools = builtin_tools();
    for (size_t i = 0; i < tools.size(); ++i) {
        if (tools[i].name != 0 && name == tools[i].name)
            return &tools[i];
    }
    return 0;
}

std::string tools_json_array() {
    const std::vector<ToolSpec> &tools = builtin_tools();
    cJSON *arr = cJSON_CreateArray();
    if (arr == 0)
        return std::string("[]");

    for (size_t i = 0; i < tools.size(); ++i) {
        // Semalar derleme zamani sabitleridir; yine de bozuk JSON'a karsi fail-closed
        // davranilir: yarim bir "tools" dizisi modele gonderilmez.
        cJSON *params = (tools[i].parameters != 0) ? cJSON_Parse(tools[i].parameters) : 0;
        if (params == 0 || !cJSON_IsObject(params)) {
            if (params != 0)
                cJSON_Delete(params);
            cJSON_Delete(arr);
            return std::string("[]");
        }
        cJSON *entry = cJSON_CreateObject();
        if (entry == 0) {
            cJSON_Delete(params);
            cJSON_Delete(arr);
            return std::string("[]");
        }
        cJSON_AddStringToObject(entry, "type", "function");
        cJSON *fn = cJSON_AddObjectToObject(entry, "function");
        if (fn == 0) {
            cJSON_Delete(params);
            cJSON_Delete(entry);
            cJSON_Delete(arr);
            return std::string("[]");
        }
        cJSON_AddStringToObject(fn, "name", tools[i].name);
        cJSON_AddStringToObject(fn, "description", tools[i].description);
        cJSON_AddItemToObject(fn, "parameters", params); // sahiplik aktarilir
        cJSON_AddItemToArray(arr, entry);
    }
    return print_and_free(arr);
}

} // namespace rasat
