// Rasat Agent — Win32 ana pencere (v0.1).
// Hermes Desktop yerlesimi, Windows Klasik gorunum (manifest yok), Teal + Klasik gri tema.
// XP SP3+ ve Windows 2000 SP4 uyumlu; std::thread/mutex yok, fonksiyon ici static yok.
#include "gui/gui.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <shlobj.h>

#include <cstdio>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "app/app_common.h"
#include "app/session_archive.h"
#include "app/slash.h"
#include "cJSON.h"
#include "core/agent_loop.h"
#include "core/chat_transport.h"
#include "core/config.h"
#include "core/i18n.h"
#include "core/reasoning.h"
#include "core/text.h"
#include "gui/attach_model.h"
#include "gui/attach_read.h"
#include "gui/composer_model.h"
#include "gui/focus_order.h"
#include "gui/layout_widths.h"
#include "gui/resume_helpers.h"
#include "gui/sidebar.h"
#include "gui/theme.h"
#include "gui/transcript_model.h"
#include "gui/transcript_view.h"
#include "gui/ui_bridge.h"
#include "platform/ctrlc.h"
#include "platform/fs_win32.h"
#include "platform/winenv.h"
#include "tools/memory_tool.h"

namespace rasat {
namespace {

const wchar_t kMainClassW[] = L"RasatMain";

// v1-i18n: dosya secim kutusu filtreleri (namespace duzeyi; fonksiyon ici static yok).
const wchar_t kAttachFilterTr[] =
    L"Metin dosyaları\0*.txt;*.md;*.json;*.log;*.csv;*.c;*.cpp;*.h;*.hpp\0"
    L"Tüm dosyalar\0*.*\0";
const wchar_t kAttachFilterEn[] =
    L"Text files\0*.txt;*.md;*.json;*.log;*.csv;*.c;*.cpp;*.h;*.hpp\0"
    L"All files\0*.*\0";

const int kDefWinW = 880;
const int kDefWinH = 600;
const int kMinWinW = 720;
const int kMinWinH = 500;
const int kSidebarWidthPx = 172;

const UINT WM_APP_CONN_TEST_DONE = WM_APP + 20;
const UINT WM_APP_MODELS_DONE = WM_APP + 21;
const UINT WM_APP_PING_DONE = WM_APP + 22;
const UINT_PTR IDT_TURN_TICK = 1;

// v1-i18n: secili dilde sabit baslik/uyari metinleri.
std::string yolo_warning_text() {
    return L("! YOLO: commands, file and memory writes run without approval",
             "! YOLO: komutlar, dosya ve haf\xC4\xB1za yaz\xC4\xB1mlar\xC4\xB1 onays\xC4\xB1z "
             "\xC3\xA7" "al\xC4\xB1\xC5\x9F\xC4\xB1r");
}

const char *new_chat_title() { return L("New chat", "Yeni sohbet"); }

enum ControlId {
    IDC_TRANSCRIPT_VIEW = 1001,
    IDC_EDT_COMPOSER = 1002,
    IDC_BTN_SEND = 1003,
    IDC_LBL_MODEL = 1004,
    IDC_CMB_MODEL = 1005,
    IDC_CHK_YOLO = 1006,
    IDC_LBL_YOLO = 1007,
    IDC_LBL_CWD = 1008,
    IDC_BTN_BROWSE = 1009,
    IDC_STATUS = 1010,
    IDC_BTN_REFRESH = 1011,
    IDC_LBL_EFFORT = 1012,
    IDC_CMB_EFFORT = 1013,
    IDC_BTN_ATTACH = 1014,
    IDC_LST_SUGGEST = 1015,
    IDC_BTN_ATTACH_REMOVE_FIRST = 1100, // + index (en çok kAttachMaxFiles)
    IDC_ATTACH_REMOVE_LAST = 1100 + 63,
};

enum MenuId {
    IDM_FILE_NEW = 5001,
    IDM_FILE_EXIT = 5002,
    IDM_FILE_ATTACH = 5003,
    IDM_EDIT_COPY = 5011,
    IDM_VIEW_THEME_TEAL = 5021,
    IDM_VIEW_THEME_GRAY = 5022,
    IDM_VIEW_SIDEBAR = 5023,
    IDM_TOOLS_TEST = 5031,
    IDM_TOOLS_SETTINGS = 5032,
    IDM_HELP_ABOUT = 5041,
};

// Arka plan baglanti testi icin referans sayimli durum (pencere kapansa da guvenli).
struct ConnTestJob {
    CRITICAL_SECTION cs;
    HWND hwnd;
    LONG ref_count;
    Target target;
    std::string summary;

    ConnTestJob() : hwnd(NULL), ref_count(2) { InitializeCriticalSection(&cs); }
    ~ConnTestJob() {
        secure_clear(target.cfg.api_key);
        DeleteCriticalSection(&cs);
    }

private:
    ConnTestJob(const ConnTestJob &);
    ConnTestJob &operator=(const ConnTestJob &);
};

void release_conn_job(ConnTestJob *job) {
    if (job == nullptr)
        return;
    if (InterlockedDecrement(&job->ref_count) == 0)
        delete job;
}

// v0.1: "Modelleri yenile" arka plan isi (std::thread yok; Win32 is parcacigi).
struct ModelsJob {
    CRITICAL_SECTION cs;
    HWND hwnd;
    LONG ref_count;
    Target target;
    std::vector<std::string> models;
    std::string source;
    std::string error;

    ModelsJob() : hwnd(NULL), ref_count(2) { InitializeCriticalSection(&cs); }
    ~ModelsJob() {
        secure_clear(target.cfg.api_key);
        DeleteCriticalSection(&cs);
    }

private:
    ModelsJob(const ModelsJob &);
    ModelsJob &operator=(const ModelsJob &);
};

void release_models_job(ModelsJob *job) {
    if (job == nullptr)
        return;
    if (InterlockedDecrement(&job->ref_count) == 0)
        delete job;
}

DWORD WINAPI models_thread_proc(LPVOID raw) {
    ModelsJob *job = static_cast<ModelsJob *>(raw);
    if (job == nullptr)
        return 0;
    ModelListOutcome ml = fetch_provider_models(job->target, true);
    secure_clear(job->target.cfg.api_key);

    EnterCriticalSection(&job->cs);
    job->models = ml.models;
    job->source = ml.source;
    job->error = sanitize_output(ml.error);
    HWND target_hwnd = job->hwnd;
    if (target_hwnd != NULL)
        PostMessageW(target_hwnd, WM_APP_MODELS_DONE, 0, reinterpret_cast<LPARAM>(job));
    LeaveCriticalSection(&job->cs);

    release_models_job(job);
    return 0;
}

DWORD WINAPI conn_test_thread_proc(LPVOID raw) {
    ConnTestJob *job = static_cast<ConnTestJob *>(raw);
    if (job == nullptr)
        return 0;
    ConnectionCheck res = check_connection(job->target, true);
    secure_clear(job->target.cfg.api_key);
    std::string summary = sanitize_output(res.summary);
    if (summary.empty())
        summary = L("Connection test result could not be obtained.",
                    "Ba\xC4\x9Flant\xC4\xB1 testi sonucu al\xC4\xB1namad\xC4\xB1.");

    EnterCriticalSection(&job->cs);
    job->summary = summary;
    HWND target_hwnd = job->hwnd;
    if (target_hwnd != NULL)
        PostMessageW(target_hwnd, WM_APP_CONN_TEST_DONE, 0, reinterpret_cast<LPARAM>(job));
    LeaveCriticalSection(&job->cs);

    release_conn_job(job);
    return 0;
}

// v0.1 r19-O05: "/test" arka plan işi (std::thread yok; Win32 iş parçacığı).
struct PingJob {
    CRITICAL_SECTION cs;
    HWND hwnd;
    LONG ref_count;
    std::string model;
    ChatTransport transport;
    std::string detail;
    unsigned long ms;
    bool ok;
    // Testin kendi iptal bayrağı: global g_cancel'a dokunmaz (çalışan turun
    // iptal isteğini yanlışlıkla temizlemez).
    volatile LONG cancel;

    PingJob() : hwnd(NULL), ref_count(2), ms(0), ok(false), cancel(0) {
        InitializeCriticalSection(&cs);
    }
    ~PingJob() { DeleteCriticalSection(&cs); }

private:
    PingJob(const PingJob &);
    PingJob &operator=(const PingJob &);
};

void release_ping_job(PingJob *job) {
    if (job == nullptr)
        return;
    if (InterlockedDecrement(&job->ref_count) == 0)
        delete job;
}

unsigned long slash_now_ms();

DWORD WINAPI ping_thread_proc(LPVOID raw) {
    PingJob *job = static_cast<PingJob *>(raw);
    if (job == nullptr)
        return 0;
    const SlashPingResult pr =
        run_slash_ping(job->model, job->transport, &job->cancel, slash_now_ms);

    EnterCriticalSection(&job->cs);
    job->ok = pr.ok;
    job->ms = pr.ms;
    job->detail = sanitize_output(pr.detail);
    HWND target_hwnd = job->hwnd;
    if (target_hwnd != NULL)
        PostMessageW(target_hwnd, WM_APP_PING_DONE, 0, reinterpret_cast<LPARAM>(job));
    LeaveCriticalSection(&job->cs);

    release_ping_job(job);
    return 0;
}

struct MainWindowState {
    HWND hwnd;
    HMENU h_menu;
    HMENU h_menu_theme;
    HMENU h_menu_view;

    ThemeGdi theme;
    UiPrefs prefs;
    std::string ui_home; // rasat-ui.ini dizini (normalde target.home)
    bool preview_mode;

    SidebarWidgets sidebar;
    TranscriptModel model;
    TranscriptView transcript;

    HWND h_composer;
    WNDPROC composer_orig_proc;
    int composer_lines;
    HWND h_btn_send;
    HWND h_lbl_model;
    HWND h_cmb_model;
    HWND h_btn_refresh;
    HWND h_chk_yolo;
    HWND h_lbl_yolo;
    HWND h_lbl_cwd;
    HWND h_btn_browse;
    HWND h_status;

    // v1x-ux: genislik kirpilmalari — combo istenen kutu genisligi (olculen en
    // uzun model metni + pay; 0 = varsayilan) ve son durum cubugu metinleri.
    int cmb_model_want_px;
    std::string status_text0;
    std::string status_text1;
    std::string status_text2;

    // v0.1 düşünme seviyesi + "/" önerisi + dosya ekleme
    HWND h_lbl_effort;
    HWND h_cmb_effort;
    HWND h_btn_attach;
    HWND h_lst_suggest;
    SlashSuggestModel suggest;
    bool suggest_suppress;
    // v0.1 r20-U1: öneri Enter/Tab ile tamamlandığında TranslateMessage'ın
    // ürettiği WM_CHAR ('\r'/'\t') composer'a yazılmaz.
    bool composer_swallow_char;
    // v0.1 r20-U4: ilk etkinleştirmede odak composer'a verilir.
    bool activated_once;
    struct AttachItem {
        std::string path_utf8;
        std::string name;
        size_t bytes;
    };
    std::vector<AttachItem> attachments;
    std::vector<HWND> attach_buttons;
    int attach_rows;

    Target target;
    std::string cwd_utf8;
    std::string session_title;
    bool yolo;
    std::unique_ptr<AgentSession> session;
    ApprovalGate gate;

    std::vector<SkillEntry> skills_cache;
    long long last_prompt_tokens;

    bool turn_running;
    DWORD turn_start_tick;
    bool cancel_requested;
    unsigned long pending_approval_gen;
    StreamSanitizer turn_utf8_buf;

    // v0.1.1: /resume durum degisikligi yalniz bu is parcaciginda (UI thread) yapilir.
    DWORD ui_thread_id;
    HANDLE worker_thread;
    ConnTestJob *active_conn_job;
    ModelsJob *active_models_job;
    PingJob *active_ping_job;
    bool closing;
    bool closing_waiting;
    bool worker_abandoned;

    MainWindowState()
        : hwnd(NULL),
          h_menu(NULL),
          h_menu_theme(NULL),
          h_menu_view(NULL),
          preview_mode(false),
          h_composer(NULL),
          composer_orig_proc(NULL),
          composer_lines(1),
          h_btn_send(NULL),
          h_lbl_model(NULL),
          h_cmb_model(NULL),
          h_btn_refresh(NULL),
          h_chk_yolo(NULL),
          h_lbl_yolo(NULL),
          h_lbl_cwd(NULL),
          h_btn_browse(NULL),
          h_status(NULL),
          cmb_model_want_px(0),
          h_lbl_effort(NULL),
          h_cmb_effort(NULL),
          h_btn_attach(NULL),
          h_lst_suggest(NULL),
          suggest_suppress(false),
          composer_swallow_char(false),
          activated_once(false),
          attach_rows(0),
          session_title(new_chat_title()),
          yolo(false),
          last_prompt_tokens(0),
          turn_running(false),
          turn_start_tick(0),
          cancel_requested(false),
          pending_approval_gen(0),
          ui_thread_id(0),
          worker_thread(NULL),
          active_conn_job(nullptr),
          active_models_job(nullptr),
          active_ping_job(nullptr),
          closing(false),
          closing_waiting(false),
          worker_abandoned(false) {}
};

struct TurnWorkerArgs {
    HWND hwnd;
    AgentSession *session;
    std::string user_text;
};

void handle_slash_command(MainWindowState *st, const std::string &line);
void on_send_clicked(MainWindowState *st);
void layout_controls(MainWindowState *st);
void update_status_bar(MainWindowState *st);
void update_status_parts(MainWindowState *st, int client_w);
void apply_reasoning_effort(MainWindowState *st, const std::string &effort);
std::string effort_combo_selected(MainWindowState *st);
void populate_effort_combo(MainWindowState *st);
void persist_prefs(MainWindowState *st);
void update_composer_height_if_needed(MainWindowState *st);
void hide_suggest(MainWindowState *st);
void refresh_suggest(MainWindowState *st);
void apply_suggestion(MainWindowState *st);
void apply_completion_text(MainWindowState *st, const std::string &text);
void focus_step_ui(MainWindowState *st, int delta);
void sync_attach_strip(MainWindowState *st);

std::wstring to_wide_ui(const std::string &utf8) {
    std::wstring w = wide_from_utf8(utf8);
    if (w.empty() && !utf8.empty())
        return utf8_to_utf16(utf8);
    return w;
}

std::string get_window_utf8(HWND hwnd) {
    if (hwnd == NULL)
        return std::string();
    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0)
        return std::string();
    std::vector<wchar_t> buf(static_cast<size_t>(len) + 1, L'\0');
    int got = GetWindowTextW(hwnd, &buf[0], len + 1);
    if (got <= 0)
        return std::string();
    return utf8_from_wide(std::wstring(&buf[0], static_cast<size_t>(got)));
}

// r19-O04: AgentSession::messages_json() (restore_history sonrası KIRPILMIŞ
// geçmiş) dizisini tek tek mesaj JSON'larına ayırır. GUI'ye ham dosya geçmişi
// yerine bunun verilmesi, cevapsız araç çağrısının ✓ görünmesini engeller.
std::vector<std::string> api_history_items(const std::string &messages_json) {
    std::vector<std::string> out;
    cJSON *arr = cJSON_Parse(messages_json.c_str());
    if (arr == nullptr)
        return out;
    if (cJSON_IsArray(arr)) {
        const int n = cJSON_GetArraySize(arr);
        for (int i = 0; i < n; ++i) {
            cJSON *it = cJSON_GetArrayItem(arr, i);
            if (it == nullptr)
                continue;
            char *printed = cJSON_PrintUnformatted(it);
            if (printed != nullptr) {
                out.push_back(std::string(printed));
                cJSON_free(printed);
            }
        }
    }
    cJSON_Delete(arr);
    return out;
}

void update_window_title(MainWindowState *st) {
    if (st == nullptr || st->hwnd == NULL)
        return;
    std::string title = "Rasat Agent 0.1 \xE2\x80\x94 " + make_session_title(st->session_title);
    // Not: varsayilan baslik (new_chat_title) make_session_title'dan aynen gecer.
    SetWindowTextW(st->hwnd, to_wide_ui(title).c_str());
}

void update_cwd_label(MainWindowState *st) {
    if (st == nullptr || st->h_lbl_cwd == NULL)
        return;
    std::string disp =
        std::string(L("Folder: ", "Klas\xC3\xB6r: ")) + shorten_path_display(st->cwd_utf8, 36);
    SetWindowTextW(st->h_lbl_cwd, to_wide_ui(disp).c_str());
}

std::vector<std::string> current_effort_options(MainWindowState *st) {
    std::vector<std::string> opts;
    if (st == nullptr)
        return opts;
    const ProviderInfo *p = find_provider(st->target.cfg.provider);
    if (p == 0)
        return opts;
    return supported_efforts(*p, st->target.cfg.model);
}

std::string effort_combo_selected(MainWindowState *st) {
    if (st == nullptr || st->h_cmb_effort == NULL)
        return std::string();
    const LRESULT sel = SendMessageW(st->h_cmb_effort, CB_GETCURSEL, 0, 0);
    if (sel <= 0)
        return std::string();
    const std::vector<std::string> opts = current_effort_options(st);
    const size_t idx = static_cast<size_t>(sel - 1);
    return idx < opts.size() ? opts[idx] : std::string();
}

void populate_effort_combo(MainWindowState *st) {
    if (st == nullptr || st->h_cmb_effort == NULL)
        return;
    SendMessageW(st->h_cmb_effort, CB_RESETCONTENT, 0, 0);
    std::wstring dflt = to_wide_ui(L("Default", "Varsay\xC4\xB1lan"));
    SendMessageW(st->h_cmb_effort, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(dflt.c_str()));
    const std::vector<std::string> opts = current_effort_options(st);
    for (size_t i = 0; i < opts.size(); ++i) {
        std::wstring w = utf8_to_utf16(opts[i]);
        SendMessageW(st->h_cmb_effort, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(w.c_str()));
    }
    const bool supported = !opts.empty();
    EnableWindow(st->h_cmb_effort, supported && !st->turn_running);

    size_t want = 0; // 0 = Varsayılan
    for (size_t i = 0; i < opts.size(); ++i) {
        if (opts[i] == st->target.cfg.reasoning_effort) {
            want = i + 1;
            break;
        }
    }
    // Desteklenmeyen seçim Varsayılan'a düşer (kalıcı tercih de temizlenir).
    if (want == 0 && !st->target.cfg.reasoning_effort.empty()) {
        st->target.cfg.reasoning_effort.clear();
        st->prefs.effort.clear();
        if (st->session != nullptr)
            st->session->set_reasoning_effort(std::string());
        persist_prefs(st);
    }
    SendMessageW(st->h_cmb_effort, CB_SETCURSEL, static_cast<WPARAM>(want), 0);
    if (want == 0) {
        std::wstring d = to_wide_ui(L("Default", "Varsay\xC4\xB1lan"));
        SetWindowTextW(st->h_cmb_effort, d.c_str());
    }
}

// v1x-ux: kontrolun kendi yazitigiyla metin genisligini olcer (kirpilma onleme).
int measure_ctrl_text_px(HWND hwnd, const std::wstring &text) {
    if (hwnd == NULL || text.empty())
        return 0;
    HDC dc = GetDC(hwnd);
    if (dc == NULL)
        return 0;
    HFONT font = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
    HFONT old_font = (font != NULL) ? (HFONT)SelectObject(dc, font) : NULL;
    SIZE sz;
    ZeroMemory(&sz, sizeof(sz));
    int w = 0;
    if (GetTextExtentPoint32W(dc, text.c_str(), (int)text.size(), &sz))
        w = (int)sz.cx;
    if (old_font != NULL)
        SelectObject(dc, old_font);
    ReleaseDC(hwnd, dc);
    return w;
}

// v1x-ux: combo icerigi doldurulduktan sonra kutu ve acilir liste genisligini
// en uzun model adina gore ayarlar. Kutu genisligi layout_controls'ta uygulanir.
void apply_model_combo_widths(MainWindowState *st, const std::vector<std::string> &models) {
    if (st == nullptr || st->h_cmb_model == NULL)
        return;
    int longest = 0;
    for (size_t i = 0; i < models.size(); ++i) {
        const int w = measure_ctrl_text_px(st->h_cmb_model, utf8_to_utf16(models[i]));
        if (w > longest)
            longest = w;
    }
    const int cur = measure_ctrl_text_px(st->h_cmb_model,
                                         utf8_to_utf16(st->target.cfg.model));
    if (cur > longest)
        longest = cur;
    if (longest > 0)
        st->cmb_model_want_px = longest + st->theme.sc(30); // acilir ok + ic paylar
    RECT rc;
    int box_w = 0;
    if (GetClientRect(st->h_cmb_model, &rc))
        box_w = (int)(rc.right - rc.left);
    SendMessageW(st->h_cmb_model, CB_SETDROPPEDWIDTH,
                 (WPARAM)compute_combo_drop_width(box_w, longest, st->theme.sc(24)), 0);
}

void populate_model_combo(MainWindowState *st) {
    if (st == nullptr || st->h_cmb_model == NULL)
        return;
    SendMessageW(st->h_cmb_model, CB_RESETCONTENT, 0, 0);
    std::vector<std::string> models;
    if (!st->target.cfg.model.empty())
        models.push_back(st->target.cfg.model);

    const ProviderInfo *prov = find_provider(st->target.cfg.provider);
    if (prov != 0) {
        ModelsCache cache;
        std::string cerr;
        if (load_models_cache(st->target.home, prov->id, cache, cerr)) {
            for (size_t i = 0; i < cache.models.size(); ++i)
                models.push_back(cache.models[i]);
        }
        for (size_t i = 0; i < prov->models.size(); ++i)
            models.push_back(prov->models[i]);
    }

    std::vector<std::string> unique;
    for (size_t i = 0; i < models.size(); ++i) {
        if (!model_id_safe(models[i]))
            continue;
        bool dup = false;
        for (size_t k = 0; k < unique.size(); ++k) {
            if (unique[k] == models[i]) {
                dup = true;
                break;
            }
        }
        if (!dup)
            unique.push_back(models[i]);
    }

    for (size_t i = 0; i < unique.size(); ++i) {
        std::wstring wm = utf8_to_utf16(unique[i]);
        SendMessageW(st->h_cmb_model, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wm.c_str()));
    }
    if (!st->target.cfg.model.empty()) {
        SetWindowTextW(st->h_cmb_model, utf8_to_utf16(st->target.cfg.model).c_str());
        SendMessageW(st->h_cmb_model, CB_SETEDITSEL, 0, MAKELPARAM(-1, 0));
    } else if (!unique.empty()) {
        SetWindowTextW(st->h_cmb_model, utf8_to_utf16(unique[0]).c_str());
    }
    apply_model_combo_widths(st, unique);
}

void sync_menu_checks(MainWindowState *st) {
    if (st == nullptr)
        return;
    if (st->h_menu_theme != NULL) {
        CheckMenuRadioItem(st->h_menu_theme, IDM_VIEW_THEME_TEAL, IDM_VIEW_THEME_GRAY,
                           (st->prefs.theme == UiTheme::Gray) ? IDM_VIEW_THEME_GRAY
                                                              : IDM_VIEW_THEME_TEAL,
                           MF_BYCOMMAND);
    }
    if (st->h_menu_view != NULL) {
        CheckMenuItem(st->h_menu_view, IDM_VIEW_SIDEBAR,
                      MF_BYCOMMAND | (st->prefs.sidebar_visible ? MF_CHECKED : MF_UNCHECKED));
    }
}

void persist_prefs(MainWindowState *st) {
    if (st == nullptr || st->ui_home.empty())
        return;
    std::string err;
    save_ui_prefs(st->ui_home, st->prefs, err);
}

void update_status_bar(MainWindowState *st) {
    if (st == nullptr || st->h_status == NULL)
        return;

    std::string part0;
    if (st->turn_running) {
        if (st->cancel_requested) {
            part0 = L("Cancelling\xE2\x80\xA6", "\xC4\xB0ptal ediliyor\xE2\x80\xA6");
        } else {
            DWORD elapsed_sec = (GetTickCount() - st->turn_start_tick) / 1000UL;
            part0 = std::string(L("Working\xE2\x80\xA6 ", "\xC3\x87" "al\xC4\xB1\xC5\x9F\xC4\xB1yor\xE2\x80\xA6 ")) +
                    std::to_string(static_cast<unsigned long>(elapsed_sec)) + L(" s", " sn");
        }
    } else if (st->preview_mode) {
        part0 = L("Ready (preview)", "Haz\xC4\xB1r (\xC3\xB6nizleme)");
    } else {
        part0 = L("Ready", "Haz\xC4\xB1r");
    }

    std::string part1 = format_context_status(st->model.total_chars(), st->last_prompt_tokens,
                                              st->target.cfg.model);
    std::string effort = st->session != nullptr ? st->session->reasoning_effort()
                                                : st->target.cfg.reasoning_effort;
    std::string part2 = sanitize_output(st->target.cfg.provider);
    if (!part2.empty())
        part2 += " \xC2\xB7 ";
    part2 += L("reasoning: ", "d\xC3\xBC\xC5\x9F\xC3\xBCnme: ");
    part2 += effort.empty() ? L("default", "varsay\xC4\xB1lan") : sanitize_output(effort);
    part2 += st->yolo ? " \xC2\xB7 YOLO" : " \xC2\xB7 Normal";

    st->status_text0 = sanitize_output(part0);
    st->status_text1 = part1;
    st->status_text2 = part2;
    std::wstring w0 = utf8_to_utf16(st->status_text0);
    std::wstring w1 = utf8_to_utf16(st->status_text1);
    std::wstring w2 = utf8_to_utf16(st->status_text2);
    SendMessageW(st->h_status, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(w0.c_str()));
    SendMessageW(st->h_status, SB_SETTEXTW, 1, reinterpret_cast<LPARAM>(w1.c_str()));
    SendMessageW(st->h_status, SB_SETTEXTW, 2, reinterpret_cast<LPARAM>(w2.c_str()));
    // v1x-ux: metin degisince bolmeler yeniden olculur (sonraki WM_SIZE beklemeden).
    if (st->hwnd != NULL) {
        RECT rc;
        if (GetClientRect(st->hwnd, &rc))
            update_status_parts(st, (int)(rc.right - rc.left));
    }
}

void update_status_parts(MainWindowState *st, int client_w) {
    if (st == nullptr || st->h_status == NULL)
        return;
    // v1x-ux: bolmeler sabit degil, metin olcumunden hesaplanir ("reasoning: ..."
    // bolmesi dar pencerede kirpiliyordu). Hesap saf fonksiyonda (layout_widths.h).
    const int pad = st->theme.sc(12);
    const int want1 = measure_ctrl_text_px(st->h_status, utf8_to_utf16(st->status_text1)) + pad;
    // Son bolme sag kenara uzanir; boyutlandirma tutamaci (SBARS_SIZEGRIP) ondan
    // yer yer. XP VM'de "... · Normal" sondan kirpiliyordu: tutamac payi eklenir.
    const int grip = GetSystemMetrics(SM_CXVSCROLL) + st->theme.sc(4);
    const int want2 =
        measure_ctrl_text_px(st->h_status, utf8_to_utf16(st->status_text2)) + pad + grip;
    const StatusPartWidths widths = compute_status_part_widths(
        client_w, st->theme.sc(120), want1, st->theme.sc(70), want2, st->theme.sc(120));
    int parts[3] = {widths.p0, widths.p0 + widths.p1, -1};
    SendMessageW(st->h_status, SB_SETPARTS, 3, reinterpret_cast<LPARAM>(parts));
}

void flush_stream_text(MainWindowState *st) {
    if (st == nullptr)
        return;
    std::string clean = st->turn_utf8_buf.flush();
    if (!clean.empty()) {
        st->model.append_assistant_stream(clean);
        st->transcript.sync_layout(false);
    }
    st->model.finalize_assistant_stream();
}

// v1-i18n: dil ayarlardan degistiginde olusturulmus tum sabit metinleri tazeler
// (baslik, dugmeler, menuler, kenar cubugu, onay dugmeleri, durum cubugu,
// oneri listesi). Uygulanmazsa en gec yeniden acilista dil degisimi gecerli olur.
void refresh_static_texts(MainWindowState *st) {
    if (st == nullptr || st->hwnd == NULL)
        return;
    update_window_title(st);
    update_cwd_label(st);
    st->sidebar.refresh_texts();
    st->transcript.refresh_texts();
    SetWindowTextW(st->h_btn_send,
                   to_wide_ui(st->turn_running ? L("Stop", "Durdur") : L("Send", "G\xC3\xB6nder"))
                       .c_str());
    SetWindowTextW(st->h_btn_refresh, to_wide_ui(L("Refresh", "Yenile")).c_str());
    SetWindowTextW(st->h_btn_attach,
                   to_wide_ui(L("Add\xE2\x80\xA6", "Ekle\xE2\x80\xA6")).c_str());
    SetWindowTextW(st->h_btn_browse,
                   to_wide_ui(L("Browse\xE2\x80\xA6", "De\xC4\x9Fi\xC5\x9Ftir\xE2\x80\xA6")).c_str());
    SetWindowTextW(st->h_lbl_effort,
                   to_wide_ui(L("Reasoning:", "D\xC3\xBC\xC5\x9F\xC3\xBCnme:")).c_str());
    populate_effort_combo(st);
    st->suggest.set_entries(gui_suggestion_entries());

    if (st->h_menu != NULL) {
        auto set_top = [&](int pos, const char *txt) {
            HMENU sub = GetSubMenu(st->h_menu, pos);
            ModifyMenuW(st->h_menu, static_cast<UINT>(pos), MF_BYPOSITION | MF_POPUP,
                        reinterpret_cast<UINT_PTR>(sub), to_wide_ui(txt).c_str());
        };
        auto set_item = [&](HMENU m, UINT id, const char *txt) {
            if (m != NULL)
                ModifyMenuW(m, id, MF_BYCOMMAND | MF_STRING, id, to_wide_ui(txt).c_str());
        };
        set_top(0, L("&File", "&Dosya"));
        set_top(1, L("&Edit", "D\xC3\xBC&zen"));
        set_top(2, L("&View", "&G\xC3\xB6r\xC3\xBCn\xC3\xBCm"));
        set_top(3, L("&Tools", "&Ara\xC3\xA7lar"));
        set_top(4, L("&Help", "&Yard\xC4\xB1m"));
        HMENU m_file = GetSubMenu(st->h_menu, 0);
        HMENU m_edit = GetSubMenu(st->h_menu, 1);
        HMENU m_view = GetSubMenu(st->h_menu, 2);
        HMENU m_tools = GetSubMenu(st->h_menu, 3);
        HMENU m_help = GetSubMenu(st->h_menu, 4);
        set_item(m_file, IDM_FILE_NEW, L("New chat\tCtrl+N", "Yeni sohbet\tCtrl+N"));
        set_item(m_file, IDM_FILE_ATTACH,
                 L("Add file\xE2\x80\xA6\tCtrl+O", "Dosya ekle\xE2\x80\xA6\tCtrl+O"));
        set_item(m_file, IDM_FILE_EXIT, L("Exit\tAlt+F4", "\xC3\x87\xC4\xB1k\xC4\xB1\xC5\x9F\tAlt+F4"));
        set_item(m_edit, IDM_EDIT_COPY, L("Copy\tCtrl+C", "Kopyala\tCtrl+C"));
        if (m_view != NULL) {
            HMENU m_theme = GetSubMenu(m_view, 0);
            if (m_theme != NULL)
                ModifyMenuW(m_view, 0, MF_BYPOSITION | MF_POPUP,
                            reinterpret_cast<UINT_PTR>(m_theme),
                            to_wide_ui(L("Theme", "Tema")).c_str());
            set_item(m_theme, IDM_VIEW_THEME_TEAL, "Teal");
            set_item(m_theme, IDM_VIEW_THEME_GRAY,
                     L("Classic gray", "Klasik gri"));
            set_item(m_view, IDM_VIEW_SIDEBAR,
                     L("Sidebar", "Kenar \xC3\xA7ubu\xC4\x9Fu"));
        }
        set_item(m_tools, IDM_TOOLS_TEST,
                 L("Test connection", "Ba\xC4\x9Flant\xC4\xB1y\xC4\xB1 test et"));
        set_item(m_tools, IDM_TOOLS_SETTINGS, L("Settings\xE2\x80\xA6", "Ayarlar\xE2\x80\xA6"));
        set_item(m_help, IDM_HELP_ABOUT, L("About", "Hakk\xC4\xB1nda"));
        sync_menu_checks(st);
    }

    update_status_bar(st);
    if (st->h_composer != NULL)
        InvalidateRect(st->h_composer, NULL, FALSE);
    InvalidateRect(st->hwnd, NULL, TRUE);
}

void hide_suggest(MainWindowState *st) {
    if (st == nullptr)
        return;
    st->suggest.hide();
    if (st->h_lst_suggest != NULL)
        ShowWindow(st->h_lst_suggest, SW_HIDE);
}

void refresh_suggest(MainWindowState *st) {
    if (st == nullptr || st->h_lst_suggest == NULL || st->suggest_suppress)
        return;
    const std::string text = get_window_utf8(st->h_composer);
    const bool show = st->suggest.update(text);
    if (!show) {
        ShowWindow(st->h_lst_suggest, SW_HIDE);
        return;
    }
    SendMessageW(st->h_lst_suggest, LB_RESETCONTENT, 0, 0);
    const std::vector<size_t> &m = st->suggest.matches();
    for (size_t i = 0; i < m.size(); ++i) {
        const SuggestionEntry &e = st->suggest.entries()[m[i]];
        std::string row = e.name;
        if (!e.description.empty())
            row += " \xE2\x80\x94 " + e.description;
        std::wstring w = utf8_to_utf16(row);
        SendMessageW(st->h_lst_suggest, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(w.c_str()));
    }
    SendMessageW(st->h_lst_suggest, LB_SETCURSEL, static_cast<WPARAM>(st->suggest.selected()), 0);
    layout_controls(st);
    SetWindowPos(st->h_lst_suggest, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    InvalidateRect(st->h_lst_suggest, NULL, TRUE);
}

void apply_completion_text(MainWindowState *st, const std::string &text) {
    if (st == nullptr || st->h_composer == NULL || text.empty())
        return;
    st->suggest_suppress = true;
    SetWindowTextW(st->h_composer, utf8_to_utf16(text).c_str());
    const size_t n = static_cast<size_t>(GetWindowTextLengthW(st->h_composer));
    SendMessageW(st->h_composer, EM_SETSEL, n, n);
    st->suggest_suppress = false;
    hide_suggest(st);
    update_composer_height_if_needed(st);
    SetFocus(st->h_composer);
}

void apply_suggestion(MainWindowState *st) {
    if (st == nullptr || !st->suggest.visible())
        return;
    const std::string done = st->suggest.completion();
    if (done.empty()) {
        hide_suggest(st);
        return;
    }
    apply_completion_text(st, done);
}

// v0.1 r20-U2: Tab/Shift+Tab sırası — görsel düzen (yukarıdan aşağıya).
void build_tab_order(MainWindowState *st, std::vector<HWND> &order) {
    order.clear();
    if (st == nullptr)
        return;
    if (st->prefs.sidebar_visible) {
        order.push_back(st->sidebar.h_btn_new);
        order.push_back(st->sidebar.h_lst_sessions);
        order.push_back(st->sidebar.h_btn_skills);
        order.push_back(st->sidebar.h_btn_memory);
        order.push_back(st->sidebar.h_btn_settings);
    }
    order.push_back(st->transcript.hwnd());
    order.push_back(st->h_cmb_model);
    order.push_back(st->h_btn_refresh);
    order.push_back(st->h_chk_yolo);
    order.push_back(st->h_cmb_effort);
    order.push_back(st->h_btn_browse);
    for (size_t i = 0; i < st->attach_buttons.size(); ++i)
        order.push_back(st->attach_buttons[i]);
    order.push_back(st->h_composer);
    order.push_back(st->h_btn_attach);
    order.push_back(st->h_btn_send);
}

void focus_step_ui(MainWindowState *st, int delta) {
    if (st == nullptr || st->hwnd == NULL)
        return;
    std::vector<HWND> order;
    build_tab_order(st, order);
    std::vector<bool> usable;
    usable.reserve(order.size());
    for (size_t i = 0; i < order.size(); ++i) {
        HWND h = order[i];
        usable.push_back(h != NULL && IsWindowVisible(h) && IsWindowEnabled(h));
    }
    HWND focus = GetFocus();
    int current = -1;
    for (size_t i = 0; i < order.size(); ++i) {
        if (order[i] == focus) {
            current = static_cast<int>(i);
            break;
        }
    }
    // Odak sıradaki bir denetimde değilse (onay düğmeleri, pencerenin kendisi)
    // Tab composer'a döner.
    if (current < 0) {
        if (st->h_composer != NULL && IsWindowEnabled(st->h_composer))
            SetFocus(st->h_composer);
        return;
    }
    const int next = focus_step(usable, current, delta);
    if (next >= 0 && next < static_cast<int>(order.size()))
        SetFocus(order[static_cast<size_t>(next)]);
}

void sync_attach_strip(MainWindowState *st) {
    if (st == nullptr || st->hwnd == NULL)
        return;
    for (size_t i = 0; i < st->attach_buttons.size(); ++i) {
        if (st->attach_buttons[i] != NULL)
            DestroyWindow(st->attach_buttons[i]);
    }
    st->attach_buttons.clear();

    HINSTANCE hinst = GetModuleHandleW(NULL);
    for (size_t i = 0; i < st->attachments.size() && i < kAttachMaxFiles; ++i) {
        std::string label = "x " + sanitize_output(st->attachments[i].name) + " (" +
                            attach_human_size(st->attachments[i].bytes) + ")";
        // Şerit etiketi kısa tutulur (uzun adlar taşmasın).
        if (label.size() > 42)
            label = label.substr(0, 39) + "...";
        std::wstring w = utf8_to_utf16(label);
        HWND b = CreateWindowExW(0, L"BUTTON", w.c_str(),
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 10,
                                 10, st->hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(
                                     IDC_BTN_ATTACH_REMOVE_FIRST + static_cast<int>(i))),
                                 hinst, NULL);
        if (b != NULL && st->theme.ui_font != NULL)
            SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(st->theme.ui_font), FALSE);
        st->attach_buttons.push_back(b);
    }
    layout_controls(st);
    InvalidateRect(st->hwnd, NULL, TRUE);
}

// Ekli dosya yollarını doğrular ve listeye ekler. Dönüş: eklenen sayısı.
size_t add_attachment_paths(MainWindowState *st, const std::vector<std::wstring> &paths) {
    if (st == nullptr)
        return 0;
    size_t added = 0;
    for (size_t i = 0; i < paths.size(); ++i) {
        if (st->attachments.size() >= kAttachMaxFiles) {
            st->model.add_warning(
                "! " + std::string(L("at most ", "en çok ")) +
                std::to_string((unsigned long long)kAttachMaxFiles) +
                L(" files can be attached", " dosya eklenebilir"));
            break;
        }
        const std::string path8 = fs_utf8_from_wide(paths[i]);
        if (path8.empty())
            continue;
        const std::string name = attach_name_from_path(path8);
        if (name.empty())
            continue;
        if (attach_is_image_name(name)) {
            std::wstring m = to_wide_ui(std::string(L("Image attachments are not supported in ",
                                                      "Görsel ekleme v0.1'de desteklenmiyor: ")) +
                                        (current_lang() == Lang::En
                                             ? "v0.1: " + sanitize_output(name)
                                             : sanitize_output(name)));
            MessageBoxW(st->hwnd, m.c_str(), L"Rasat Agent", MB_OK | MB_ICONINFORMATION);
            continue;
        }
        FsPathFlags flags;
        std::string ferr;
        if (!fs_check_reparse(paths[i], flags, ferr) || flags.target_reparse ||
            flags.ancestor_reparse) {
            st->model.add_warning(
                std::string(L("! file rejected (reparse/check): ", "! dosya reddedildi (reparse/denetim): ")) +
                sanitize_output(name));
            continue;
        }
        WIN32_FILE_ATTRIBUTE_DATA fad;
        ZeroMemory(&fad, sizeof(fad));
        if (!GetFileAttributesExW(paths[i].c_str(), GetFileExInfoStandard, &fad)) {
            st->model.add_warning(std::string(L("! file could not be read: ", "! dosya okunamadı: ")) +
                                  sanitize_output(name));
            continue;
        }
        if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            st->model.add_warning(std::string(L("! a folder cannot be attached: ", "! klasör eklenemez: ")) +
                                  sanitize_output(name));
            continue;
        }
        const size_t bytes = static_cast<size_t>(fad.nFileSizeLow);
        if (fad.nFileSizeHigh != 0 || bytes > kAttachFileMaxBytes) {
            std::wstring m = to_wide_ui(
                std::string(L("File exceeds the 256 KB limit: ", "Dosya 256 KB sınırını aşıyor: ")) +
                sanitize_output(name));
            MessageBoxW(st->hwnd, m.c_str(), L"Rasat Agent", MB_OK | MB_ICONWARNING);
            continue;
        }
        size_t total = bytes;
        for (size_t k = 0; k < st->attachments.size(); ++k)
            total += st->attachments[k].bytes;
        if (!attach_total_within_limit(total - bytes, bytes)) {
            std::wstring m = to_wide_ui(std::string(L("Total attachments exceed the 1 MB limit; file "
                                                      "not added: ",
                                                      "Toplam ek 1 MB sınırını aşıyor; dosya "
                                                      "eklenmedi: ")) +
                                        sanitize_output(name));
            MessageBoxW(st->hwnd, m.c_str(), L"Rasat Agent", MB_OK | MB_ICONWARNING);
            continue;
        }
        bool dup = false;
        for (size_t k = 0; k < st->attachments.size(); ++k) {
            if (st->attachments[k].path_utf8 == path8) {
                dup = true;
                break;
            }
        }
        if (dup)
            continue;
        if (attach_name_sensitive(name)) {
            std::wstring q = to_wide_ui(
                std::string(L("File looks secret/sensitive: ", "Gizli/hassas görünen dosya: ")) +
                sanitize_output(name) + L("\nAttach it anyway?", "\nYine de eklensin mi?"));
            if (MessageBoxW(st->hwnd, q.c_str(), L"Rasat Agent",
                            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
                continue;
        }
        MainWindowState::AttachItem item;
        item.path_utf8 = path8;
        item.name = name;
        item.bytes = bytes;
        st->attachments.push_back(item);
        ++added;
    }
    if (added > 0) {
        sync_attach_strip(st);
        st->model.add_notice(std::to_string((unsigned long long)added) +
                             L(" file(s) attached; their contents are added to the message on send.",
                               " dosya eklendi; gönderimde içerikleri mesaja eklenir."));
        st->transcript.sync_layout(false);
    }
    return added;
}

// Gönderim öncesi okuma attach_read.cpp'dedir (TOCTOU reparse denetimi dahil);
// bu sarmalayıcı yalnız durum listesinden yol/ad tasir.
bool read_attachments(MainWindowState *st, std::vector<AttachContent> &out, std::string &err) {
    std::vector<AttachReadItem> items;
    for (size_t i = 0; i < st->attachments.size(); ++i) {
        AttachReadItem item;
        item.path_utf8 = st->attachments[i].path_utf8;
        item.name = st->attachments[i].name;
        items.push_back(item);
    }
    return read_attach_files(items, out, err);
}

void clear_attachments(MainWindowState *st) {
    if (st == nullptr)
        return;
    st->attachments.clear();
    sync_attach_strip(st);
}

void on_attach_clicked(MainWindowState *st) {
    if (st == nullptr || st->turn_running)
        return;
    // Çoklu seçim için tamponu büyük tut (GetOpenFileNameW sınırı).
    std::vector<wchar_t> buf(64 * 1024, L'\0');
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = st->hwnd;
    // v1-i18n: dosya secim kutusu filtre etiketleri secili dilde (yapi ayni).
    ofn.lpstrFilter = (current_lang() == Lang::En) ? kAttachFilterEn : kAttachFilterTr;
    ofn.lpstrFile = &buf[0];
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    // Seçim kutusu çalışma klasöründe açılsın (XP VM bulgusu: Belgelerim'de açılıyordu).
    const std::wstring init_dir = to_wide_ui(st->cwd_utf8);
    if (!init_dir.empty())
        ofn.lpstrInitialDir = init_dir.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER |
                OFN_NOCHANGEDIR;
    // comdlg32 importu eklemeden (build.sh LIBS sabit; XP/Win2000'de comdlg32
    // vardır) GetOpenFileNameW çalışma anında bulunur.
    typedef BOOL(WINAPI * GetOpenFileNameWFn)(LPOPENFILENAMEW);
    HMODULE comdlg = LoadLibraryW(L"comdlg32.dll");
    if (comdlg == NULL)
        return;
    GetOpenFileNameWFn get_open =
        reinterpret_cast<GetOpenFileNameWFn>((void *)GetProcAddress(comdlg, "GetOpenFileNameW"));
    const BOOL picked = (get_open != NULL) ? get_open(&ofn) : FALSE;
    FreeLibrary(comdlg);
    // Kutu kapanınca odak composer'a döner (onay kartı düğmesine düşüp Enter'la
    // yanlışlıkla onay/ret verilmesin).
    if (st->h_composer != NULL)
        SetFocus(st->h_composer);
    if (!picked)
        return;
    // Çoklu seçim: "dizin\0dosya1\0dosya2\0\0"; tek seçim: "tam yol\0".
    std::vector<std::wstring> paths;
    const wchar_t *p = &buf[0];
    const std::wstring first(p);
    p += first.size() + 1;
    if (*p == L'\0') {
        paths.push_back(first);
    } else {
        const std::wstring dir = first;
        while (*p != L'\0') {
            const std::wstring leaf(p);
            paths.push_back(dir + L"\\" + leaf);
            p += leaf.size() + 1;
        }
    }
    add_attachment_paths(st, paths);
}

void on_drop_files(MainWindowState *st, HDROP drop) {
    if (st == nullptr || drop == NULL)
        return;
    const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
    std::vector<std::wstring> paths;
    for (UINT i = 0; i < n; ++i) {
        const UINT len = DragQueryFileW(drop, i, NULL, 0);
        if (len == 0)
            continue;
        std::vector<wchar_t> buf(static_cast<size_t>(len) + 1, L'\0');
        if (DragQueryFileW(drop, i, &buf[0], len + 1) == 0)
            continue;
        paths.push_back(std::wstring(&buf[0]));
    }
    DragFinish(drop);
    add_attachment_paths(st, paths);
}

void refresh_sessions_list(MainWindowState *st) {
    if (st == nullptr)
        return;
    if (st->preview_mode) {
        st->sidebar.populate_preview_sessions();
        return;
    }
    std::vector<SessionSummary> list;
    std::string err;
    if (list_sessions(st->target, 200, list, err))
        st->sidebar.set_sessions(list, st->sidebar.active_session_id);
}

void refresh_skills_cache(MainWindowState *st) {
    if (st == nullptr)
        return;
    if (st->preview_mode) {
        st->skills_cache.clear();
        SkillEntry s1 = {"windows-xp",
                         L("Windows XP SP3 compatibility and import audit",
                           "Windows XP SP3 uyumluluk ve import denetimi"),
                         L("system", "sistem"), "windows-xp"};
        SkillEntry s2 = {L("file-organization", "dosya-duzeni"),
                         L("Safe file reading and atomic write guide",
                           "Güvenli dosya okuma ve atomik yazma rehberi"),
                         L("tool", "arac"), "dosya-duzeni"};
        SkillEntry s3 = {L("summary-writer", "ozet-yaz"),
                         L("Short technical report and change summary",
                           "Kısa teknik rapor ve değişiklik özeti"),
                         L("general", "genel"), "ozet-yaz"};
        st->skills_cache.push_back(s1);
        st->skills_cache.push_back(s2);
        st->skills_cache.push_back(s3);
        st->sidebar.update_skills_count(st->skills_cache.size());
        return;
    }
    st->skills_cache = load_skills_entries(st->target.home);
    st->sidebar.update_skills_count(st->skills_cache.size());
}

void apply_theme_to_window(MainWindowState *st, UiTheme next_theme, bool save_ini) {
    if (st == nullptr)
        return;
    st->prefs.theme = next_theme;
    st->theme.set_theme(next_theme);

    apply_control_border(st->h_composer, st->theme.colors.use_sunken_edge);
    st->sidebar.apply_theme(st->theme);
    st->transcript.apply_theme();

    sync_menu_checks(st);
    if (save_ini)
        persist_prefs(st);
    if (st->hwnd != NULL) {
        RedrawWindow(st->hwnd, NULL, NULL,
                     RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
}

void toggle_sidebar(MainWindowState *st) {
    if (st == nullptr)
        return;
    st->prefs.sidebar_visible = !st->prefs.sidebar_visible;
    st->sidebar.set_visible(st->prefs.sidebar_visible);
    sync_menu_checks(st);
    persist_prefs(st);
    layout_controls(st);
    InvalidateRect(st->hwnd, NULL, TRUE);
}

// Composer 1..5 satir yuksekligi
int composer_line_height(const MainWindowState *st) {
    if (st == nullptr || st->hwnd == NULL)
        return 16;
    HDC dc = GetDC(st->hwnd);
    int h = st->theme.sc(15);
    if (dc != NULL) {
        HGDIOBJ old = (st->theme.ui_font != NULL) ? SelectObject(dc, st->theme.ui_font) : NULL;
        TEXTMETRICW tm;
        ZeroMemory(&tm, sizeof(tm));
        if (GetTextMetricsW(dc, &tm) && tm.tmHeight > 0)
            h = tm.tmHeight + tm.tmExternalLeading;
        if (old != NULL)
            SelectObject(dc, old);
        ReleaseDC(st->hwnd, dc);
    }
    return h > 0 ? h : 15;
}

void update_composer_height_if_needed(MainWindowState *st) {
    if (st == nullptr || st->h_composer == NULL)
        return;
    int lines = static_cast<int>(SendMessageW(st->h_composer, EM_GETLINECOUNT, 0, 0));
    if (lines < 1)
        lines = 1;
    bool need_scroll = (lines > 5);
    int clamped = (lines > 5) ? 5 : lines;
    ShowScrollBar(st->h_composer, SB_VERT, need_scroll ? TRUE : FALSE);
    if (clamped != st->composer_lines) {
        st->composer_lines = clamped;
        layout_controls(st);
    }
}

LRESULT CALLBACK composer_subclass_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindowState *st =
        reinterpret_cast<MainWindowState *>(static_cast<LONG_PTR>(GetWindowLongW(hwnd, GWL_USERDATA)));
    if (st == nullptr || st->composer_orig_proc == NULL)
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_KEYDOWN)
        st->composer_swallow_char = false;

    if (msg == WM_CHAR) {
        // v0.1 r20-U1: Enter/Tab öneriyi tamamladıysa TranslateMessage'ın ürettiği
        // satır sonu ('\r') / sekme ('\t') karakteri composer'a yazılmaz.
        if (st->composer_swallow_char) {
            const bool swallow = composer_should_swallow_char(static_cast<unsigned int>(wParam));
            st->composer_swallow_char = false;
            if (swallow)
                return 0;
        }
        return CallWindowProcW(st->composer_orig_proc, hwnd, msg, wParam, lParam);
    }

    if (msg == WM_KEYDOWN) {
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (st->suggest.visible()) {
            // "/" önerisi açıkken klavye listede gezinir; odak composer'da kalır.
            if (wParam == VK_UP || wParam == VK_DOWN) {
                st->suggest.move(wParam == VK_UP ? -1 : 1);
                if (st->h_lst_suggest != NULL)
                    SendMessageW(st->h_lst_suggest, LB_SETCURSEL,
                                 static_cast<WPARAM>(st->suggest.selected()), 0);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                hide_suggest(st);
                return 0;
            }
        }
        if (wParam == VK_RETURN) {
            // v0.1 r20-U1: Enter öneriyi "/effort " olarak tamamlar (satır sonu yok).
            const ComposerSuggestKeyAction act = composer_suggest_key(st->suggest, true, shift);
            if (act.consumed) {
                st->composer_swallow_char = act.swallow_char;
                apply_completion_text(st, act.text);
                return 0;
            }
            if (!shift) {
                // Gönder: Enter tüketilir, composer'a '\r' eklenmez.
                st->composer_swallow_char = true;
                if (!st->turn_running && IsWindowEnabled(hwnd))
                    PostMessageW(st->hwnd, WM_COMMAND, MAKEWPARAM(IDC_BTN_SEND, BN_CLICKED),
                                 reinterpret_cast<LPARAM>(st->h_btn_send));
                return 0;
            }
        }
    }

    LRESULT res = CallWindowProcW(st->composer_orig_proc, hwnd, msg, wParam, lParam);

    if (msg == WM_PAINT) {
        if (GetWindowTextLengthW(hwnd) == 0) {
            HDC dc = GetDC(hwnd);
            if (dc != NULL) {
                RECT rc;
                SendMessageW(hwnd, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&rc));
                HGDIOBJ old_f = SelectObject(dc, st->theme.ui_font);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(128, 128, 128));
                std::wstring hint_w = utf8_to_utf16(std::string(L(
                    "Ask something or type / for commands",
                    "Bir \xC5\x9F" "ey sor ya da / ile komut yaz")));
                DrawTextW(dc, hint_w.c_str(), static_cast<int>(hint_w.size()), &rc,
                          DT_LEFT | DT_TOP | DT_NOPREFIX | DT_SINGLELINE | DT_END_ELLIPSIS);
                SelectObject(dc, old_f);
                ReleaseDC(hwnd, dc);
            }
        }
    } else if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_SETTEXT) {
        InvalidateRect(hwnd, NULL, FALSE);
    }
    return res;
}

void layout_controls(MainWindowState *st) {
    if (st == nullptr || st->hwnd == NULL)
        return;
    RECT rc;
    GetClientRect(st->hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0)
        return;

    SendMessageW(st->h_status, WM_SIZE, 0, 0);
    update_status_parts(st, w);
    RECT st_rc;
    GetWindowRect(st->h_status, &st_rc);
    int st_h = st_rc.bottom - st_rc.top;
    if (st_h < 18)
        st_h = 20;

    const int M = st->theme.sc(8);
    const int G = st->theme.sc(6);
    const int content_h = h - st_h - 2 * M;

    int right_x = M;
    if (st->prefs.sidebar_visible) {
        const int sb_w = st->theme.sc(kSidebarWidthPx);
        st->sidebar.layout(M, M, sb_w, content_h > 80 ? content_h : 80, st->theme);
        right_x = M + sb_w + st->theme.sc(8);
    }

    int right_w = w - right_x - M;
    if (right_w < st->theme.sc(240))
        right_w = st->theme.sc(240);

    // Alt satir: Model + combobox + Düşünme + YOLO + Klasor + Degistir...
    const int bar_h = st->theme.sc(24);
    const int bar_y = h - st_h - M - bar_h;

    const int lbl_model_w = st->theme.sc(34);
    const int cmb_model_min_w = st->theme.sc(112);
    // v1x-ux: combo kutusu uzun model adlarini kirpmayacak kadar genisler;
    // tavan, sagdaki sabit kontroller + klasor etiketi tabaninin biraktigi alandir
    // (o sabitler asagida tanimli; onlarla ayni degerler toplanir).
    const int cmb_rest_w = st->theme.sc(44) + st->theme.sc(6) + st->theme.sc(16) +
                           st->theme.sc(2) + st->theme.sc(34) + st->theme.sc(8) +
                           st->theme.sc(54) + st->theme.sc(2) + st->theme.sc(90) +
                           st->theme.sc(6) + G + st->theme.sc(74) + st->theme.sc(24);
    const int cmb_model_cap_w = right_w - lbl_model_w - st->theme.sc(2) -
                                st->theme.sc(4) - cmb_rest_w;
    const int cmb_model_w =
        compute_combo_box_width(st->cmb_model_want_px, cmb_model_min_w, cmb_model_cap_w);
    const int btn_refresh_w = st->theme.sc(44);
    const int chk_box_w = st->theme.sc(16);
    const int lbl_yolo_w = st->theme.sc(34);
    const int btn_browse_w = st->theme.sc(74);
    const int lbl_effort_w = st->theme.sc(54);
    const int cmb_effort_w = st->theme.sc(90);

    int cx = right_x;
    MoveWindow(st->h_lbl_model, cx, bar_y + st->theme.sc(4), lbl_model_w, st->theme.sc(16), TRUE);
    cx += lbl_model_w + st->theme.sc(2);
    MoveWindow(st->h_cmb_model, cx, bar_y + 1, cmb_model_w, st->theme.sc(140), TRUE);
    cx += cmb_model_w + st->theme.sc(4);
    MoveWindow(st->h_btn_refresh, cx, bar_y, btn_refresh_w, bar_h, TRUE);
    cx += btn_refresh_w + st->theme.sc(6);
    MoveWindow(st->h_chk_yolo, cx, bar_y + st->theme.sc(4), chk_box_w, st->theme.sc(16), TRUE);
    cx += chk_box_w + st->theme.sc(2);
    MoveWindow(st->h_lbl_yolo, cx, bar_y + st->theme.sc(4), lbl_yolo_w, st->theme.sc(16), TRUE);
    cx += lbl_yolo_w + st->theme.sc(8);
    // v0.1: Model kutusunun yanında "Düşünme:" açılır listesi.
    MoveWindow(st->h_lbl_effort, cx, bar_y + st->theme.sc(4), lbl_effort_w,
               st->theme.sc(16), TRUE);
    cx += lbl_effort_w + st->theme.sc(2);
    MoveWindow(st->h_cmb_effort, cx, bar_y + 1, cmb_effort_w, st->theme.sc(160), TRUE);
    cx += cmb_effort_w + st->theme.sc(6);

    int browse_x = right_x + right_w - btn_browse_w;
    int cwd_w = browse_x - G - cx;
    if (cwd_w < st->theme.sc(24))
        cwd_w = st->theme.sc(24);
    MoveWindow(st->h_lbl_cwd, cx, bar_y + st->theme.sc(4), cwd_w, st->theme.sc(16), TRUE);
    MoveWindow(st->h_btn_browse, browse_x, bar_y, btn_browse_w, bar_h, TRUE);

    // Composer (1..5 satir) + Ekle... + Gonder/Durdur
    const int lh = composer_line_height(st);
    int comp_h = st->composer_lines * lh + st->theme.sc(12);
    if (comp_h < st->theme.sc(28))
        comp_h = st->theme.sc(28);
    const int btn_send_w = st->theme.sc(84);
    const int btn_attach_w = st->theme.sc(64);
    const int comp_y = bar_y - G - comp_h;
    int comp_w = right_w - btn_send_w - btn_attach_w - 2 * G;
    if (comp_w < st->theme.sc(120))
        comp_w = st->theme.sc(120);

    MoveWindow(st->h_composer, right_x, comp_y, comp_w, comp_h, TRUE);
    int send_h = (comp_h < st->theme.sc(36)) ? comp_h : st->theme.sc(30);
    int send_y = comp_y + comp_h - send_h;
    MoveWindow(st->h_btn_attach, right_x + comp_w + G, send_y, btn_attach_w, send_h, TRUE);
    MoveWindow(st->h_btn_send, right_x + comp_w + G + btn_attach_w + G, send_y, btn_send_w,
               send_h, TRUE);

    // Ek şeridi (kaldırılabilir düğmeler) — composer'ın hemen üstünde.
    int strip_h = 0;
    int strip_y = comp_y;
    if (!st->attach_buttons.empty()) {
        const int chip_h = st->theme.sc(20);
        const int chip_gap = st->theme.sc(4);
        int row = 0;
        int row_x = 0;
        for (size_t i = 0; i < st->attach_buttons.size(); ++i) {
            std::string label = (i < st->attachments.size())
                                    ? st->attachments[i].name
                                    : std::string("dosya");
            int cw = static_cast<int>(label.size()) * st->theme.sc(7) + st->theme.sc(22);
            if (cw < st->theme.sc(92))
                cw = st->theme.sc(92);
            if (cw > st->theme.sc(170))
                cw = st->theme.sc(170);
            if (row_x > 0 && row_x + cw > right_w) {
                ++row;
                row_x = 0;
            }
            MoveWindow(st->attach_buttons[i], right_x + row_x, comp_y - G - chip_h - row * (chip_h + 2),
                       cw, chip_h, TRUE);
            row_x += cw + chip_gap;
        }
        st->attach_rows = row + 1;
        strip_h = st->attach_rows * (chip_h + 2) + st->theme.sc(2);
        strip_y = comp_y - G - strip_h;
    } else {
        st->attach_rows = 0;
    }

    // "/" öneri listesi — composer'ın (ve varsa ek şeridinin) hemen üstünde.
    if (st->h_lst_suggest != NULL) {
        if (st->suggest.visible()) {
            size_t rows = st->suggest.match_count();
            if (rows > SlashSuggestModel::kMaxVisible)
                rows = SlashSuggestModel::kMaxVisible;
            if (rows < 1)
                rows = 1;
            const int item_h = st->theme.sc(18);
            int list_h = static_cast<int>(rows) * item_h + st->theme.sc(4);
            int list_w = right_w;
            if (list_w > st->theme.sc(460))
                list_w = st->theme.sc(460);
            int base_y = (strip_h > 0) ? strip_y : comp_y;
            MoveWindow(st->h_lst_suggest, right_x, base_y - G - list_h, list_w, list_h, TRUE);
            SetWindowPos(st->h_lst_suggest, HWND_TOP, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
        } else {
            ShowWindow(st->h_lst_suggest, SW_HIDE);
        }
    }

    // Transcript paneli
    int trans_h = ((strip_h > 0) ? strip_y : comp_y) - G - M;
    if (trans_h < st->theme.sc(80))
        trans_h = st->theme.sc(80);
    MoveWindow(st->transcript.hwnd(), right_x, M, right_w, trans_h, TRUE);
}

void set_turn_controls_enabled(MainWindowState *st, bool idle) {
    if (st == nullptr)
        return;
    BOOL b_idle = idle ? TRUE : FALSE;
    st->sidebar.set_enabled(idle);
    EnableWindow(st->h_btn_browse, b_idle);
    EnableWindow(st->h_chk_yolo, b_idle);
    EnableWindow(st->h_cmb_model, b_idle);
    if (st->h_btn_refresh != NULL)
        EnableWindow(st->h_btn_refresh, b_idle);
    EnableWindow(st->h_composer, b_idle);
    if (st->h_cmb_effort != NULL)
        EnableWindow(st->h_cmb_effort,
                     b_idle && !current_effort_options(st).empty());
    if (st->h_btn_attach != NULL)
        EnableWindow(st->h_btn_attach, b_idle);
    if (!idle)
        hide_suggest(st);
    EnableWindow(st->h_btn_send, TRUE);
    SetWindowTextW(st->h_btn_send,
                   to_wide_ui(idle ? L("Send", "G\xC3\xB6nder") : L("Stop", "Durdur")).c_str());
}

AgentUi make_worker_ui(HWND hwnd, ApprovalGate *gate) {
    AgentUi ui;
    ui.on_text = [hwnd](const std::string &s) {
        post_ui_payload(hwnd, WM_APP_TEXT, new UiTextPayload{s});
    };
    ui.on_tool_start = [hwnd](const std::string &name, const std::string &args_json) {
        post_ui_payload(hwnd, WM_APP_TOOL_START, new UiToolStartPayload{name, args_json});
    };
    ui.on_tool_end = [hwnd](const std::string &name, const std::string &result_json) {
        post_ui_payload(hwnd, WM_APP_TOOL_END, new UiToolEndPayload{name, result_json});
    };
    ui.ask_approval = [hwnd, gate](const std::string &tool, const std::string &summary,
                                   const std::string &reason) -> ApprovalAnswer {
        unsigned long gen = gate->arm();
        if (gen == 0)
            return ApprovalAnswer::No;
        if (!post_ui_payload(hwnd, WM_APP_APPROVAL,
                             new UiApprovalPayload{gen, tool, summary, reason})) {
            gate->disarm(gen);
            return ApprovalAnswer::No;
        }
        return gate->wait(&g_cancel);
    };
    ui.on_notice = [hwnd](const std::string &s) {
        post_ui_payload(hwnd, WM_APP_NOTICE, new UiNoticePayload{s});
    };
    return ui;
}

void rebuild_session(MainWindowState *st) {
    if (st == nullptr || st->preview_mode)
        return;
    AgentConfig cfg;
    cfg.model = st->target.cfg.model;
    cfg.reasoning_effort = st->target.cfg.reasoning_effort;
    cfg.mode = st->yolo ? ApprovalMode::Yolo : ApprovalMode::Normal;
    cfg.tool_ctx.cwd_utf8 = st->cwd_utf8;
    cfg.tool_ctx.cancel_flag = &g_cancel;

    AgentUi ui = make_worker_ui(st->hwnd, &st->gate);
    std::vector<std::string> notes;
    // r19-O03: yeni oturumun kimliği kenar çubuğunda etkin oturum olur; aksi
    // halde ilk turdan sonra listeye tıklama kendi dosyasını kilitler (Win32 32).
    std::string sid;
    setup_agent_session(st->target, st->cwd_utf8, cfg, ui, notes, &sid);
    st->sidebar.active_session_id = sid;
    for (size_t i = 0; i < notes.size(); ++i)
        st->model.add_warning("! " + sanitize_output(notes[i]));
    ChatTransport transport = make_https_provider_transport(st->target.cfg, st->target.ca_path);
    st->session.reset(new AgentSession(cfg, transport, ui));
    st->last_prompt_tokens = 0;
    st->transcript.sync_layout(false);
    update_status_bar(st);
}

DWORD WINAPI turn_worker_proc(LPVOID raw) {
    std::unique_ptr<TurnWorkerArgs> args(static_cast<TurnWorkerArgs *>(raw));
    TurnResult r = args->session->run_turn(args->user_text);
    post_ui_payload(args->hwnd, WM_APP_TURN_DONE, new UiTurnDonePayload{r});
    return 0;
}

void resolve_approval(MainWindowState *st, unsigned long gen, ApprovalAnswer ans) {
    if (st == nullptr || !st->model.has_pending_approval())
        return;
    ApprovalCardState card_st = ApprovalCardState::Rejected;
    if (ans == ApprovalAnswer::Yes)
        card_st = ApprovalCardState::Approved;
    else if (ans == ApprovalAnswer::Session)
        card_st = ApprovalCardState::ApprovedSession;

    // Onizleme modunda dugmeler yalniz karti kapatir (kaldirir).
    // Gercek oturumda kart kapanir, karar + tam metin transcript'te satir olarak kalir.
    st->model.resolve_approval_card(gen, card_st, st->preview_mode);
    unsigned long active_gen = st->pending_approval_gen;
    st->pending_approval_gen = 0;
    st->transcript.sync_layout(false);

    if (!st->preview_mode && active_gen != 0)
        st->gate.answer_generation(active_gen, ans);

    if (st->turn_running && IsWindowEnabled(st->h_btn_send))
        SetFocus(st->h_btn_send);
    else if (st->h_composer != NULL && IsWindowEnabled(st->h_composer))
        SetFocus(st->h_composer);
    else
        SetFocus(st->transcript.hwnd());
}

void on_stop_clicked(MainWindowState *st) {
    if (st == nullptr || !st->turn_running)
        return;
    st->cancel_requested = true;
    InterlockedExchange(&g_cancel, 1);
    if (st->model.has_pending_approval())
        resolve_approval(st, st->pending_approval_gen, ApprovalAnswer::No);
    SetFocus(st->transcript.hwnd());
    EnableWindow(st->h_btn_send, FALSE);
    update_status_bar(st);
}

void commit_model_from_combo(MainWindowState *st) {
    if (st == nullptr || st->h_cmb_model == NULL || st->turn_running)
        return;
    std::string cand = trim(get_window_utf8(st->h_cmb_model));
    if (cand == st->target.cfg.model)
        return;
    if (!slash_model_name_valid(cand)) {
        st->model.add_warning(
            std::string(L("Warning: invalid model name: ", "Uyar\xC4\xB1: ge\xC3\xA7" "ersiz model ad\xC4\xB1: ")) +
            sanitize_output(cand));
        st->transcript.sync_layout(true);
        SetWindowTextW(st->h_cmb_model, utf8_to_utf16(st->target.cfg.model).c_str());
        return;
    }
    st->target.cfg.model = cand;
    if (st->session != nullptr)
        st->session->set_model(cand);
    populate_effort_combo(st);
    update_status_bar(st);
}

void on_new_session(MainWindowState *st) {
    if (st == nullptr || st->turn_running)
        return;
    st->turn_utf8_buf.clear();
    st->model.clear();
    st->sidebar.active_session_id.clear();
    st->session_title = new_chat_title();
    st->last_prompt_tokens = 0;
    update_window_title(st);
    if (st->preview_mode) {
        st->model.add_notice(
            L("A new preview chat was started.", "Yeni \xC3\xB6nizleme sohbeti ba\xC5\x9Flat\xC4\xB1ld\xC4\xB1."));
    } else {
        rebuild_session(st);
        refresh_sessions_list(st);
    }
    st->transcript.sync_layout(true);
    update_status_bar(st);
    SetFocus(st->h_composer);
}

// v0.1.1: GUI oturum sürdürme yolu — hem kenar çubuğu seçimi hem de /resume
// <n|kimlik> slash komutu bu tek yolu kullanır. Durum değişikliği yalnız UI iş
// parçacığında ve ajan turu çalışmıyorken yapılır (ajan iş parçacığıyla yarış yok).
bool resume_session_in_window(MainWindowState *st, const std::string &session_id,
                              const std::string &title_hint, std::string &err) {
    err.clear();
    if (st == nullptr)
        return false;
    if (st->ui_thread_id != 0 && GetCurrentThreadId() != st->ui_thread_id) {
        err = L("session resume must run on the UI thread",
                "oturum s\xC3\xBCrd\xC3\xBCrme yaln\xC4\xB1z aray\xC3\xBCz i\xC5\x9F "
                "par\xC3\xA7" "ac\xC4\xB1\xC4\x9F\xC4\xB1nda yap\xC4\xB1labilir");
        return false;
    }
    if (st->turn_running) {
        err = resume_block_reason(true);
        return false;
    }
    if (!session_id.empty() && session_id == st->sidebar.active_session_id) {
        if (st->h_composer != NULL && IsWindowEnabled(st->h_composer))
            SetFocus(st->h_composer);
        return true;
    }

    std::string title = title_hint;
    if (title.empty()) {
        for (size_t i = 0; i < st->sidebar.sessions.size(); ++i) {
            if (st->sidebar.sessions[i].id == session_id) {
                title = st->sidebar.sessions[i].title;
                break;
            }
        }
    }
    if (st->preview_mode) {
        if (title.empty()) {
            err = L("session not found", "oturum bulunamad\xC4\xB1");
            return false;
        }
        st->sidebar.active_session_id = session_id;
        st->session_title = title;
        update_window_title(st);
        if (st->h_composer != NULL)
            SetFocus(st->h_composer); // r20-U4: oturum seçiminden sonra composer'a dön
        return true;
    }

    if (title.empty()) {
        std::vector<SessionSummary> list;
        std::string lerr;
        if (list_sessions(st->target, 200, list, lerr)) {
            for (size_t i = 0; i < list.size(); ++i) {
                if (list[i].id == session_id) {
                    title = list[i].title;
                    break;
                }
            }
        }
    }
    if (title.empty())
        title = session_id;

    AgentConfig cfg;
    cfg.model = st->target.cfg.model;
    cfg.reasoning_effort = st->target.cfg.reasoning_effort;
    cfg.mode = st->yolo ? ApprovalMode::Yolo : ApprovalMode::Normal;
    cfg.tool_ctx.cwd_utf8 = st->cwd_utf8;
    cfg.tool_ctx.cancel_flag = &g_cancel;

    AgentUi ui = make_worker_ui(st->hwnd, &st->gate);
    std::vector<std::string> notes;
    std::vector<std::string> history;
    if (!setup_resumed_session(st->target, st->cwd_utf8, session_id, cfg, ui, notes, history,
                               err))
        return false;

    ChatTransport transport = make_https_provider_transport(st->target.cfg, st->target.ca_path);
    std::unique_ptr<AgentSession> resumed(new AgentSession(cfg, transport, ui));
    std::string rerr;
    if (!resumed->restore_history(history, rerr)) {
        err = std::string(L("session history could not be loaded: ",
                            "oturum ge\xC3\xA7mi\xC5\x9Fi y\xC3\xBCklenemedi: ")) +
              sanitize_output(rerr);
        return false;
    }

    st->session = std::move(resumed);
    st->sidebar.active_session_id = session_id;
    st->session_title = title;
    st->last_prompt_tokens = 0;
    st->turn_utf8_buf.clear();
    // v0.1: düşünme seviyesi oturum tercihi sürdürmede de geçerli olsun.
    st->session->set_reasoning_effort(st->target.cfg.reasoning_effort);
    populate_effort_combo(st);
    // r19-O04: kırpılmış (restore_history sonrası) geçmiş GUI'ye verilir.
    st->model.populate_from_api_history(api_history_items(st->session->messages_json()));
    for (size_t i = 0; i < notes.size(); ++i)
        st->model.add_warning("! " + sanitize_output(notes[i]));
    refresh_sessions_list(st);
    update_window_title(st);
    st->transcript.sync_layout(true);
    update_status_bar(st);
    // r20-U4: oturum seçimi/yüklemeden sonra odak composer'da kalır.
    if (st->h_composer != NULL && IsWindowEnabled(st->h_composer))
        SetFocus(st->h_composer);
    return true;
}

void on_session_selected(MainWindowState *st) {
    if (st == nullptr || st->turn_running)
        return;
    const SessionSummary *sel = st->sidebar.selected_session();
    if (sel == nullptr)
        return;
    if (sel->id == st->sidebar.active_session_id)
        return;

    std::string err;
    if (!resume_session_in_window(st, sel->id, sel->title, err)) {
        st->model.add_warning(
            std::string(L("Warning: the session could not be opened: ",
                          "Uyar\xC4\xB1: oturum a\xC3\xA7\xC4\xB1lamad\xC4\xB1: ")) +
            sanitize_output(err));
        st->transcript.sync_layout(true);
        return;
    }
}

void on_send_clicked(MainWindowState *st) {
    if (st == nullptr)
        return;
    if (st->turn_running) {
        on_stop_clicked(st);
        return;
    }
    if (st->closing)
        return;

    commit_model_from_combo(st);

    std::string raw = get_window_utf8(st->h_composer);
    std::string trimmed = trim(raw);
    if (trimmed.empty())
        return;

    SetWindowTextW(st->h_composer, L"");
    update_composer_height_if_needed(st);

    if (trimmed[0] == '/') {
        hide_suggest(st);
        handle_slash_command(st, trimmed);
        SetFocus(st->h_composer);
        return;
    }

    // v0.1: ekli dosyalar gönderim anında güvenli okuyucuyla okunur ve
    // kullanıcı mesajına <dosya> blokları olarak eklenir.
    std::vector<AttachContent> attach_items;
    std::string attach_err;
    if (!st->attachments.empty()) {
        if (st->preview_mode) {
            st->model.add_notice(std::to_string((unsigned long long)st->attachments.size()) +
                                 L(" file(s) (preview: contents were not read).",
                                   " dosya (önizleme: içerik okunmadı)."));
        } else if (!read_attachments(st, attach_items, attach_err)) {
            st->model.add_error(std::string(L("Error: file could not be attached: ",
                                              "Hata: dosya eklenemedi: ")) +
                                sanitize_output(attach_err));
            st->transcript.sync_layout(true);
            SetWindowTextW(st->h_composer, utf8_to_utf16(trimmed).c_str());
            return;
        }
    }
    const std::string outgoing = attach_items.empty()
                                     ? trimmed
                                     : attach_build_message(trimmed, attach_items);

    if (st->preview_mode) {
        st->model.add_user_message(sanitize_output(trimmed));
        clear_attachments(st);
        st->model.add_notice(L("Preview mode: no network access.", "Önizleme modu: ağa çıkılmıyor."));
        if (st->session_title == new_chat_title()) {
            st->session_title = make_session_title(trimmed);
            update_window_title(st);
        }
        st->transcript.sync_layout(true);
        update_status_bar(st);
        SetFocus(st->h_composer);
        return;
    }

    if (st->session == nullptr)
        return;

    st->model.add_user_message(sanitize_output(trimmed));
    if (st->session_title == new_chat_title()) {
        st->session_title = make_session_title(trimmed);
        update_window_title(st);
    }
    if (!attach_items.empty()) {
        std::string names;
        for (size_t i = 0; i < attach_items.size(); ++i) {
            if (!names.empty())
                names += ", ";
            names += sanitize_output(attach_items[i].name);
        }
        st->model.add_notice(std::to_string((unsigned long long)attach_items.size()) +
                             L(" file(s) added to the message: ", " dosya mesaja eklendi: ") +
                             names);
        clear_attachments(st);
    }
    st->transcript.sync_layout(true);

    st->turn_utf8_buf.clear();
    st->cancel_requested = false;
    st->turn_running = true;
    st->turn_start_tick = GetTickCount();
    set_turn_controls_enabled(st, false);
    SetTimer(st->hwnd, IDT_TURN_TICK, 250, NULL);
    update_status_bar(st);

    InterlockedExchange(&g_cancel, 0);

    TurnWorkerArgs *args = new TurnWorkerArgs();
    args->hwnd = st->hwnd;
    args->session = st->session.get();
    args->user_text = outgoing;

    HANDLE h_th = CreateThread(NULL, 0, turn_worker_proc, args, 0, NULL);
    if (h_th == NULL) {
        delete args;
        KillTimer(st->hwnd, IDT_TURN_TICK);
        st->turn_running = false;
        set_turn_controls_enabled(st, true);
        update_status_bar(st);
        st->model.add_error(
            L("Error: the worker thread could not be started.",
              "Hata: i\xC5\x9F par\xC3\xA7" "ac\xC4\xB1\xC4\x9F\xC4\xB1 "
              "ba\xC5\x9Flat\xC4\xB1lamad\xC4\xB1."));
        st->transcript.sync_layout(true);
        SetFocus(st->h_composer);
        return;
    }
    st->worker_thread = h_th;
}

void report_turn_to_transcript(MainWindowState *st, const TurnResult &r) {
    switch (r.status) {
    case TurnStatus::Done:
        break;
    case TurnStatus::Cancelled:
        st->model.add_warning(L("Warning: cancelled.", "Uyar\xC4\xB1: iptal edildi."));
        break;
    case TurnStatus::MaxIterations:
        st->model.add_warning(
            L("Warning: maximum number of turns reached.",
              "Uyar\xC4\xB1: en \xC3\xA7ok tur say\xC4\xB1s\xC4\xB1na ula\xC5\x9F\xC4\xB1ld\xC4\xB1."));
        break;
    case TurnStatus::NetworkError:
        st->model.add_error(std::string(L("Error (network): ", "Hata (a\xC4\x9F): ")) +
                            sanitize_output(r.error));
        break;
    case TurnStatus::ProtocolError:
        st->model.add_error(std::string(L("Error (protocol): ", "Hata (protokol): ")) +
                            sanitize_output(r.error));
        break;
    }
    if (r.usage.present) {
        st->last_prompt_tokens = r.usage.prompt_tokens;
        st->model.add_notice(
            "[token: " + std::string(L("in ", "giri\xC5\x9F ")) +
            std::to_string(static_cast<long long>(r.usage.prompt_tokens)) +
            " \xC2\xB7 " + L("out ", "\xC3\xA7\xC4\xB1k\xC4\xB1\xC5\x9F ") +
            std::to_string(static_cast<long long>(r.usage.completion_tokens)) + "]");
    }
}

// r19-U02: klasör değişikliği TEK yerde. /cwd, "Değiştir…" ve sürükleme aynı
// yolu kullanır: reparse denetimi + chdir + transcript/kenar çubuğu temizliği.
bool change_cwd_and_rebuild(MainWindowState *st, const std::wstring &abs, std::string &err) {
    err.clear();
    if (st == nullptr || abs.empty()) {
        err = L("empty folder path", "boş klasör yolu");
        return false;
    }
    FsPathFlags flags;
    std::string ferr;
    if (!fs_check_reparse(abs, flags, ferr)) {
        err = std::string(L("folder reparse check failed: ", "klasör reparse denetimi başarısız: ")) +
              sanitize_output(ferr);
        return false;
    }
    if (flags.target_reparse || flags.ancestor_reparse) {
        err = L("reparse point (junction/symlink) rejected", "reparse noktası (junction/symlink) reddedildi");
        return false;
    }
    if (!SetCurrentDirectoryW(abs.c_str())) {
        err = std::string(L("could not switch folder (Win32 ", "klasöre geçilemedi (Win32 ")) +
              std::to_string(static_cast<unsigned long>(GetLastError())) + ")";
        return false;
    }
    std::string dir = current_dir_utf8();
    if (dir.empty())
        dir = fs_utf8_from_wide(abs);
    st->cwd_utf8 = dir;
    update_cwd_label(st);
    // on_new_session ile aynı temizlik: eski transcript/etkin oturum görünmez.
    st->turn_utf8_buf.clear();
    st->model.clear();
    st->sidebar.active_session_id.clear();
    st->session_title = new_chat_title();
    st->last_prompt_tokens = 0;
    update_window_title(st);
    rebuild_session(st);
    refresh_sessions_list(st);
    st->model.add_notice(std::string(L("! working folder: ", "! \xC3\xA7" "al\xC4\xB1\xC5\x9Fma klas\xC3\xB6r\xC3\xBC: ")) +
                         sanitize_output(st->cwd_utf8) + L(" (new session)", " (yeni oturum)"));
    st->transcript.sync_layout(true);
    update_status_bar(st);
    return true;
}

void on_browse_folder(MainWindowState *st) {
    if (st == nullptr || st->turn_running)
        return;
    std::wstring title =
        to_wide_ui(L("Select a working folder", "\xC3\x87" "al\xC4\xB1\xC5\x9Fma klas\xC3\xB6r\xC3\xBC se\xC3\xA7in"));
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = st->hwnd;
    bi.lpszTitle = title.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS;

    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (pidl == NULL)
        return;

    wchar_t path_buf[MAX_PATH];
    BOOL ok = SHGetPathFromIDListW(pidl, path_buf);
    CoTaskMemFree(pidl);
    if (!ok || path_buf[0] == L'\0')
        return;

    std::string cerr;
    if (!change_cwd_and_rebuild(st, std::wstring(path_buf), cerr)) {
        std::wstring msg = to_wide_ui(std::string(L("Folder could not be changed: ",
                                                     "Klasör değiştirilemedi: ")) +
                                      cerr);
        MessageBoxW(st->hwnd, msg.c_str(), L"Rasat Agent", MB_OK | MB_ICONERROR);
    }
}

void on_yolo_toggled(MainWindowState *st) {
    if (st == nullptr || st->turn_running)
        return;
    LRESULT checked = SendMessageW(st->h_chk_yolo, BM_GETCHECK, 0, 0);
    const bool next_yolo = (checked == BST_CHECKED);
    const bool became_yolo = (!st->yolo && next_yolo);
    st->yolo = next_yolo;
    if (st->session != nullptr)
        st->session->set_mode(st->yolo ? ApprovalMode::Yolo : ApprovalMode::Normal);
    if (became_yolo) {
        st->model.add_warning(yolo_warning_text());
        st->transcript.sync_layout(true);
    }
    update_status_bar(st);
}

// ------------------------------------------------------------ v0.1 slash komutlari

unsigned long slash_now_ms() { return static_cast<unsigned long>(GetTickCount()); }

MemoryTargetView gui_memory_view(const std::string &target) {
    MemoryTargetView v;
    // r19-K02: kilit altında anlık kopya (ham referans değil).
    const MemorySnapshot snap = memory_tool_snapshot(target);
    v.enabled = snap.enabled;
    v.limit_chars = snap.limit_chars;
    v.used_chars = snap.used_chars;
    v.entries = snap.entries;
    v.entry_count = snap.entry_count;
    return v;
}

SlashHooks make_slash_hooks(MainWindowState *st) {
    SlashHooks hooks;
    hooks.api_key = st->target.cfg.api_key;
    hooks.get_model = [st]() { return st->target.cfg.model; };
    hooks.set_model = [st](const std::string &m) {
        st->target.cfg.model = m;
        if (st->session != nullptr)
            st->session->set_model(m);
        if (st->h_cmb_model != NULL)
            SetWindowTextW(st->h_cmb_model, utf8_to_utf16(m).c_str());
        populate_effort_combo(st);
        update_status_bar(st);
    };
    hooks.get_cwd = [st]() { return st->cwd_utf8; };
    hooks.get_provider = [st]() { return st->target.cfg.provider; };
    hooks.set_provider = [st](const std::string &id, std::string &err) -> bool {
        if (st->preview_mode) {
            err = L("the provider cannot be changed in preview mode",
                    "\xC3\xB6nizleme modunda sa\xC4\x9Flay\xC4\xB1" "c\xC4\xB1 de\xC4\x9Fi\xC5\x9F" "tirilemez");
            return false;
        }
        Config next;
        if (!resolve_provider_selection(st->target.home, id, std::string(), next, err))
            return false;
        const ProviderInfo *p = find_provider(next.provider);
        if (p == 0) {
            err = L("unknown provider", "bilinmeyen sa\xC4\x9Flay\xC4\xB1" "c\xC4\xB1");
            return false;
        }
        if (p->auth != AuthStyle::None && next.api_key.empty()) {
            err = std::string(L("no API key: ", "API anahtar\xC4\xB1 yok: ")) + p->key_env;
            return false;
        }
        BaseUrl base;
        std::string berr;
        const bool plain_ok = (p->id == "lmstudio" || p->id == "ollama");
        if (!parse_base_url_for_provider(next.base_url, plain_ok, base, berr)) {
            err = std::string(L("invalid base_url: ", "ge\xC3\xA7" "ersiz base_url: ")) +
                  sanitize_output(berr);
            return false;
        }
        st->target.cfg = next;
        st->target.base = base;
        return true;
    };
    hooks.get_mode = [st]() {
        if (st->session != nullptr)
            return st->session->mode();
        return st->yolo ? ApprovalMode::Yolo : ApprovalMode::Normal;
    };
    hooks.set_mode = [st](ApprovalMode m) {
        st->yolo = (m == ApprovalMode::Yolo);
        if (st->session != nullptr)
            st->session->set_mode(m);
        SendMessageW(st->h_chk_yolo, BM_SETCHECK, st->yolo ? BST_CHECKED : BST_UNCHECKED, 0);
        update_status_bar(st);
    };
    hooks.memory = [](const std::string &target) { return gui_memory_view(target); };
    hooks.get_effort = [st]() {
        if (st->session != nullptr)
            return st->session->reasoning_effort();
        return st->target.cfg.reasoning_effort;
    };
    hooks.effort_options = [st]() {
        const ProviderInfo *p = find_provider(st->target.cfg.provider);
        if (p == 0)
            return std::vector<std::string>();
        return supported_efforts(*p, st->target.cfg.model);
    };
    hooks.set_effort = [st](const std::string &input, std::string &out, std::string &err) -> bool {
        const ProviderInfo *p = find_provider(st->target.cfg.provider);
        if (p == 0) {
            err = L("unknown provider", "bilinmeyen sağlayıcı");
            return false;
        }
        if (!normalize_effort(*p, st->target.cfg.model, input, out, err))
            return false;
        apply_reasoning_effort(st, out);
        return true;
    };
    hooks.ping = [st]() {
        if (st->preview_mode) {
            SlashPingResult pr;
            pr.ok = false;
            pr.ms = 0;
            pr.detail = L("network test is disabled in preview mode",
                          "\xC3\xB6nizleme modunda a\xC4\x9F testi kapal\xC4\xB1");
            return pr;
        }
        // r19-O05: /test UI iş parçacığını kilitlemez; arka plan iş parçacığında
        // çalışır ve sonuç ayrı bir bildirim satırı olarak gelir.
        SlashPingResult pr;
        pr.ok = false;
        if (st->active_ping_job != nullptr) {
            pr.detail = L("a connection test is already running", "bağlantı testi zaten çalışıyor");
            return pr;
        }
        PingJob *job = new (std::nothrow) PingJob();
        if (job == nullptr) {
            pr.detail = L("out of memory", "bellek yetersiz");
            return pr;
        }
        job->hwnd = st->hwnd;
        job->model = st->target.cfg.model;
        job->transport = make_https_provider_transport(st->target.cfg, st->target.ca_path);
        HANDLE th = CreateThread(NULL, 0, ping_thread_proc, job, 0, NULL);
        if (th == NULL) {
            delete job;
            pr.detail = L("the background thread could not be started",
                          "arka plan iş parçacığı başlatılamadı");
            return pr;
        }
        CloseHandle(th);
        st->active_ping_job = job;
        pr.detail = L("testing in the background\xE2\x80\xA6", "arka planda test ediliyor\xE2\x80\xA6");
        return pr;
    };
    // v0.1.1: /resume (/devam) — GUI oturum listesi + sürdürme. Tur sürerken slash
    // katmanı komutu nedenle reddeder; liste/sürdürme yalnız UI iş parçacığında
    // çağrılır, durum değişikliği resume_session_in_window içinde kalır.
    hooks.resume_block_reason = [st]() { return resume_block_reason(st->turn_running); };
    hooks.list_sessions = [st](std::vector<SlashSessionInfo> &out, std::string &err) -> bool {
        if (st->ui_thread_id != 0 && GetCurrentThreadId() != st->ui_thread_id) {
            err = L("the session list must be read on the UI thread",
                    "oturum listesi yaln\xC4\xB1z aray\xC3\xBCz i\xC5\x9F "
                    "par\xC3\xA7" "ac\xC4\xB1\xC4\x9F\xC4\xB1nda okunabilir");
            return false;
        }
        if (st->preview_mode) {
            out = slash_session_infos_from_summaries(st->sidebar.sessions);
            return true;
        }
        std::vector<SessionSummary> list;
        if (!list_sessions(st->target, 20, list, err))
            return false;
        out = slash_session_infos_from_summaries(list);
        return true;
    };
    hooks.resume_session = [st](const std::string &id, std::string &err) -> bool {
        return resume_session_in_window(st, id, std::string(), err);
    };
    return hooks;
}

void apply_reasoning_effort(MainWindowState *st, const std::string &effort) {
    if (st == nullptr)
        return;
    st->target.cfg.reasoning_effort = effort;
    if (st->session != nullptr)
        st->session->set_reasoning_effort(effort);
    st->prefs.effort = effort;
    if (effort_combo_selected(st) != effort)
        populate_effort_combo(st);
    persist_prefs(st);
    update_status_bar(st);
}

void handle_slash_command(MainWindowState *st, const std::string &line) {
    if (st == nullptr)
        return;
    const SlashResult r = execute_slash_command(line, make_slash_hooks(st));
    if (!r.handled)
        return;

    std::vector<std::string> extra;
    if (r.action == SlashAction::NewSession) {
        on_new_session(st);
    } else if (r.action == SlashAction::ChangeCwd) {
        std::string cerr;
        if (!change_cwd_and_rebuild(st, r.cwd_abs, cerr))
            extra.push_back("! " + sanitize_output(cerr));
    } else if (r.action == SlashAction::ChangeProvider) {
        if (st->preview_mode) {
            extra.push_back(L("! the provider cannot be changed in preview mode",
                              "! \xC3\xB6nizleme modunda sa\xC4\x9Flay\xC4\xB1" "c\xC4\xB1 "
                              "de\xC4\x9Fi\xC5\x9F" "tirilemez"));
        }
    }

    st->model.add_user_message(sanitize_output(trim(line)));
    std::string combined;
    for (size_t i = 0; i < r.lines.size(); ++i) {
        if (!combined.empty())
            combined += "\n";
        combined += r.lines[i];
    }
    for (size_t i = 0; i < extra.size(); ++i) {
        if (!combined.empty())
            combined += "\n";
        combined += extra[i];
    }
    if (!combined.empty())
        st->model.add_notice(combined);

    switch (r.action) {
    case SlashAction::StopTurn:
        if (st->turn_running)
            on_stop_clicked(st);
        else
            st->model.add_notice(L("no running turn", "\xC3\xA7" "al\xC4\xB1\xC5\x9F" "an tur yok"));
        break;
    case SlashAction::ToggleYolo:
        if (st->yolo)
            st->model.add_warning(yolo_warning_text());
        break;
    case SlashAction::ChangeProvider:
        if (!st->preview_mode) {
            populate_model_combo(st);
            populate_effort_combo(st);
            rebuild_session(st);
            st->model.add_notice(std::string(L("! provider: ", "! sa\xC4\x9Flay\xC4\xB1" "c\xC4\xB1: ")) +
                                 sanitize_output(st->target.cfg.provider) +
                                 L(" (new session)", " (yeni oturum)"));
        }
        break;
    case SlashAction::ResumeSession:
        break; // oturum değişimi hooks.resume_session içinde yapıldı
    case SlashAction::ExitChat:
        st->model.add_notice(
            L("exit is CLI-only (/exit); close the window instead",
              "\xC3\xA7\xC4\xB1k\xC4\xB1\xC5\x9F yaln\xC4\xB1z CLI'de "
              "(/\xC3\xA7\xC4\xB1k\xC4\xB1\xC5\x9F); pencereyi kapat\xC4\xB1n"));
        break;
    default:
        break;
    }
    st->transcript.sync_layout(true);
    update_status_bar(st);
}

void on_settings(MainWindowState *st) {
    if (st == nullptr || st->turn_running)
        return;
    if (!run_setup_dialog(st->hwnd, st->target))
        return;
    if (st->preview_mode) {
        // v1-i18n: onizlemede de secili dili aninda uygula (hedef .env yazildi).
        std::string lang_warning;
        detect_and_apply_language(st->target.home, std::string(), &lang_warning);
        refresh_static_texts(st);
        return;
    }
    Target next = resolve_target();
    {
        // v1-i18n: kaydedilen RASAT_LANG (.env) bu surecte de aninda uygulanir.
        std::string lang_warning;
        detect_and_apply_language(next.home, std::string(), &lang_warning);
        if (!lang_warning.empty())
            st->model.add_warning("! " + sanitize_output(lang_warning));
        refresh_static_texts(st);
    }
    if (!next.ok) {
        std::wstring werr = utf8_to_utf16(sanitize_output(next.err));
        MessageBoxW(st->hwnd, werr.c_str(), L"Rasat Agent", MB_OK | MB_ICONERROR);
        return;
    }
    st->target = next;
    populate_model_combo(st);
    populate_effort_combo(st);
    const bool was_yolo = st->yolo;
    st->yolo = (st->target.cfg.approval_mode == ApprovalMode::Yolo);
    SendMessageW(st->h_chk_yolo, BM_SETCHECK, st->yolo ? BST_CHECKED : BST_UNCHECKED, 0);
    rebuild_session(st);
    refresh_skills_cache(st);
    for (size_t i = 0; i < st->target.cfg.notes.size(); ++i) {
        if (!st->target.cfg.notes[i].empty())
            st->model.add_warning("! " + escape_for_display(st->target.cfg.notes[i]));
    }
    if (st->yolo && !was_yolo)
        st->model.add_warning(yolo_warning_text());
    st->transcript.sync_layout(true);
    update_status_bar(st);
}

void detach_conn_job(MainWindowState *st) {
    if (st == nullptr || st->active_conn_job == nullptr)
        return;
    ConnTestJob *job = st->active_conn_job;
    st->active_conn_job = nullptr;
    EnterCriticalSection(&job->cs);
    job->hwnd = NULL;
    LeaveCriticalSection(&job->cs);
    release_conn_job(job);
}

void detach_models_job(MainWindowState *st) {
    if (st == nullptr || st->active_models_job == nullptr)
        return;
    ModelsJob *job = st->active_models_job;
    st->active_models_job = nullptr;
    EnterCriticalSection(&job->cs);
    job->hwnd = NULL;
    LeaveCriticalSection(&job->cs);
    release_models_job(job);
}

void detach_ping_job(MainWindowState *st) {
    if (st == nullptr || st->active_ping_job == nullptr)
        return;
    PingJob *job = st->active_ping_job;
    st->active_ping_job = nullptr;
    EnterCriticalSection(&job->cs);
    job->hwnd = NULL;
    LeaveCriticalSection(&job->cs);
    release_ping_job(job);
}

void on_refresh_models(MainWindowState *st) {
    if (st == nullptr)
        return;
    if (st->preview_mode) {
        st->model.add_notice(
            L("The model list is not refreshed in preview mode.",
              "\xC3\x96nizleme modunda model listesi yenilenmez."));
        st->transcript.sync_layout(true);
        return;
    }
    if (st->active_models_job != nullptr)
        return;

    ModelsJob *job = new (std::nothrow) ModelsJob();
    if (job == nullptr)
        return;
    job->hwnd = st->hwnd;
    job->target = st->target;

    HANDLE th = CreateThread(NULL, 0, models_thread_proc, job, 0, NULL);
    if (th == NULL) {
        delete job;
        st->model.add_error(
            L("Error: the model-list refresh could not be started.",
              "Hata: model listesi yenileme ba\xC5\x9Flat\xC4\xB1lamad\xC4\xB1."));
        st->transcript.sync_layout(true);
        return;
    }
    CloseHandle(th);
    st->active_models_job = job;
    st->model.add_notice(L("Fetching the model list\xE2\x80\xA6",
                           "Model listesi al\xC4\xB1n\xC4\xB1yor\xE2\x80\xA6"));
    st->transcript.sync_layout(true);
}

void on_tools_test_connection(MainWindowState *st) {
    if (st == nullptr)
        return;
    if (st->preview_mode) {
        st->model.add_notice(
            L("The connection test is disabled in preview mode.",
              "\xC3\x96nizleme modunda ba\xC4\x9Flant\xC4\xB1 testi devre d\xC4\xB1\xC5\x9F\xC4\xB1."));
        st->transcript.sync_layout(true);
        return;
    }
    if (st->active_conn_job != nullptr)
        return;

    ConnTestJob *job = new (std::nothrow) ConnTestJob();
    if (job == nullptr)
        return;
    job->hwnd = st->hwnd;
    job->target = st->target;

    HANDLE th = CreateThread(NULL, 0, conn_test_thread_proc, job, 0, NULL);
    if (th == NULL) {
        delete job;
        st->model.add_error(
            L("Error: the connection test could not be started.",
              "Hata: ba\xC4\x9Flant\xC4\xB1 testi ba\xC5\x9Flat\xC4\xB1lamad\xC4\xB1."));
        st->transcript.sync_layout(true);
        return;
    }
    CloseHandle(th);
    st->active_conn_job = job;
    st->model.add_notice(L("Testing the connection\xE2\x80\xA6",
                           "Ba\xC4\x9Flant\xC4\xB1 test ediliyor\xE2\x80\xA6"));
    st->transcript.sync_layout(true);
}

void on_show_about(MainWindowState *st) {
    if (st == nullptr)
        return;
    std::string msg = std::string("Rasat Agent ") + app_version() +
                      L("\nA single-.exe local AI agent for Windows XP SP3+ and Windows 2000 SP4.\n"
                        "Hermes-compatible memory, skills and session log.",
                        "\nWindows XP SP3+ ve Windows 2000 SP4 i\xC3\xA7in tek .exe yerel AI ajan\xC4\xB1.\n"
                        "Hermes uyumlu haf\xC4\xB1za, beceriler ve oturum kayd\xC4\xB1.");
    std::wstring wmsg = utf8_to_utf16(msg);
    std::wstring wtitle = utf8_to_utf16(L("Rasat Agent \xE2\x80\x94 About",
                                          "Rasat Agent \xE2\x80\x94 Hakk\xC4\xB1nda"));
    MessageBoxW(st->hwnd, wmsg.c_str(), wtitle.c_str(), MB_OK | MB_ICONINFORMATION);
}

void on_edit_copy(MainWindowState *st) {
    if (st == nullptr)
        return;
    HWND focus = GetFocus();
    if (focus == st->h_composer) {
        SendMessageW(st->h_composer, WM_COPY, 0, 0);
        return;
    }
    st->transcript.copy_all_or_selected();
}

void handle_close(MainWindowState *st) {
    if (st == nullptr || st->closing_waiting)
        return;

    st->closing = true;
    detach_conn_job(st);
    detach_ping_job(st);

    if (st->turn_running && st->worker_thread != NULL) {
        st->closing_waiting = true;
        st->cancel_requested = true;
        InterlockedExchange(&g_cancel, 1);
        st->gate.close();
        EnableWindow(st->h_btn_send, FALSE);
        update_status_bar(st);

        bool saw_quit = false;
        WPARAM quit_wparam = 0;
        DWORD start = GetTickCount();
        for (;;) {
            MSG msg;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    saw_quit = true;
                    quit_wparam = msg.wParam;
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!st->turn_running || st->worker_thread == NULL)
                break;
            if (WaitForSingleObject(st->worker_thread, 0) == WAIT_OBJECT_0) {
                CloseHandle(st->worker_thread);
                st->worker_thread = NULL;
                st->turn_running = false;
                break;
            }
            DWORD elapsed = GetTickCount() - start;
            if (elapsed >= 5000) {
                st->worker_abandoned = true;
                break;
            }
            DWORD remain = 5000 - elapsed;
            DWORD wr = MsgWaitForMultipleObjects(1, &st->worker_thread, FALSE, remain, QS_ALLINPUT);
            if (wr == WAIT_OBJECT_0) {
                CloseHandle(st->worker_thread);
                st->worker_thread = NULL;
                st->turn_running = false;
                break;
            }
            if (wr == WAIT_FAILED) {
                st->worker_abandoned = true;
                break;
            }
        }
        st->closing_waiting = false;
        if (saw_quit)
            PostQuitMessage(static_cast<int>(quit_wparam));
        if (!st->worker_abandoned && st->worker_thread == NULL)
            rasat::drain_ui_messages(st->hwnd);
    } else {
        st->gate.close();
    }

    DestroyWindow(st->hwnd);
}

void build_menu_bar(HWND hwnd, MainWindowState *st) {
    HMENU bar = CreateMenu();
    HMENU m_file = CreatePopupMenu();
    HMENU m_edit = CreatePopupMenu();
    HMENU m_view = CreatePopupMenu();
    HMENU m_theme = CreatePopupMenu();
    HMENU m_tools = CreatePopupMenu();
    HMENU m_help = CreatePopupMenu();

    auto add = [](HMENU m, UINT flags, UINT_PTR id, const char *txt) {
        std::wstring w = utf8_to_utf16(std::string(txt));
        AppendMenuW(m, flags, id, w.c_str());
    };

    add(m_file, MF_STRING, IDM_FILE_NEW, L("New chat\tCtrl+N", "Yeni sohbet\tCtrl+N"));
    add(m_file, MF_STRING, IDM_FILE_ATTACH,
        L("Add file\xE2\x80\xA6\tCtrl+O", "Dosya ekle\xE2\x80\xA6\tCtrl+O"));
    AppendMenuW(m_file, MF_SEPARATOR, 0, NULL);
    add(m_file, MF_STRING, IDM_FILE_EXIT, L("Exit\tAlt+F4", "\xC3\x87\xC4\xB1k\xC4\xB1\xC5\x9F\tAlt+F4"));

    add(m_edit, MF_STRING, IDM_EDIT_COPY, L("Copy\tCtrl+C", "Kopyala\tCtrl+C"));

    add(m_theme, MF_STRING, IDM_VIEW_THEME_TEAL, "Teal");
    add(m_theme, MF_STRING, IDM_VIEW_THEME_GRAY, L("Classic gray", "Klasik gri"));
    add(m_view, MF_POPUP, reinterpret_cast<UINT_PTR>(m_theme), L("Theme", "Tema"));
    add(m_view, MF_STRING, IDM_VIEW_SIDEBAR, L("Sidebar", "Kenar \xC3\xA7ubu\xC4\x9Fu"));

    add(m_tools, MF_STRING, IDM_TOOLS_TEST,
        L("Test connection", "Ba\xC4\x9Flant\xC4\xB1y\xC4\xB1 test et"));
    add(m_tools, MF_STRING, IDM_TOOLS_SETTINGS, L("Settings\xE2\x80\xA6", "Ayarlar\xE2\x80\xA6"));

    add(m_help, MF_STRING, IDM_HELP_ABOUT, L("About", "Hakk\xC4\xB1nda"));

    add(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(m_file), L("&File", "&Dosya"));
    add(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(m_edit), L("&Edit", "D\xC3\xBC&zen"));
    add(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(m_view), L("&View", "&G\xC3\xB6r\xC3\xBCn\xC3\xBCm"));
    add(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(m_tools), L("&Tools", "&Ara\xC3\xA7lar"));
    add(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(m_help), L("&Help", "&Yard\xC4\xB1m"));

    SetMenu(hwnd, bar);
    st->h_menu = bar;
    st->h_menu_theme = m_theme;
    st->h_menu_view = m_view;
    sync_menu_checks(st);
}

bool create_controls(HWND hwnd, MainWindowState *st) {
    HINSTANCE hinst = GetModuleHandleW(NULL);

    HDC hdc = GetDC(NULL);
    int dpi_y = (hdc != NULL) ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
    if (hdc != NULL)
        ReleaseDC(NULL, hdc);

    st->theme.init(dpi_y, st->prefs.theme);
    build_menu_bar(hwnd, st);

    if (!st->sidebar.create(hwnd, hinst, st->theme))
        return false;
    st->sidebar.set_visible(st->prefs.sidebar_visible);

    if (!st->transcript.create(hwnd, hinst, IDC_TRANSCRIPT_VIEW, &st->model, &st->theme))
        return false;
    st->transcript.set_approval_callback([st](unsigned long gen, ApprovalAnswer ans) {
        resolve_approval(st, gen, ans);
    });

    auto make_ctrl = [hwnd, hinst, st](const wchar_t *cls, const std::string &txt, DWORD style,
                                       DWORD ex_style, int id) -> HWND {
        std::wstring wt = to_wide_ui(txt);
        HWND c = CreateWindowExW(ex_style, cls, wt.c_str(), style, 0, 0, 10, 10, hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst, NULL);
        if (c != NULL && st->theme.ui_font != NULL)
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(st->theme.ui_font), FALSE);
        return c;
    };

    const bool sunken = st->theme.colors.use_sunken_edge;
    DWORD comp_style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL |
                       ES_WANTRETURN | (sunken ? 0 : WS_BORDER);
    DWORD comp_ex = sunken ? WS_EX_CLIENTEDGE : 0;

    st->h_composer = make_ctrl(L"EDIT", "", comp_style, comp_ex, IDC_EDT_COMPOSER);
    st->h_btn_send = make_ctrl(L"BUTTON", L("Send", "G\xC3\xB6nder"),
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, IDC_BTN_SEND);

    st->h_lbl_model =
        make_ctrl(L"STATIC", "Model:", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0,
                  IDC_LBL_MODEL);
    st->h_cmb_model = make_ctrl(L"COMBOBOX", "",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN |
                                    CBS_AUTOHSCROLL,
                                0, IDC_CMB_MODEL);
    st->h_btn_refresh =
        make_ctrl(L"BUTTON", L("Refresh", "Yenile"),
                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, IDC_BTN_REFRESH);
    st->h_lbl_effort = make_ctrl(L"STATIC", L("Reasoning:", "D\xC3\xBC\xC5\x9F\xC3\xBCnme:"),
                                 WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0,
                                 IDC_LBL_EFFORT);
    st->h_cmb_effort = make_ctrl(L"COMBOBOX", "",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
                                     CBS_DROPDOWNLIST,
                                 0, IDC_CMB_EFFORT);
    st->h_btn_attach =
        make_ctrl(L"BUTTON", L("Add\xE2\x80\xA6", "Ekle\xE2\x80\xA6"),
                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, IDC_BTN_ATTACH);
    st->h_lst_suggest = make_ctrl(L"LISTBOX", "",
                                  WS_CHILD | WS_BORDER | WS_VSCROLL | LBS_NOTIFY |
                                      LBS_NOINTEGRALHEIGHT | LBS_HASSTRINGS | WS_CLIPSIBLINGS,
                                  0, IDC_LST_SUGGEST);
    st->h_chk_yolo =
        make_ctrl(L"BUTTON", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0,
                  IDC_CHK_YOLO);
    st->h_lbl_yolo = make_ctrl(L"STATIC", "YOLO",
                               WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_NOTIFY, 0,
                               IDC_LBL_YOLO);
    st->h_lbl_cwd = make_ctrl(L"STATIC", "",
                              WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, 0,
                              IDC_LBL_CWD);
    st->h_btn_browse = make_ctrl(L"BUTTON", L("Browse\xE2\x80\xA6", "De\xC4\x9Fi\xC5\x9Ftir\xE2\x80\xA6"),
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0,
                                 IDC_BTN_BROWSE);

    st->h_status = CreateWindowExW(0, STATUSCLASSNAMEW, NULL,
                                   WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STATUS)), hinst,
                                   NULL);
    if (st->h_status != NULL && st->theme.ui_font != NULL)
        SendMessageW(st->h_status, WM_SETFONT, reinterpret_cast<WPARAM>(st->theme.ui_font), FALSE);

    HWND req[] = {st->h_composer, st->h_btn_send, st->h_lbl_model, st->h_cmb_model,
                  st->h_btn_refresh, st->h_chk_yolo, st->h_lbl_yolo, st->h_lbl_cwd,
                  st->h_btn_browse, st->h_status, st->h_lbl_effort, st->h_cmb_effort,
                  st->h_btn_attach, st->h_lst_suggest};
    for (size_t i = 0; i < sizeof(req) / sizeof(req[0]); ++i) {
        if (req[i] == NULL)
            return false;
    }
    ShowWindow(st->h_lst_suggest, SW_HIDE);

    // Composer subclass (Enter=Gonder, Shift+Enter=yeni satir, bosken gri ipucu)
    SetWindowLongW(st->h_composer, GWL_USERDATA,
                   static_cast<LONG>(reinterpret_cast<LONG_PTR>(st)));
    st->composer_orig_proc = reinterpret_cast<WNDPROC>(static_cast<LONG_PTR>(
        SetWindowLongW(st->h_composer, GWL_WNDPROC,
                       static_cast<LONG>(reinterpret_cast<LONG_PTR>(composer_subclass_proc)))));

    populate_model_combo(st);
    st->suggest.set_entries(gui_suggestion_entries());
    populate_effort_combo(st);
    update_cwd_label(st);
    DragAcceptFiles(hwnd, TRUE);
    layout_controls(st);
    update_status_bar(st);
    return true;
}

LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    MainWindowState *st =
        reinterpret_cast<MainWindowState *>(static_cast<LONG_PTR>(GetWindowLongW(hwnd, GWL_USERDATA)));

    switch (msg) {
    case WM_NCCREATE: {
        CREATESTRUCTW *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
        st = static_cast<MainWindowState *>(cs->lpCreateParams);
        if (st != nullptr) {
            st->hwnd = hwnd;
            SetWindowLongW(hwnd, GWL_USERDATA, static_cast<LONG>(reinterpret_cast<LONG_PTR>(st)));
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    case WM_CREATE:
        if (st == nullptr || !create_controls(hwnd, st))
            return -1;
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = reinterpret_cast<MINMAXINFO *>(lParam);
        if (mmi != nullptr) {
            int min_w = kMinWinW;
            int min_h = kMinWinH;
            RECT wa_min;
            if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa_min, 0)) {
                const int waw = wa_min.right - wa_min.left;
                const int wah = wa_min.bottom - wa_min.top;
                if (waw > 0 && waw < min_w)
                    min_w = waw;
                if (wah > 0 && wah < min_h)
                    min_h = wah;
            }
            mmi->ptMinTrackSize.x = min_w;
            mmi->ptMinTrackSize.y = min_h;
        }
        return 0;
    }

    case WM_ERASEBKGND: {
        if (st != nullptr && st->theme.window_bg_brush != NULL) {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, st->theme.window_bg_brush);
            return 1;
        }
        break;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc != NULL && st != nullptr) {
            if (st->prefs.sidebar_visible)
                st->sidebar.paint_divider(hdc, st->theme);
            // Teal temada icerik kontrollerinin disina keskin 1 px siyah kenar ciz.
            if (!st->theme.colors.use_sunken_edge) {
                HBRUSH blk = CreateSolidBrush(st->theme.colors.content_border);
                if (blk != NULL) {
                    HWND framed[] = {st->prefs.sidebar_visible ? st->sidebar.h_lst_sessions : NULL,
                                     st->h_composer, st->h_cmb_model};
                    for (size_t i = 0; i < sizeof(framed) / sizeof(framed[0]); ++i) {
                        if (framed[i] == NULL || !IsWindowVisible(framed[i]))
                            continue;
                        RECT cr;
                        GetWindowRect(framed[i], &cr);
                        MapWindowPoints(NULL, hwnd, reinterpret_cast<LPPOINT>(&cr), 2);
                        InflateRect(&cr, 1, 1);
                        FrameRect(hdc, &cr, blk);
                    }
                    DeleteObject(blk);
                }
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC: {
        if (st != nullptr && st->theme.window_bg_brush != NULL) {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, st->theme.colors.label_text);
            return reinterpret_cast<LRESULT>(st->theme.window_bg_brush);
        }
        break;
    }

    case WM_CTLCOLORBTN: {
        if (st != nullptr && reinterpret_cast<HWND>(lParam) == st->h_chk_yolo &&
            st->theme.window_bg_brush != NULL) {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkColor(hdc, st->theme.colors.window_bg);
            SetTextColor(hdc, st->theme.colors.label_text);
            return reinterpret_cast<LRESULT>(st->theme.window_bg_brush);
        }
        break;
    }

    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        if (st != nullptr && st->theme.content_bg_brush != NULL) {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkColor(hdc, st->theme.colors.content_bg);
            SetTextColor(hdc, st->theme.colors.content_text);
            return reinterpret_cast<LRESULT>(st->theme.content_bg_brush);
        }
        break;
    }

    case WM_MEASUREITEM: {
        MEASUREITEMSTRUCT *mis = reinterpret_cast<MEASUREITEMSTRUCT *>(lParam);
        if (st != nullptr && mis != nullptr && mis->CtlID == IDC_SB_LST_SESSIONS) {
            st->sidebar.handle_measure_item(mis, st->theme);
            return TRUE;
        }
        break;
    }

    case WM_DRAWITEM: {
        DRAWITEMSTRUCT *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lParam);
        if (st != nullptr && dis != nullptr && dis->CtlID == IDC_SB_LST_SESSIONS) {
            st->sidebar.handle_draw_item(dis, st->theme);
            return TRUE;
        }
        break;
    }

    case WM_ACTIVATE: {
        LRESULT ar = DefWindowProcW(hwnd, msg, wParam, lParam);
        if (st != nullptr && LOWORD(wParam) != WA_INACTIVE) {
            if (st->model.has_pending_approval()) {
                st->transcript.focus_approval_reject();
            } else {
                // v0.1 r20-U4: pencere açılışında odak Model listesinde kalıyordu.
                // İlk etkinleşmede ya da odak pencerenin kendisinde/boşta kaldığında
                // odak composer'a verilir; kullanıcının seçtiği denetime dokunulmaz.
                const bool first = !st->activated_once;
                st->activated_once = true;
                HWND f = GetFocus();
                if (st->h_composer != NULL && IsWindowEnabled(st->h_composer) &&
                    (first || f == NULL || f == hwnd))
                    SetFocus(st->h_composer);
            }
        }
        return ar;
    }

    case WM_SIZE:
        layout_controls(st);
        return 0;

    case WM_TIMER: {
        if (st != nullptr && wParam == IDT_TURN_TICK && st->turn_running) {
            update_status_bar(st);
            st->transcript.invalidate_running_tools();
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if (st == nullptr)
            return 0;

        // Menu komutlari
        switch (id) {
        case IDM_FILE_NEW:
            on_new_session(st);
            return 0;
        case IDM_FILE_EXIT:
            handle_close(st);
            return 0;
        case IDM_FILE_ATTACH:
            on_attach_clicked(st);
            return 0;
        case IDM_EDIT_COPY:
            on_edit_copy(st);
            return 0;
        case IDM_VIEW_THEME_TEAL:
            apply_theme_to_window(st, UiTheme::Teal, true);
            return 0;
        case IDM_VIEW_THEME_GRAY:
            apply_theme_to_window(st, UiTheme::Gray, true);
            return 0;
        case IDM_VIEW_SIDEBAR:
            toggle_sidebar(st);
            return 0;
        case IDM_TOOLS_TEST:
            on_tools_test_connection(st);
            return 0;
        case IDM_TOOLS_SETTINGS:
            on_settings(st);
            return 0;
        case IDM_HELP_ABOUT:
            on_show_about(st);
            return 0;
        default:
            break;
        }

        // Kontrol bildirimleri
        if (id == IDC_EDT_COMPOSER && code == EN_CHANGE) {
            update_composer_height_if_needed(st);
            refresh_suggest(st);
            return 0;
        }
        if (id == IDC_LST_SUGGEST && code == LBN_SELCHANGE) {
            if (st->h_lst_suggest != NULL) {
                const LRESULT sel = SendMessageW(st->h_lst_suggest, LB_GETCURSEL, 0, 0);
                if (sel >= 0)
                    st->suggest.select(static_cast<size_t>(sel));
            }
            apply_suggestion(st);
            return 0;
        }
        if (id == IDC_CMB_EFFORT && code == CBN_SELCHANGE) {
            const std::string chosen = effort_combo_selected(st);
            apply_reasoning_effort(st, chosen);
            return 0;
        }
        if (id == IDC_SB_LST_SESSIONS && code == LBN_SELCHANGE) {
            on_session_selected(st);
            return 0;
        }
        if (id == IDC_CMB_MODEL && (code == CBN_SELCHANGE || code == CBN_KILLFOCUS)) {
            if (code == CBN_SELCHANGE) {
                LRESULT sel = SendMessageW(st->h_cmb_model, CB_GETCURSEL, 0, 0);
                if (sel != CB_ERR) {
                    LRESULT len = SendMessageW(st->h_cmb_model, CB_GETLBTEXTLEN,
                                               static_cast<WPARAM>(sel), 0);
                    if (len > 0 && len < 256) {
                        std::vector<wchar_t> buf(static_cast<size_t>(len) + 1, L'\0');
                        SendMessageW(st->h_cmb_model, CB_GETLBTEXT, static_cast<WPARAM>(sel),
                                     reinterpret_cast<LPARAM>(&buf[0]));
                        SetWindowTextW(st->h_cmb_model, &buf[0]);
                    }
                }
            }
            commit_model_from_combo(st);
            return 0;
        }
        if (id == IDC_LBL_YOLO && code == STN_CLICKED && !st->turn_running) {
            LRESULT cur = SendMessageW(st->h_chk_yolo, BM_GETCHECK, 0, 0);
            SendMessageW(st->h_chk_yolo, BM_SETCHECK,
                         (cur == BST_CHECKED) ? BST_UNCHECKED : BST_CHECKED, 0);
            on_yolo_toggled(st);
            return 0;
        }
        if (code == BN_CLICKED && id >= IDC_BTN_ATTACH_REMOVE_FIRST &&
            id <= IDC_ATTACH_REMOVE_LAST) {
            const size_t idx = static_cast<size_t>(id - IDC_BTN_ATTACH_REMOVE_FIRST);
            if (idx < st->attachments.size()) {
                st->attachments.erase(st->attachments.begin() + static_cast<ptrdiff_t>(idx));
                sync_attach_strip(st);
            }
            return 0;
        }
        if (code == BN_CLICKED) {
            switch (id) {
            case IDC_SB_BTN_NEW:
                on_new_session(st);
                return 0;
            case IDC_SB_BTN_SKILLS:
                if (st->turn_running)
                    return 0; // r19-K02: tur sırasında beceri görünümü açılmaz
                refresh_skills_cache(st);
                show_skills_dialog(hwnd, st->skills_cache, st->theme.dpi_y);
                return 0;
            case IDC_SB_BTN_MEMORY: {
                if (st->turn_running)
                    return 0; // r19-K02: tur sırasında hafıza görünümü açılmaz
                MemoryTargetView mem = gui_memory_view("memory");
                MemoryTargetView usr = gui_memory_view("user");
                show_memory_dialog(hwnd, mem, usr, st->theme.dpi_y);
                return 0;
            }
            case IDC_SB_BTN_SETTINGS:
                on_settings(st);
                return 0;
            case IDC_BTN_BROWSE:
                on_browse_folder(st);
                return 0;
            case IDC_BTN_REFRESH:
                on_refresh_models(st);
                return 0;
            case IDC_BTN_ATTACH:
                on_attach_clicked(st);
                return 0;
            case IDC_CHK_YOLO:
                on_yolo_toggled(st);
                return 0;
            case IDC_BTN_SEND:
                on_send_clicked(st);
                return 0;
            default:
                break;
            }
        }
        break;
    }

    case WM_APP_TEXT: {
        std::unique_ptr<UiTextPayload> p(reinterpret_cast<UiTextPayload *>(lParam));
        if (st == nullptr || !p || st->closing)
            return 0;
        std::string clean = st->turn_utf8_buf.feed(p->text);
        if (!clean.empty()) {
            st->model.append_assistant_stream(clean);
            st->transcript.sync_layout_streaming();
        }
        return 0;
    }

    case WM_APP_TOOL_START: {
        std::unique_ptr<UiToolStartPayload> p(reinterpret_cast<UiToolStartPayload *>(lParam));
        if (st == nullptr || !p || st->closing)
            return 0;
        flush_stream_text(st);
        st->model.add_tool_start(p->name, tool_summary(p->args_json), p->args_json,
                                 static_cast<unsigned long>(GetTickCount()));
        st->transcript.sync_layout(false);
        return 0;
    }

    case WM_APP_TOOL_END: {
        std::unique_ptr<UiToolEndPayload> p(reinterpret_cast<UiToolEndPayload *>(lParam));
        if (st == nullptr || !p || st->closing)
            return 0;
        std::string err;
        bool ok = tool_result_ok(p->result_json, err);
        st->model.finish_tool_call(p->name, p->result_json, ok, err,
                                   static_cast<unsigned long>(GetTickCount()));
        st->transcript.sync_layout(false);
        return 0;
    }

    case WM_APP_APPROVAL: {
        std::unique_ptr<UiApprovalPayload> p(reinterpret_cast<UiApprovalPayload *>(lParam));
        if (st == nullptr || !p || st->closing || st->cancel_requested ||
            InterlockedCompareExchange(&g_cancel, 0, 0) != 0) {
            if (st != nullptr && p)
                st->gate.answer_generation(p->generation, ApprovalAnswer::No);
            return 0;
        }
        flush_stream_text(st);
        const std::string esc_tool = escape_for_approval(p->tool);
        const std::string esc_sum = escape_for_approval(p->summary);
        const std::string esc_rsn =
            p->reason.empty() ? std::string() : escape_for_approval(p->reason);
        st->pending_approval_gen = p->generation;
        st->model.add_approval_card(p->generation, esc_tool, esc_sum, esc_rsn);
        st->transcript.sync_layout(true);
        st->transcript.focus_approval_reject();
        return 0;
    }

    case WM_APP_NOTICE: {
        std::unique_ptr<UiNoticePayload> p(reinterpret_cast<UiNoticePayload *>(lParam));
        if (st == nullptr || !p || st->closing)
            return 0;
        flush_stream_text(st);
        st->model.add_warning("! " + sanitize_output(p->text));
        st->transcript.sync_layout(false);
        return 0;
    }

    case WM_APP_TURN_DONE: {
        std::unique_ptr<UiTurnDonePayload> p(reinterpret_cast<UiTurnDonePayload *>(lParam));
        if (st == nullptr)
            return 0;
        KillTimer(hwnd, IDT_TURN_TICK);
        if (st->worker_thread != NULL) {
            WaitForSingleObject(st->worker_thread, INFINITE);
            CloseHandle(st->worker_thread);
            st->worker_thread = NULL;
        }
        st->turn_running = false;
        st->cancel_requested = false;
        if (st->model.has_pending_approval())
            resolve_approval(st, st->pending_approval_gen, ApprovalAnswer::No);

        if (!st->closing && p) {
            flush_stream_text(st);
            report_turn_to_transcript(st, p->result);
            set_turn_controls_enabled(st, true);
            st->transcript.sync_layout(false);
            refresh_sessions_list(st);
            update_status_bar(st);
            SetFocus(st->h_composer);
        }
        return 0;
    }

    case WM_APP_CONN_TEST_DONE: {
        ConnTestJob *job = reinterpret_cast<ConnTestJob *>(lParam);
        if (st != nullptr && job != nullptr && job == st->active_conn_job) {
            std::string summary;
            EnterCriticalSection(&job->cs);
            summary = job->summary;
            job->hwnd = NULL;
            LeaveCriticalSection(&job->cs);
            st->active_conn_job = nullptr;
            release_conn_job(job);
            st->model.add_notice(std::string(L("Connection test: ", "Ba\xC4\x9Flant\xC4\xB1 testi: ")) +
                                 summary);
            st->transcript.sync_layout(true);
        }
        return 0;
    }

    case WM_APP_MODELS_DONE: {
        ModelsJob *job = reinterpret_cast<ModelsJob *>(lParam);
        if (st != nullptr && job != nullptr && job == st->active_models_job) {
            std::vector<std::string> models;
            std::string source;
            std::string error;
            EnterCriticalSection(&job->cs);
            models = job->models;
            source = job->source;
            error = job->error;
            job->hwnd = NULL;
            LeaveCriticalSection(&job->cs);
            st->active_models_job = nullptr;
            release_models_job(job);

            if (!models.empty()) {
                SendMessageW(st->h_cmb_model, CB_RESETCONTENT, 0, 0);
                std::vector<std::string> unique;
                if (!st->target.cfg.model.empty())
                    unique.push_back(st->target.cfg.model);
                for (size_t i = 0; i < models.size(); ++i) {
                    if (!model_id_safe(models[i]))
                        continue;
                    bool dup = false;
                    for (size_t k = 0; k < unique.size(); ++k) {
                        if (unique[k] == models[i]) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup)
                        unique.push_back(models[i]);
                }
                for (size_t i = 0; i < unique.size(); ++i) {
                    std::wstring wm = utf8_to_utf16(unique[i]);
                    SendMessageW(st->h_cmb_model, CB_ADDSTRING, 0,
                                 reinterpret_cast<LPARAM>(wm.c_str()));
                }
                SetWindowTextW(st->h_cmb_model,
                               utf8_to_utf16(st->target.cfg.model).c_str());
                apply_model_combo_widths(st, unique);
                populate_effort_combo(st);
                st->model.add_notice(std::string(L("Model list: ", "Model listesi: ")) +
                                     std::to_string(static_cast<unsigned long long>(unique.size())) +
                                     L(" model(s) (", " model (") +
                                     ((current_lang() == Lang::En)
                                          ? (source == "onbellek" ? std::string("cache")
                                             : source == "canli" ? std::string("live")
                                             : source == "statik" ? std::string("static")
                                                                  : source)
                                          : source) +
                                     ")");
            } else {
                st->model.add_warning(std::string(L("! model list could not be fetched",
                                                    "! model listesi al\xC4\xB1namad\xC4\xB1")) +
                                      (error.empty() ? std::string() : ": " + error));
            }
            st->transcript.sync_layout(true);
        }
        return 0;
    }
    case WM_CLOSE:
        handle_close(st);
        return 0;

    case WM_DROPFILES:
        on_drop_files(st, reinterpret_cast<HDROP>(wParam));
        return 0;

    case WM_APP_PING_DONE: {
        PingJob *job = reinterpret_cast<PingJob *>(lParam);
        if (st != nullptr && job != nullptr && job == st->active_ping_job) {
            std::string detail;
            unsigned long ms = 0;
            bool ok = false;
            EnterCriticalSection(&job->cs);
            ok = job->ok;
            ms = job->ms;
            detail = job->detail;
            job->hwnd = NULL;
            LeaveCriticalSection(&job->cs);
            st->active_ping_job = nullptr;
            release_ping_job(job);
            st->model.add_notice(std::string(L("Connection test: ", "Ba\xC4\x9Flant\xC4\xB1 testi: ")) +
                                 (ok ? L("ok", "tamam") : L("failed", "ba\xC5\x9F" "ar\xC4\xB1s\xC4\xB1z")) + " \xC2\xB7 " +
                                 std::to_string(static_cast<unsigned long long>(ms)) + " ms \xC2\xB7 " +
                                 (detail.empty() ? std::string("-") : detail));
            st->transcript.sync_layout(true);
        }
        return 0;
    }

    case WM_DESTROY:
        if (st != nullptr) {
            KillTimer(hwnd, IDT_TURN_TICK);
            detach_conn_job(st);
            detach_models_job(st);
            detach_ping_job(st);
            st->theme.destroy();
            st->hwnd = NULL;
            st->closing = true;
            InterlockedExchange(&g_cancel, 1);
            st->gate.close();
        }
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void show_target_error(const std::string &err) {
    std::wstring w = utf8_to_utf16(sanitize_output(err));
    if (w.empty())
        w = utf8_to_utf16(L("Configuration error", "Yap\xC4\xB1land\xC4\xB1rma hatas\xC4\xB1"));
    MessageBoxW(NULL, w.c_str(), L"Rasat Agent", MB_OK | MB_ICONERROR);
}

} // namespace

int run_gui() { return run_gui_ex(false); }

int run_gui_ex(bool preview_mode) {
    Target target;
    std::string ui_home;

    if (preview_mode) {
        // --onizleme: anahtar gerektirmez, kurulum penceresi acmaz, aga cikmaz.
        // rasat-ui.ini icin de tek ev kurali gecerlidir: RASAT_HOME > exe yani.
        std::string ui_home_err;
        std::string ui_home_resolved;
        if (!fs_resolve_home(std::string(), ui_home_resolved, ui_home_err))
            ui_home_resolved = exe_dir();
        ui_home = ui_home_resolved;
        target.home = ui_home;
        target.cfg.provider = "opencode-go"; // yerlesim fiksturu (ag yok)
        target.cfg.model = "deepseek-v4.1-flash";
        target.cfg.base_url = "https://opencode.ai/zen/go/v1";
        target.ok = true;
    } else {
        target = resolve_target();
        if (!target.ok) {
            show_target_error(target.err);
            return 2;
        }
        if (target.cfg.api_key.empty()) {
            if (!run_setup_dialog(NULL, target))
                return 0;
            target = resolve_target();
            if (!target.ok) {
                show_target_error(target.err);
                return 2;
            }
            // v1-i18n: kurulumda secilen dil pencere acilmadan uygulanir
            // (kurulum penceresi de otomatik secilen dilde acilisti).
            detect_and_apply_language(target.home, std::string(), 0);
        }
        ui_home = target.home;
    }

    HRESULT hr_co = CoInitialize(NULL);
    InitCommonControls();

    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = main_wnd_proc;
    wc.hInstance = hinst;
    // v0.1.1: uygulama ikonu (src/rasat.rc 1 ICON). Kaynak yoksa standart ikon.
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(1));
    if (wc.hIcon == NULL)
        wc.hIcon = LoadIconW(NULL, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
    wc.hCursor = LoadCursorW(NULL, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = NULL; // WM_ERASEBKGND tema fircasiyla boyar
    wc.lpszClassName = kMainClassW;

    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (SUCCEEDED(hr_co))
            CoUninitialize();
        show_target_error(L("The window class could not be registered",
                            "Pencere s\xC4\xB1n\xC4\xB1" "f\xC4\xB1 kaydedilemedi"));
        return 1;
    }

    MainWindowState *st = new MainWindowState();
    st->ui_thread_id = GetCurrentThreadId();
    st->preview_mode = preview_mode;
    st->target = target;
    st->ui_home = ui_home;
    st->cwd_utf8 = current_dir_utf8();
    load_ui_prefs(st->ui_home, st->prefs);
    // v0.1: rasat-ui.ini'deki düşünme seviyesi oturum tercihi olarak uygulanır;
    // desteklenmiyorsa populate_effort_combo Varsayılan'a düşürür.
    if (!st->prefs.effort.empty())
        st->target.cfg.reasoning_effort = st->prefs.effort;

    RECT wa;
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        wa.left = 0;
        wa.top = 0;
        wa.right = GetSystemMetrics(SM_CXSCREEN);
        wa.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    const int wa_w = wa.right - wa.left;
    const int wa_h = wa.bottom - wa.top;
    const int win_w = (wa_w > 0 && wa_w < kDefWinW) ? wa_w : kDefWinW;
    const int win_h = (wa_h > 0 && wa_h < kDefWinH) ? wa_h : kDefWinH;
    const int win_x = wa.left + (wa_w > win_w ? (wa_w - win_w) / 2 : 0);
    const int win_y = wa.top + (wa_h > win_h ? (wa_h - win_h) / 2 : 0);

    std::wstring init_title = to_wide_ui(std::string("Rasat Agent 0.1 \xE2\x80\x94 ") +
                                         new_chat_title());
    HWND hwnd = CreateWindowExW(0, kMainClassW, init_title.c_str(),
                                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, win_x, win_y, win_w, win_h,
                                NULL, NULL, hinst, st);
    if (hwnd == NULL) {
        delete st;
        if (SUCCEEDED(hr_co))
            CoUninitialize();
        show_target_error(L("The main window could not be created", "Ana pencere olu\xC5\x9Fturulamad\xC4\xB1"));
        return 1;
    }

    if (preview_mode) {
        st->model.populate_preview();
        st->sidebar.populate_preview_sessions();
        st->session_title =
            L("GUI layout and theme test", "GUI yerle\xC5\x9F" "imi ve tema testi");
        refresh_skills_cache(st);
        update_window_title(st);
        st->transcript.sync_layout(true);
        update_status_bar(st);
    } else {
        if (st->target.cfg.approval_mode == ApprovalMode::Yolo) {
            st->yolo = true;
            SendMessageW(st->h_chk_yolo, BM_SETCHECK, BST_CHECKED, 0);
        }
        rebuild_session(st);
        refresh_sessions_list(st);
        refresh_skills_cache(st);
        for (size_t i = 0; i < st->target.cfg.notes.size(); ++i) {
            if (!st->target.cfg.notes[i].empty())
                st->model.add_warning("! " + escape_for_display(st->target.cfg.notes[i]));
        }
        if (st->yolo)
            st->model.add_warning(yolo_warning_text());
        update_window_title(st);
        st->transcript.sync_layout(true);
        update_status_bar(st);
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    // v0.1 r20-U4: açılış odağı composer'da (önizleme modunda da).
    SetFocus(st->h_composer);

    // v0.1 r20-U3: Ctrl+O = Dosya > Dosya ekle...
    ACCEL accel;
    ZeroMemory(&accel, sizeof(accel));
    accel.fVirt = FVIRTKEY | FCONTROL;
    accel.key = 'O';
    accel.cmd = IDM_FILE_ATTACH;
    HACCEL h_accel = CreateAcceleratorTableW(&accel, 1);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN) {
            if (msg.wParam == VK_ESCAPE && st->model.has_pending_approval() &&
                (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd))) {
                resolve_approval(st, st->model.pending_approval_gen(), ApprovalAnswer::No);
                continue;
            }
            if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 &&
                (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd))) {
                if (msg.wParam == 'N' && !st->turn_running) {
                    on_new_session(st);
                    continue;
                }
                if (msg.wParam == 'C' && msg.hwnd != st->h_composer &&
                    GetParent(msg.hwnd) != st->h_cmb_model) {
                    on_edit_copy(st);
                    continue;
                }
            }
            // Model combobox edit'inde Enter basilirsa modeli dogrula ve uygula
            if (msg.wParam == VK_RETURN && GetParent(msg.hwnd) == st->h_cmb_model) {
                commit_model_from_combo(st);
                SetFocus(st->h_composer);
                continue;
            }
        }
        if (msg.hwnd == st->h_composer && msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        // v0.1 r20-U2: Ctrl+Tab composer'da sekme karakteri yazar (IsDialogMessage
        // bunu odak gezinmesine çevirmemeli).
        if (msg.hwnd == st->h_composer && msg.message == WM_KEYDOWN && msg.wParam == VK_TAB &&
            (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        // v0.1 r20-U2: Tab/Shift+Tab görünür+etkin denetimler arasında sırayla dolaşır;
        // composer'da öneri listesi açıksa Tab öneriyi tamamlar.
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB &&
            (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd)) &&
            (GetKeyState(VK_CONTROL) & 0x8000) == 0 && !st->closing) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            bool handled = false;
            if (msg.hwnd == st->h_composer) {
                const ComposerSuggestKeyAction act =
                    composer_suggest_key(st->suggest, false, shift);
                if (act.consumed) {
                    apply_completion_text(st, act.text);
                    handled = true;
                }
            }
            if (!handled)
                focus_step_ui(st, shift ? -1 : 1);
            continue;
        }
        if (h_accel != NULL && TranslateAcceleratorW(hwnd, h_accel, &msg))
            continue;
        if (IsDialogMessageW(hwnd, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (h_accel != NULL)
        DestroyAcceleratorTable(h_accel);

    int exit_code = static_cast<int>(msg.wParam);
    if (!st->worker_abandoned && st->worker_thread != NULL) {
        st->closing = true;
        InterlockedExchange(&g_cancel, 1);
        st->gate.close();
        if (WaitForSingleObject(st->worker_thread, 5000) == WAIT_OBJECT_0) {
            CloseHandle(st->worker_thread);
            st->worker_thread = NULL;
        } else {
            st->worker_abandoned = true;
        }
    }
    if (!st->worker_abandoned)
        delete st;
    if (SUCCEEDED(hr_co))
        CoUninitialize();
    return exit_code;
}

} // namespace rasat
