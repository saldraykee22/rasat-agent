// Rasat Agent — Win32 Kurulum Penceresi (v0.0.3).
// Windows Klasik gorunum (comctl32 v6 manifest yok), Tahoma 8 pt, yalniz W API.
// XP SP3 / Win2000 SP4 uyumlu: CreateThread + CRITICAL_SECTION; fonksiyon ici
// onemsiz `static` yok; API anahtari asla gosterilmez veya hata metnine yazilmaz.
#include "gui/gui.h"

#include <new>
#include <string>
#include <utility>
#include <vector>

#include "core/config.h"
#include "core/i18n.h"
#include "core/provider.h"
#include "core/text.h"
#include "platform/winenv.h"

namespace rasat {

namespace {

const wchar_t *kSetupClassName = L"RasatSetupDialogClass";

// v1-i18n: pencere basligi secili dilde (ilk acilista otomatik secilen dil).
const char *window_title() {
    return L("Rasat Agent \xE2\x80\x94 Setup", "Rasat Agent \xE2\x80\x94 Kurulum");
}

const UINT WM_APP_TEST_DONE = WM_APP + 101;

enum ControlId {
    IDC_PROVIDER = 1001,
    IDC_BASE_URL = 1002,
    IDC_MODEL = 1003,
    IDC_API_KEY = 1004,
    IDC_KEY_NOTE = 1005,
    IDC_HOME_WARN = 1006,
    IDC_BTN_TEST = 1007,
    IDC_TEST_STATUS = 1008,
    IDC_LANG = 1009
    // Kaydet = IDOK, Vazgec = IDCANCEL
};

// Sinif kaydi bayragi (fonksiyon ici static yasagina uyum icin namespace duzeyi).
bool g_setup_class_registered = false;

// Durum/hata/ozet metinleri icin gevsek donusum: sunucu govdesinden gelen gecersiz
// UTF-8 bayti '?' olur, metin bos kalmaz (O-02). Siki wide_from_utf8 yalniz yollar
// icin kullanilir; bu dosyada yol donusumu yoktur.
std::wstring to_w(const char *utf8) {
    if (utf8 == 0)
        return std::wstring();
    return utf8_to_utf16(std::string(utf8));
}

std::wstring to_w(const std::string &utf8) { return utf8_to_utf16(utf8); }

void clear_secret(std::string &s) { secure_clear(s); }

void clear_secret_w(std::wstring &w) {
    volatile wchar_t *p = w.empty() ? 0 : &w[0];
    for (size_t i = 0; i < w.size(); ++i)
        p[i] = L'\0';
    w.clear();
}

std::string get_control_utf8(HWND ctrl) {
    int len = GetWindowTextLengthW(ctrl);
    if (len <= 0)
        return std::string();
    std::wstring buf((size_t)len + 1, L'\0');
    int got = GetWindowTextW(ctrl, &buf[0], len + 1);
    if (got <= 0) {
        clear_secret_w(buf);
        return std::string();
    }
    buf.resize((size_t)got);
    std::string out = utf8_from_wide(buf);
    clear_secret_w(buf);
    return out;
}

void set_control_utf8(HWND ctrl, const std::string &utf8) {
    std::wstring w = to_w(utf8);
    SetWindowTextW(ctrl, w.c_str());
}

// Arka plan baglanti testi icin referans sayimli paylasilan durum.
struct TestJob {
    CRITICAL_SECTION cs;
    HWND hwnd;
    LONG ref_count;
    Target target;
    std::string summary;

    TestJob() : hwnd(NULL), ref_count(2) { InitializeCriticalSection(&cs); }
    ~TestJob() {
        clear_secret(target.cfg.api_key);
        DeleteCriticalSection(&cs);
    }

private:
    TestJob(const TestJob &);
    TestJob &operator=(const TestJob &);
};

void release_test_job(TestJob *job) {
    if (job == NULL)
        return;
    if (InterlockedDecrement(&job->ref_count) == 0)
        delete job;
}

DWORD WINAPI test_thread_proc(LPVOID param) {
    TestJob *job = (TestJob *)param;
    if (job == NULL)
        return 0;

    ConnectionCheck res = check_connection(job->target, true);
    clear_secret(job->target.cfg.api_key);
    std::string summary = sanitize_output(res.summary);
    if (summary.empty())
        summary = L("Connection test result could not be obtained.",
                    "Ba\xC4\x9Flant\xC4\xB1 testi sonucu al\xC4\xB1namad\xC4\xB1.");

    EnterCriticalSection(&job->cs);
    job->summary = summary;
    HWND target_hwnd = job->hwnd;
    if (target_hwnd != NULL)
        PostMessageW(target_hwnd, WM_APP_TEST_DONE, 0, (LPARAM)job);
    LeaveCriticalSection(&job->cs);

    release_test_job(job);
    return 0;
}

struct SetupState {
    const Target *initial;
    bool home_missing;
    bool testing;
    bool saved;
    bool done;
    HFONT font;
    int dpi_y;

    HWND hwnd;
    HWND combo_lang;
    HWND combo_provider;
    HWND edit_url;
    HWND edit_model;
    HWND edit_key;
    HWND lbl_key_note;
    HWND lbl_home_warn;
    HWND btn_test;
    HWND lbl_status;
    HWND btn_save;
    HWND btn_cancel;

    std::string custom_url_backup;
    TestJob *active_job;

    SetupState(const Target *init)
        : initial(init),
          home_missing(init == 0 || init->home.empty()),
          testing(false),
          saved(false),
          done(false),
          font(NULL),
          dpi_y(96),
          hwnd(NULL),
          combo_lang(NULL),
          combo_provider(NULL),
          edit_url(NULL),
          edit_model(NULL),
          edit_key(NULL),
          lbl_key_note(NULL),
          lbl_home_warn(NULL),
          btn_test(NULL),
          lbl_status(NULL),
          btn_save(NULL),
          btn_cancel(NULL),
          active_job(NULL) {}

    int sc(int px) const { return MulDiv(px, dpi_y, 96); }
};

const ProviderInfo *selected_provider(SetupState *st) {
    LRESULT idx = SendMessageW(st->combo_provider, CB_GETCURSEL, 0, 0);
    if (idx < 0)
        return 0;
    const std::vector<ProviderInfo> &list = all_providers();
    if ((size_t)idx >= list.size())
        return 0;
    return &list[(size_t)idx];
}

void update_key_note(SetupState *st) {
    if (st->lbl_key_note == NULL)
        return;
    const ProviderInfo *p = selected_provider(st);
    std::string note;
    if (p != 0) {
        if (p->auth == AuthStyle::None)
            note = L("This provider does not require a key.",
                     "Bu sa\xC4\x9Flay\xC4\xB1" "c\xC4\xB1 anahtar istemez.");
        else
            note = std::string(L("Key variable: ", "Anahtar de\xC4\x9Fi\xC5\x9Fkeni: ")) + p->key_env;
        if (p->id == "opencode-go")
            note += L(" (the legacy OPENCODE_API_KEY also works)",
                      " (eski OPENCODE_API_KEY de \xC3\xA7" "al\xC4\xB1\xC5\x9F\xC4\xB1r)");
    }
    if (!st->initial->cfg.api_key.empty()) {
        if (!note.empty())
            note += "\r\n";
        note += L("A saved key exists; leave this field empty to keep it.",
                  "Kay\xC4\xB1tl\xC4\xB1 anahtar var; bo\xC5\x9F b\xC4\xB1rak\xC4\xB1rsan korunur.");
    }
    if (st->initial->cfg.key_source == "ortam") {
        if (!note.empty())
            note += "\r\n";
        note += L("The environment variable takes precedence over the .env key.",
                  "Ortam de\xC4\x9Fi\xC5\x9Fkeni .env'deki anahtar\xC4\xB1n \xC3\xB6n\xC3\xBCne ge\xC3\xA7" "er.");
    }
    set_control_utf8(st->lbl_key_note, note);
}

void apply_provider_selection(SetupState *st, bool user_triggered) {
    const ProviderInfo *p = selected_provider(st);
    if (p == 0)
        return;
    if (p->id == "custom") {
        SendMessageW(st->edit_url, EM_SETREADONLY, FALSE, 0);
        if (user_triggered)
            set_control_utf8(st->edit_url, st->custom_url_backup);
    } else {
        if (user_triggered)
            st->custom_url_backup = trim(get_control_utf8(st->edit_url));
        set_control_utf8(st->edit_url, p->base_url);
        SendMessageW(st->edit_url, EM_SETREADONLY, TRUE, 0);
    }
    if (user_triggered && !p->default_model.empty())
        set_control_utf8(st->edit_model, p->default_model);
    update_key_note(st);
    InvalidateRect(st->edit_url, NULL, TRUE);
}



void show_msg(HWND hwnd, const std::string &utf8, UINT flags) {
    std::wstring msg = to_w(sanitize_output(utf8));
    std::wstring title = to_w(window_title());
    MessageBoxW(hwnd, msg.c_str(), title.c_str(), flags);
}

void set_controls_testing(SetupState *st, bool busy) {
    st->testing = busy;
    BOOL en = busy ? FALSE : TRUE;
    EnableWindow(st->combo_lang, en);
    EnableWindow(st->combo_provider, en);
    EnableWindow(st->edit_url, en);
    EnableWindow(st->edit_model, en);
    EnableWindow(st->edit_key, en);
    EnableWindow(st->btn_test, en);
    EnableWindow(st->btn_save, (!busy && !st->home_missing) ? TRUE : FALSE);
}

void detach_active_job(SetupState *st) {
    if (st->active_job == NULL)
        return;
    TestJob *job = st->active_job;
    st->active_job = NULL;
    EnterCriticalSection(&job->cs);
    job->hwnd = NULL;
    LeaveCriticalSection(&job->cs);
    release_test_job(job);
}

void on_test_click(SetupState *st) {
    if (st->testing || st->active_job != NULL)
        return;

    std::string url = trim(get_control_utf8(st->edit_url));
    std::string model = trim(get_control_utf8(st->edit_model));
    std::string entered_key = get_control_utf8(st->edit_key);

    Target t;
    t.home = st->initial->home;
    t.ca_path = st->initial->ca_path;
    t.cfg.base_url = url;
    t.cfg.model = model;
    const ProviderInfo *prov = selected_provider(st);
    if (prov != 0) {
        t.cfg.provider = prov->id;
    }

    std::string base_err;
    const bool plain_ok = prov != 0 && (prov->id == "lmstudio" || prov->id == "ollama");
    if (!parse_base_url_for_provider(t.cfg.base_url, plain_ok, t.base, base_err)) {
        clear_secret(entered_key);
        set_control_utf8(
            st->lbl_status,
            sanitize_output(std::string(L("Invalid Base URL: ", "Ge\xC3\xA7" "ersiz Base URL: ")) +
                            base_err));
        return;
    }
    if (t.cfg.model.empty() || !header_value_safe(t.cfg.model)) {
        clear_secret(entered_key);
        set_control_utf8(
            st->lbl_status,
            L("The model name cannot be empty and must be whitespace-free ASCII.",
              "Model ad\xC4\xB1 bo\xC5\x9F olamaz ve yaln\xC4\xB1z bo\xC5\x9Fluksuz ASCII olmal\xC4\xB1."));
        return;
    }
    if (!entered_key.empty() && !header_value_safe(entered_key)) {
        clear_secret(entered_key);
        set_control_utf8(st->lbl_status,
                         L("The API key contains invalid characters.",
                           "API anahtar\xC4\xB1 ge\xC3\xA7" "ersiz karakter i\xC3\xA7" "eriyor."));
        return;
    }

    if (!entered_key.empty()) {
        t.cfg.api_key = entered_key;
        clear_secret(entered_key);
    } else {
        t.cfg.api_key = st->initial->cfg.api_key;
    }
    t.ok = true;

    TestJob *job = new (std::nothrow) TestJob();
    if (job == NULL) {
        clear_secret(t.cfg.api_key);
        set_control_utf8(st->lbl_status, L("Out of memory.", "Bellek yetersiz."));
        return;
    }
    job->hwnd = st->hwnd;
    job->target = t;
    clear_secret(t.cfg.api_key);

    HANDLE th = CreateThread(NULL, 0, test_thread_proc, job, 0, NULL);
    if (th == NULL) {
        delete job;
        set_control_utf8(st->lbl_status,
                         L("The test thread could not be started.",
                           "Test i\xC5\x9F par\xC3\xA7" "ac\xC4\xB1\xC4\x9F\xC4\xB1 ba\xC5\x9Flat\xC4\xB1lamad\xC4\xB1."));
        return;
    }
    CloseHandle(th);

    st->active_job = job;
    set_controls_testing(st, true);
    set_control_utf8(st->lbl_status, L("Testing\xE2\x80\xA6", "Test ediliyor\xE2\x80\xA6"));
}

void on_save_click(SetupState *st) {
    if (st->testing || st->home_missing)
        return;

    std::string url = trim(get_control_utf8(st->edit_url));
    std::string model = trim(get_control_utf8(st->edit_model));
    std::string entered_key = get_control_utf8(st->edit_key);

    const ProviderInfo *prov = selected_provider(st);
    if (prov == 0) {
        clear_secret(entered_key);
        show_msg(st->hwnd,
                 L("No provider selected.", "Sa\xC4\x9Flay\xC4\xB1" "c\xC4\xB1 se\xC3\xA7" "ilmedi."),
                 MB_OK | MB_ICONWARNING);
        return;
    }
    const bool plain_ok = (prov->id == "lmstudio" || prov->id == "ollama");

    BaseUrl parsed;
    std::string base_err;
    if (!parse_base_url_for_provider(url, plain_ok, parsed, base_err)) {
        clear_secret(entered_key);
        show_msg(st->hwnd,
                 std::string(L("Invalid Base URL: ", "Ge\xC3\xA7" "ersiz Base URL: ")) + base_err,
                 MB_OK | MB_ICONWARNING);
        SetFocus(st->edit_url);
        return;
    }
    if (model.empty() || !model_id_safe(model)) {
        clear_secret(entered_key);
        show_msg(st->hwnd,
                 L("The model name cannot be empty and may only contain A-Z a-z 0-9 . _ : / # - "
                   "characters.",
                   "Model ad\xC4\xB1 bo\xC5\x9F olamaz ve yaln\xC4\xB1z A-Z a-z 0-9 . _ : / # - "
                   "karakterleri i\xC3\xA7" "erebilir."),
                 MB_OK | MB_ICONWARNING);
        SetFocus(st->edit_model);
        return;
    }
    if (!entered_key.empty() && !header_value_safe(entered_key)) {
        clear_secret(entered_key);
        show_msg(st->hwnd,
                 L("The API key cannot contain whitespace, a line break or non-ASCII characters.",
                   "API anahtar\xC4\xB1 bo\xC5\x9Fluk, sat\xC4\xB1r sonu veya ASCII d\xC4\xB1\xC5\x9F\xC4\xB1 karakter i\xC3\xA7"
                   "eremez."),
                 MB_OK | MB_ICONWARNING);
        SetFocus(st->edit_key);
        return;
    }
    const bool same_provider = (st->initial->cfg.provider == prov->id);
    if (prov->auth != AuthStyle::None && entered_key.empty() &&
        (!same_provider || st->initial->cfg.api_key.empty())) {
        show_msg(st->hwnd,
                 L("An API key is required. No saved key exists for this provider; settings cannot "
                   "be saved without a key.",
                   "API anahtar\xC4\xB1 gerekli. Bu sa\xC4\x9Flay\xC4\xB1" "c\xC4\xB1 i\xC3\xA7in kay\xC4\xB1tl\xC4\xB1 "
                   "anahtar yok; anahtar girmeden kaydedilemez."),
                 MB_OK | MB_ICONWARNING);
        SetFocus(st->edit_key);
        return;
    }

    std::vector<std::pair<std::string, std::string> > values;
    // v1-i18n: secili dil mevcut atomik .env yazicisiyla RASAT_LANG olarak
    // ev klasorune yazilir (config.yaml'a DEGIL). Uygulama cagiranda aninda da
    // uygulanir (bkz. on_settings / run_gui_ex detect_and_apply_language).
    {
        const LRESULT lang_idx =
            (st->combo_lang != NULL) ? SendMessageW(st->combo_lang, CB_GETCURSEL, 0, 0) : 0;
        values.push_back(std::make_pair(std::string("RASAT_LANG"),
                                        std::string(lang_idx == 1 ? "tr" : "en")));
    }
    values.push_back(std::make_pair(std::string("RASAT_PROVIDER"), prov->id));
    values.push_back(std::make_pair(std::string("RASAT_MODEL"), model));
    // Base URL yalniz saglayici varsayilanindan farkliysa yazilir; eski deger
    // kalirsa saglayici degisimi RASAT_BASE_URL tarafindan golgelenirdi.
    values.push_back(std::make_pair(std::string("RASAT_BASE_URL"),
                                    url == prov->base_url ? std::string() : url));
    if (prov->auth != AuthStyle::None && !entered_key.empty())
        values.push_back(std::make_pair(prov->key_env, entered_key));

    std::string env_path = join_path(st->initial->home, ".env");
    std::string werr;
    bool ok = write_env_values(env_path, values, werr);

    clear_secret(entered_key);
    for (size_t i = 0; i < values.size(); ++i) {
        if (values[i].first != "RASAT_PROVIDER" && values[i].first != "RASAT_MODEL" &&
            values[i].first != "RASAT_BASE_URL" && values[i].first != "RASAT_LANG")
            clear_secret(values[i].second);
    }

    if (!ok) {
        show_msg(st->hwnd,
                 std::string(L("Settings could not be saved: ", "Ayarlar kaydedilemedi: ")) +
                     (werr.empty() ? std::string(L("unknown error", "bilinmeyen hata")) : werr),
                 MB_OK | MB_ICONERROR);
        return;
    }

    // Kayit basarili: secili dili bu surecte de hemen uygula (cagiran ana
    // pencere etiketlerini tazeler; en gec yeniden acilista zaten uygulanir).
    {
        const LRESULT lang_idx =
            (st->combo_lang != NULL) ? SendMessageW(st->combo_lang, CB_GETCURSEL, 0, 0) : 0;
        set_lang(lang_idx == 1 ? Lang::Tr : Lang::En);
    }

    st->saved = true;
    st->done = true;
    DestroyWindow(st->hwnd);
}

void create_children(SetupState *st) {
    HWND hwnd = st->hwnd;
    HINSTANCE hinst = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);

    const int pad = st->sc(14);
    const int lbl_w = st->sc(96);
    const int inp_x = pad + lbl_w + st->sc(8);
    const int client_w = st->sc(440);
    const int inp_w = client_w - inp_x - pad;
    const int row_h = st->sc(22);

    auto make_ctrl = [&](DWORD ex_style, const wchar_t *cls, const char *text_utf8, DWORD style,
                         int x, int y, int w, int h, int id) -> HWND {
        std::wstring wt = to_w(text_utf8);
        HWND c = CreateWindowExW(ex_style, cls, wt.c_str(), style | WS_CHILD | WS_VISIBLE, x, y, w,
                                 h, hwnd, (HMENU)(INT_PTR)id, hinst, NULL);
        if (c != NULL && st->font != NULL)
            SendMessageW(c, WM_SETFONT, (WPARAM)st->font, FALSE);
        return c;
    };

    // 0. v1-i18n: Arayuz dili (English / Turkce; degerler her dilde ayni gorunur).
    // Secim on save'de RASAT_LANG olarak .env'e yazilir (bkz. on_save_click).
    make_ctrl(0, L"STATIC", L("Language:", "Dil:"), SS_LEFT | SS_NOPREFIX, pad, st->sc(17), lbl_w,
              st->sc(18), 0);
    st->combo_lang = make_ctrl(0, L"COMBOBOX", "",
                               CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, inp_x, st->sc(14), inp_w,
                               st->sc(80), IDC_LANG);
    if (st->combo_lang != NULL) {
        std::wstring w_en = to_w("English");
        std::wstring w_tr = to_w("T\xC3\xBC" "rk\xC3\xA7" "e");
        SendMessageW(st->combo_lang, CB_ADDSTRING, 0, (LPARAM)w_en.c_str());
        SendMessageW(st->combo_lang, CB_ADDSTRING, 0, (LPARAM)w_tr.c_str());
        SendMessageW(st->combo_lang, CB_SETCURSEL,
                     (WPARAM)(current_lang() == Lang::Tr ? 1 : 0), 0);
    }

    // 1. Saglayici
    make_ctrl(0, L"STATIC", L("Provider:", "Sa\xC4\x9Flay\xC4\xB1" "c\xC4\xB1:"),
              SS_LEFT | SS_NOPREFIX, pad, st->sc(47), lbl_w, st->sc(18), 0);
    st->combo_provider =
        make_ctrl(0, L"COMBOBOX", "",
                  CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, inp_x, st->sc(44), inp_w,
                  st->sc(140), IDC_PROVIDER);
    {
        const std::vector<ProviderInfo> &list = all_providers();
        for (size_t i = 0; i < list.size(); ++i) {
            std::string label = list[i].display + " (" + list[i].id + ")";
            std::wstring w = to_w(label);
            SendMessageW(st->combo_provider, CB_ADDSTRING, 0, (LPARAM)w.c_str());
        }
    }

    // 2. Base URL
    make_ctrl(0, L"STATIC", "Base URL:", SS_LEFT | SS_NOPREFIX, pad, st->sc(77), lbl_w, st->sc(18),
              0);
    st->edit_url = make_ctrl(WS_EX_CLIENTEDGE, L"EDIT", "",
                             ES_AUTOHSCROLL | WS_TABSTOP, inp_x, st->sc(74), inp_w, row_h,
                             IDC_BASE_URL);
    SendMessageW(st->edit_url, EM_LIMITTEXT, 2048, 0);

    // 3. Model
    make_ctrl(0, L"STATIC", "Model:", SS_LEFT | SS_NOPREFIX, pad, st->sc(107), lbl_w, st->sc(18), 0);
    std::string init_model = st->initial->cfg.model;
    if (init_model.empty()) {
        const ProviderInfo *p0 = find_provider(st->initial->cfg.provider);
        init_model = (p0 != 0) ? p0->default_model : std::string("deepseek-v4.1-flash");
    }
    st->edit_model = make_ctrl(WS_EX_CLIENTEDGE, L"EDIT", init_model.c_str(),
                               ES_AUTOHSCROLL | WS_TABSTOP, inp_x, st->sc(104), inp_w, row_h,
                               IDC_MODEL);
    SendMessageW(st->edit_model, EM_LIMITTEXT, 256, 0);

    // 4. API anahtari (ES_PASSWORD; mevcut anahtar ASLA konmaz)
    make_ctrl(0, L"STATIC", L("API key:", "API anahtar\xC4\xB1:"), SS_LEFT | SS_NOPREFIX, pad,
              st->sc(137), lbl_w, st->sc(18), 0);
    st->edit_key = make_ctrl(WS_EX_CLIENTEDGE, L"EDIT", "",
                             ES_PASSWORD | ES_AUTOHSCROLL | WS_TABSTOP, inp_x, st->sc(134), inp_w,
                             row_h, IDC_API_KEY);
    SendMessageW(st->edit_key, EM_LIMITTEXT, 1024, 0);

    // 5. Anahtar notlari (secili saglayicinin anahtar degiskeni + kayitli anahtar)
    st->lbl_key_note = make_ctrl(0, L"STATIC", "", SS_LEFT | SS_NOPREFIX, inp_x,
                                 st->sc(162), inp_w, st->sc(44), IDC_KEY_NOTE);
    update_key_note(st);

    // 6. Exe klasoru yoksa uyari
    std::string home_warn;
    if (st->home_missing) {
        home_warn = L("Saving is disabled: the exe folder could not be determined, so .env cannot "
                      "be written.",
                      "Kaydetme devre d\xC4\xB1\xC5\x9F\xC4\xB1: exe klas\xC3\xB6r\xC3\xBC belirlenemedi\xC4\x9Fi i\xC3\xA7in .env yaz\xC4\xB1lamaz.");
        if (!st->initial->err.empty())
            home_warn += " (" + sanitize_output(st->initial->err) + ")";
    }
    st->lbl_home_warn = make_ctrl(0, L"STATIC", home_warn.c_str(), SS_LEFT | SS_NOPREFIX, pad,
                                  st->sc(210), client_w - 2 * pad, st->sc(28), IDC_HOME_WARN);

    // Ayirici 1
    make_ctrl(0, L"STATIC", "", SS_ETCHEDHORZ, pad, st->sc(242), client_w - 2 * pad, st->sc(2), 0);

    // 7. Baglantiyi Test Et + sonuc alani
    st->btn_test = make_ctrl(0, L"BUTTON", L("Test connection", "Ba\xC4\x9Flant\xC4\xB1y\xC4\xB1 Test Et"),
                             BS_PUSHBUTTON | WS_TABSTOP, pad, st->sc(254), st->sc(132), st->sc(25),
                             IDC_BTN_TEST);
    st->lbl_status = make_ctrl(0, L"STATIC", "", SS_LEFT | SS_NOPREFIX, pad + st->sc(142),
                               st->sc(254), client_w - 2 * pad - st->sc(142), st->sc(46),
                               IDC_TEST_STATUS);

    // O-01: exe klasoru ag paylasimindaysa (UNC) .env yazilamaz; kaydetmeden once
    // durum etiketinde acikca soyle (write_env_values da ayni metinle reddeder).
    if (!st->home_missing) {
        std::string unc_msg;
        if (env_path_is_unc(join_path(st->initial->home, ".env"), unc_msg))
            set_control_utf8(st->lbl_status, unc_msg);
    }

    // Ayirici 2
    make_ctrl(0, L"STATIC", "", SS_ETCHEDHORZ, pad, st->sc(308), client_w - 2 * pad, st->sc(2), 0);

    // 8. Kaydet / Vazgec
    const int btn_w = st->sc(86);
    const int btn_h = st->sc(25);
    const int btn_y = st->sc(320);
    const int cancel_x = client_w - pad - btn_w;
    const int save_x = cancel_x - st->sc(8) - btn_w;

    st->btn_save = make_ctrl(0, L"BUTTON", L("Save", "Kaydet"), BS_DEFPUSHBUTTON | WS_TABSTOP,
                             save_x, btn_y, btn_w, btn_h, IDOK);
    st->btn_cancel = make_ctrl(0, L"BUTTON", L("Cancel", "Vazge\xC3\xA7"), BS_PUSHBUTTON | WS_TABSTOP,
                               cancel_x, btn_y, btn_w, btn_h, IDCANCEL);

    if (st->home_missing)
        EnableWindow(st->btn_save, FALSE);

    // Baslangic saglayici + URL durumu (kayitli saglayici; taninmazsa opencode-go)
    {
        const std::vector<ProviderInfo> &list = all_providers();
        size_t selected = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].id == st->initial->cfg.provider) {
                selected = i;
                break;
            }
        }
        const ProviderInfo *p = (selected < list.size()) ? &list[selected] : 0;
        if (p != 0 && !p->base_url.empty() &&
            trim(st->initial->cfg.base_url) != trim(p->base_url)) {
            st->custom_url_backup = trim(st->initial->cfg.base_url);
        }
        SendMessageW(st->combo_provider, CB_SETCURSEL, (WPARAM)selected, 0);
        if (p != 0)
            set_control_utf8(st->edit_url, trim(st->initial->cfg.base_url));
        apply_provider_selection(st, false);
        if (p != 0)
            set_control_utf8(st->edit_url, trim(st->initial->cfg.base_url));
    }
}

LRESULT CALLBACK setup_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    SetupState *st = (SetupState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lparam;
        st = (SetupState *)cs->lpCreateParams;
        if (st != NULL) {
            st->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    if (st == NULL)
        return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
    case WM_CREATE:
        create_children(st);
        return 0;

    case DM_GETDEFID:
        if (!st->home_missing && !st->testing)
            return MAKELRESULT(IDOK, DC_HASDEFID);
        return 0;

    case WM_CTLCOLORSTATIC: {
        // Salt okunur EDIT (edit_url) kendi klasik gri gorunumunu korusun;
        // STATIC etiketler standart dialog arka plani kullanir.
        HWND ctrl = (HWND)lparam;
        if (ctrl == st->edit_url)
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        SetBkMode((HDC)wparam, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    }

    case WM_COMMAND: {
        int id = LOWORD(wparam);
        int code = HIWORD(wparam);
        if (id == IDC_PROVIDER && code == CBN_SELCHANGE) {
            apply_provider_selection(st, true);
            return 0;
        }
        if (id == IDC_BTN_TEST && code == BN_CLICKED) {
            on_test_click(st);
            return 0;
        }
        if (id == IDOK) {
            on_save_click(st);
            return 0;
        }
        if (id == IDCANCEL) {
            if (st->combo_provider != NULL &&
                SendMessageW(st->combo_provider, CB_GETDROPPEDSTATE, 0, 0) != FALSE) {
                SendMessageW(st->combo_provider, CB_SHOWDROPDOWN, FALSE, 0);
                return 0;
            }
            st->saved = false;
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    }

    case WM_APP_TEST_DONE: {
        TestJob *job = (TestJob *)lparam;
        if (job != NULL && job == st->active_job) {
            std::string summary;
            EnterCriticalSection(&job->cs);
            summary = job->summary;
            job->hwnd = NULL;
            LeaveCriticalSection(&job->cs);
            st->active_job = NULL;
            release_test_job(job);
            set_controls_testing(st, false);
            set_control_utf8(st->lbl_status, summary);
        }
        return 0;
    }

    case WM_CLOSE:
        st->saved = false;
        st->done = true;
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        detach_active_job(st);
        if (st->edit_key != NULL)
            SetWindowTextW(st->edit_key, L"");
        st->done = true;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

bool ensure_setup_class(HINSTANCE hinst) {
    if (g_setup_class_registered)
        return true;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = setup_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)); // IDC_ARROW
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kSetupClassName;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    g_setup_class_registered = true;
    return true;
}

void compute_window_pos(HWND parent, int win_w, int win_h, int &x_out, int &y_out) {
    RECT work;
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }

    RECT ref = work;
    if (parent != NULL && IsWindow(parent)) {
        RECT pr;
        if (GetWindowRect(parent, &pr))
            ref = pr;
    }
    int x = ref.left + ((ref.right - ref.left) - win_w) / 2;
    int y = ref.top + ((ref.bottom - ref.top) - win_h) / 2;
    if (x + win_w > work.right)
        x = work.right - win_w;
    if (y + win_h > work.bottom)
        y = work.bottom - win_h;
    if (x < work.left)
        x = work.left;
    if (y < work.top)
        y = work.top;
    x_out = x;
    y_out = y;
}

} // namespace

bool run_setup_dialog(HWND parent, const Target &initial) {
    HINSTANCE hinst = GetModuleHandleW(NULL);
    if (!ensure_setup_class(hinst))
        return false;

    SetupState state(&initial);

    HDC hdc = GetDC(NULL);
    if (hdc != NULL) {
        int dy = GetDeviceCaps(hdc, LOGPIXELSY);
        if (dy > 0)
            state.dpi_y = dy;
        ReleaseDC(NULL, hdc);
    }

    state.font = CreateFontW(-MulDiv(8, state.dpi_y, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_DLGFRAME;
    const DWORD ex_style = WS_EX_DLGMODALFRAME;

    RECT rc;
    rc.left = 0;
    rc.top = 0;
    rc.right = state.sc(440);
    rc.bottom = state.sc(360); // v1-i18n: dil satiri (+30)
    AdjustWindowRectEx(&rc, style, FALSE, ex_style);
    const int win_w = rc.right - rc.left;
    const int win_h = rc.bottom - rc.top;

    int x = 0;
    int y = 0;
    compute_window_pos(parent, win_w, win_h, x, y);

    bool parent_was_enabled = false;
    if (parent != NULL && IsWindow(parent)) {
        parent_was_enabled = (IsWindowEnabled(parent) != FALSE);
        if (parent_was_enabled)
            EnableWindow(parent, FALSE);
    }

    std::wstring title = to_w(window_title());
    HWND hwnd = CreateWindowExW(ex_style, kSetupClassName, title.c_str(), style, x, y, win_w, win_h,
                                parent, NULL, hinst, &state);
    if (hwnd == NULL) {
        if (parent != NULL && IsWindow(parent) && parent_was_enabled)
            EnableWindow(parent, TRUE);
        if (state.font != NULL)
            DeleteObject(state.font);
        return false;
    }

    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);

    if (initial.cfg.api_key.empty() && state.edit_key != NULL)
        SetFocus(state.edit_key);
    else if (!state.home_missing && state.btn_save != NULL)
        SetFocus(state.btn_save);
    else if (state.btn_cancel != NULL)
        SetFocus(state.btn_cancel);

    MSG msg;
    while (!state.done) {
        BOOL r = GetMessageW(&msg, NULL, 0, 0);
        if (r <= 0) {
            if (IsWindow(hwnd))
                DestroyWindow(hwnd);
            if (r == 0)
                PostQuitMessage((int)msg.wParam);
            break;
        }
        if (IsWindow(hwnd) && (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd))) {
            if (IsDialogMessageW(hwnd, &msg))
                continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (parent != NULL && IsWindow(parent) && parent_was_enabled) {
        EnableWindow(parent, TRUE);
        SetForegroundWindow(parent);
    }

    if (state.font != NULL)
        DeleteObject(state.font);

    return state.saved;
}

} // namespace rasat
