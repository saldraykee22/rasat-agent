// Rasat Agent — sol kenar cubugu (owner-draw oturum listesi + gezinti) ve
// salt-okuma Beceriler / Hafiza iletisim kutulari (v0.1).
#include "gui/sidebar.h"

#include <cstdio>

#include "cJSON.h"
#include "core/i18n.h"
#include "core/text.h"
#include "gui/ui_bridge.h"
#include "tools/skills_tools.h"

namespace rasat {
namespace {

const wchar_t kInfoDialogClassW[] = L"RasatReadOnlyInfoDlg";
bool g_info_dialog_registered = false;

enum {
    IDC_INFO_EDIT = 4101,
    IDC_INFO_CLOSE = 4102,
};

struct InfoDialogState {
    HWND hwnd;
    HWND edit;
    HWND btn_close;
    HFONT font;
    int dpi_y;
    bool done;
    std::wstring body_w;

    InfoDialogState()
        : hwnd(NULL), edit(NULL), btn_close(NULL), font(NULL), dpi_y(96), done(false) {}
    int sc(int px) const { return MulDiv(px, dpi_y, 96); }
};

LRESULT CALLBACK info_dlg_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    InfoDialogState *st =
        reinterpret_cast<InfoDialogState *>(static_cast<LONG_PTR>(GetWindowLongW(hwnd, GWL_USERDATA)));
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
        st = static_cast<InfoDialogState *>(cs->lpCreateParams);
        if (st != nullptr) {
            st->hwnd = hwnd;
            SetWindowLongW(hwnd, GWL_USERDATA, static_cast<LONG>(reinterpret_cast<LONG_PTR>(st)));
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (st == nullptr)
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_CREATE: {
        HINSTANCE hinst = GetModuleHandleW(NULL);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        int pad = st->sc(10);
        int btn_w = st->sc(82);
        int btn_h = st->sc(24);

        st->edit = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", st->body_w.c_str(),
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_READONLY |
                ES_AUTOVSCROLL,
            pad, pad, cw - 2 * pad, ch - 3 * pad - btn_h, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_INFO_EDIT)), hinst, NULL);
        std::wstring w_close = utf8_to_utf16(L("Close", "Kapat"));
        st->btn_close = CreateWindowExW(
            0, L"BUTTON", w_close.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            cw - pad - btn_w, ch - pad - btn_h, btn_w, btn_h, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_INFO_CLOSE)), hinst, NULL);
        if (st->font != NULL) {
            if (st->edit != NULL)
                SendMessageW(st->edit, WM_SETFONT, reinterpret_cast<WPARAM>(st->font), FALSE);
            if (st->btn_close != NULL)
                SendMessageW(st->btn_close, WM_SETFONT, reinterpret_cast<WPARAM>(st->font), FALSE);
        }
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_INFO_CLOSE || id == IDOK || id == IDCANCEL) {
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        st->done = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        st->done = true;
        SetWindowLongW(hwnd, GWL_USERDATA, 0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void run_readonly_info_dialog(HWND parent, const std::string &title_utf8,
                              const std::string &body_utf8, int dpi_y) {
    HINSTANCE hinst = GetModuleHandleW(NULL);
    if (!g_info_dialog_registered) {
        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = info_dlg_proc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(NULL, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = kInfoDialogClassW;
        if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return;
        g_info_dialog_registered = true;
    }

    InfoDialogState st;
    st.dpi_y = (dpi_y > 0) ? dpi_y : 96;
    st.body_w = utf8_to_utf16(normalize_crlf(sanitize_output(body_utf8)));
    st.font = CreateFontW(-MulDiv(8, st.dpi_y, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_DLGFRAME;
    const DWORD ex_style = WS_EX_DLGMODALFRAME;
    RECT rc = {0, 0, st.sc(480), st.sc(340)};
    AdjustWindowRectEx(&rc, style, FALSE, ex_style);
    const int win_w = rc.right - rc.left;
    const int win_h = rc.bottom - rc.top;

    RECT work;
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    RECT ref = work;
    if (parent != NULL && IsWindow(parent))
        GetWindowRect(parent, &ref);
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

    bool parent_was_enabled = false;
    if (parent != NULL && IsWindow(parent)) {
        parent_was_enabled = (IsWindowEnabled(parent) != FALSE);
        if (parent_was_enabled)
            EnableWindow(parent, FALSE);
    }

    std::wstring wtitle = utf8_to_utf16(title_utf8);
    HWND hwnd = CreateWindowExW(ex_style, kInfoDialogClassW, wtitle.c_str(), style, x, y, win_w,
                                win_h, parent, NULL, hinst, &st);
    if (hwnd != NULL) {
        ShowWindow(hwnd, SW_SHOWNORMAL);
        UpdateWindow(hwnd);
        if (st.btn_close != NULL)
            SetFocus(st.btn_close);

        MSG msg;
        while (!st.done) {
            BOOL r = GetMessageW(&msg, NULL, 0, 0);
            if (r <= 0) {
                if (IsWindow(hwnd))
                    DestroyWindow(hwnd);
                if (r == 0)
                    PostQuitMessage(static_cast<int>(msg.wParam));
                break;
            }
            if (IsWindow(hwnd) && (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd))) {
                if (IsDialogMessageW(hwnd, &msg))
                    continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (parent != NULL && IsWindow(parent) && parent_was_enabled) {
        EnableWindow(parent, TRUE);
        SetForegroundWindow(parent);
    }
    if (st.font != NULL)
        DeleteObject(st.font);
}

std::string json_str_field(const cJSON *obj, const char *key) {
    if (obj == nullptr || !cJSON_IsObject(obj))
        return std::string();
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(it) && it->valuestring != nullptr)
        return std::string(it->valuestring);
    return std::string();
}

std::string format_unix_short_date(unsigned long long unix_sec) {
    if (unix_sec == 0)
        return std::string();
    const long long day = static_cast<long long>(unix_sec / 86400ULL);
    const long long z = day + 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned long long doe = static_cast<unsigned long long>(z - era * 146097);
    const unsigned long long yoe =
        (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = static_cast<long long>(yoe) + era * 400LL;
    const unsigned long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned long long mp = (5 * doy + 2) / 153;
    const unsigned long long d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned long long m = (mp < 10 ? mp + 3 : mp - 9);
    if (m <= 2)
        ++y;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02llu.%02llu.%04lld", d, m, y);
    return std::string(buf);
}

} // namespace

SidebarWidgets::SidebarWidgets()
    : h_btn_new(NULL),
      h_lbl_sessions(NULL),
      h_lst_sessions(NULL),
      h_lbl_nav(NULL),
      h_btn_skills(NULL),
      h_btn_memory(NULL),
      h_btn_settings(NULL) {
    ZeroMemory(&divider_rc, sizeof(divider_rc));
}

bool SidebarWidgets::create(HWND parent, HINSTANCE hinst, const ThemeGdi &theme) {
    auto make_ctrl = [&](const wchar_t *cls, const char *txt_utf8, DWORD style, DWORD ex_style,
                         int id) -> HWND {
        std::wstring wt = utf8_to_utf16(std::string(txt_utf8));
        HWND c = CreateWindowExW(ex_style, cls, wt.c_str(), style, 0, 0, 10, 10, parent,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst, NULL);
        if (c != NULL && theme.ui_font != NULL)
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(theme.ui_font), FALSE);
        return c;
    };

    const bool sunken = theme.colors.use_sunken_edge;
    DWORD lst_style = WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_OWNERDRAWFIXED |
                      LBS_HASSTRINGS | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT;
    DWORD lst_ex = sunken ? WS_EX_CLIENTEDGE : 0;
    if (!sunken)
        lst_style |= WS_BORDER;

    h_btn_new = make_ctrl(L"BUTTON", L("+ New chat", "+ Yeni sohbet"),
                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, IDC_SB_BTN_NEW);
    h_lbl_sessions = make_ctrl(L"STATIC", L("Sessions", "Oturumlar"),
                               WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0,
                               IDC_SB_LBL_SESSIONS);
    h_lst_sessions = make_ctrl(L"LISTBOX", "", lst_style, lst_ex, IDC_SB_LST_SESSIONS);
    h_lbl_nav = make_ctrl(L"STATIC", L("Navigation", "Gezinti"),
                          WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, IDC_SB_LBL_NAV);
    h_btn_skills = make_ctrl(L"BUTTON", L("Skills (0)", "Beceriler (0)"),
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0,
                             IDC_SB_BTN_SKILLS);
    h_btn_memory = make_ctrl(L"BUTTON", L("Memory", "Haf\xC4\xB1za"),
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0,
                             IDC_SB_BTN_MEMORY);
    h_btn_settings = make_ctrl(L"BUTTON", L("Settings", "Ayarlar"),
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0,
                               IDC_SB_BTN_SETTINGS);

    if (theme.ui_bold_font != NULL) {
        if (h_lbl_sessions != NULL)
            SendMessageW(h_lbl_sessions, WM_SETFONT, reinterpret_cast<WPARAM>(theme.ui_bold_font),
                         FALSE);
        if (h_lbl_nav != NULL)
            SendMessageW(h_lbl_nav, WM_SETFONT, reinterpret_cast<WPARAM>(theme.ui_bold_font),
                         FALSE);
    }
    if (h_lst_sessions != NULL)
        SendMessageW(h_lst_sessions, LB_SETITEMHEIGHT, 0, theme.sc(34));

    return h_btn_new != NULL && h_lbl_sessions != NULL && h_lst_sessions != NULL &&
           h_lbl_nav != NULL && h_btn_skills != NULL && h_btn_memory != NULL &&
           h_btn_settings != NULL;
}

void SidebarWidgets::refresh_texts() {
    auto set_text = [](HWND h, const char *utf8) {
        if (h != NULL)
            SetWindowTextW(h, utf8_to_utf16(std::string(utf8)).c_str());
    };
    set_text(h_btn_new, L("+ New chat", "+ Yeni sohbet"));
    set_text(h_lbl_sessions, L("Sessions", "Oturumlar"));
    set_text(h_lbl_nav, L("Navigation", "Gezinti"));
    set_text(h_btn_memory, L("Memory", "Haf\xC4\xB1za"));
    set_text(h_btn_settings, L("Settings", "Ayarlar"));
    update_skills_count(skills_count);
}

void SidebarWidgets::set_visible(bool visible) {
    int cmd = visible ? SW_SHOW : SW_HIDE;
    HWND ctrls[] = {h_btn_new, h_lbl_sessions, h_lst_sessions, h_lbl_nav,
                    h_btn_skills, h_btn_memory, h_btn_settings};
    for (size_t i = 0; i < sizeof(ctrls) / sizeof(ctrls[0]); ++i) {
        if (ctrls[i] != NULL)
            ShowWindow(ctrls[i], cmd);
    }
}

void SidebarWidgets::set_enabled(bool enabled) {
    BOOL en = enabled ? TRUE : FALSE;
    if (h_btn_new != NULL)
        EnableWindow(h_btn_new, en);
    if (h_lst_sessions != NULL)
        EnableWindow(h_lst_sessions, en);
    if (h_btn_settings != NULL)
        EnableWindow(h_btn_settings, en);
    // r19-K02: "Hafıza" ve "Beceriler" tur sırasında devre dışı. Aksi halde UI
    // iş parçacığı işçinin eşzamanlı değiştirdiği hafıza/beceri durumunu okur
    // (bellek güvenliği yarışı) ve modal iletişim kutusu Durdur/onay kartını kilitler.
    if (h_btn_memory != NULL)
        EnableWindow(h_btn_memory, en);
    if (h_btn_skills != NULL)
        EnableWindow(h_btn_skills, en);
}

void SidebarWidgets::apply_theme(const ThemeGdi &theme) {
    apply_control_border(h_lst_sessions, theme.colors.use_sunken_edge);
    if (h_lst_sessions != NULL)
        InvalidateRect(h_lst_sessions, NULL, TRUE);
    if (h_lbl_sessions != NULL)
        InvalidateRect(h_lbl_sessions, NULL, TRUE);
    if (h_lbl_nav != NULL)
        InvalidateRect(h_lbl_nav, NULL, TRUE);
}

void SidebarWidgets::layout(int x, int y, int w, int h, const ThemeGdi &theme) {
    const int gap = theme.sc(6);
    const int btn_h = theme.sc(24);
    const int lbl_h = theme.sc(16);

    int cy = y;
    MoveWindow(h_btn_new, x, cy, w, btn_h, TRUE);
    cy += btn_h + theme.sc(10);

    MoveWindow(h_lbl_sessions, x, cy, w, lbl_h, TRUE);
    cy += lbl_h + theme.sc(3);

    // Alt gezinti bolumu icin yer ayir
    const int nav_h = lbl_h + theme.sc(4) + 3 * btn_h + 2 * theme.sc(5);
    const int div_space = theme.sc(14);
    int lst_h = (y + h) - cy - nav_h - div_space;
    if (lst_h < theme.sc(48))
        lst_h = theme.sc(48);

    MoveWindow(h_lst_sessions, x, cy, w, lst_h, TRUE);
    cy += lst_h + theme.sc(7);

    divider_rc.left = x;
    divider_rc.right = x + w;
    divider_rc.top = cy;
    divider_rc.bottom = cy + 1;
    cy += theme.sc(7);

    MoveWindow(h_lbl_nav, x, cy, w, lbl_h, TRUE);
    cy += lbl_h + theme.sc(4);

    MoveWindow(h_btn_skills, x, cy, w, btn_h, TRUE);
    cy += btn_h + theme.sc(5);
    MoveWindow(h_btn_memory, x, cy, w, btn_h, TRUE);
    cy += btn_h + theme.sc(5);
    MoveWindow(h_btn_settings, x, cy, w, btn_h, TRUE);
    (void)gap;
}

void SidebarWidgets::set_sessions(const std::vector<SessionSummary> &list,
                                  const std::string &selected_id) {
    sessions = list;
    active_session_id = selected_id;
    if (h_lst_sessions == NULL)
        return;

    SendMessageW(h_lst_sessions, WM_SETREDRAW, FALSE, 0);
    SendMessageW(h_lst_sessions, LB_RESETCONTENT, 0, 0);
    int sel_idx = -1;
    for (size_t i = 0; i < sessions.size(); ++i) {
        std::wstring wt = utf8_to_utf16(sanitize_output(sessions[i].title));
        SendMessageW(h_lst_sessions, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wt.c_str()));
        if (!selected_id.empty() && sessions[i].id == selected_id)
            sel_idx = static_cast<int>(i);
    }
    if (sel_idx >= 0)
        SendMessageW(h_lst_sessions, LB_SETCURSEL, static_cast<WPARAM>(sel_idx), 0);
    SendMessageW(h_lst_sessions, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(h_lst_sessions, NULL, TRUE);
}

void SidebarWidgets::populate_preview_sessions() {
    std::vector<SessionSummary> fake;
    SessionSummary s1;
    s1.id = "preview-01";
    s1.title = L("GUI layout and theme test", "GUI yerle\xC5\x9F" "imi ve tema testi");
    s1.modified_unix = 1796600000ULL;
    s1.message_count = 6;
    fake.push_back(s1);

    SessionSummary s2;
    s2.id = "preview-02";
    s2.title = L("XP SP3 import audit", "XP SP3 import denetimi");
    s2.modified_unix = 1796510000ULL;
    s2.message_count = 14;
    fake.push_back(s2);

    SessionSummary s3;
    s3.id = "preview-03";
    s3.title = L("Memory and skill scan", "Haf\xC4\xB1za ve beceri taramas\xC4\xB1");
    s3.modified_unix = 1796420000ULL;
    s3.message_count = 9;
    fake.push_back(s3);

    set_sessions(fake, "preview-01");
}

void SidebarWidgets::update_skills_count(size_t count) {
    skills_count = count;
    if (h_btn_skills == NULL)
        return;
    std::string label = std::string(L("Skills (", "Beceriler (")) + std::to_string(count) + ")";
    std::wstring w = utf8_to_utf16(label);
    SetWindowTextW(h_btn_skills, w.c_str());
}

int SidebarWidgets::selected_index() const {
    if (h_lst_sessions == NULL)
        return -1;
    LRESULT r = SendMessageW(h_lst_sessions, LB_GETCURSEL, 0, 0);
    return (r == LB_ERR) ? -1 : static_cast<int>(r);
}

const SessionSummary *SidebarWidgets::selected_session() const {
    int idx = selected_index();
    if (idx < 0 || static_cast<size_t>(idx) >= sessions.size())
        return nullptr;
    return &sessions[static_cast<size_t>(idx)];
}

void SidebarWidgets::handle_measure_item(MEASUREITEMSTRUCT *mis, const ThemeGdi &theme) const {
    if (mis == nullptr)
        return;
    mis->itemHeight = static_cast<UINT>(theme.sc(34));
}

void SidebarWidgets::handle_draw_item(const DRAWITEMSTRUCT *dis, const ThemeGdi &theme) const {
    if (dis == nullptr || dis->hDC == NULL)
        return;
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    const bool selected = (dis->itemState & ODS_SELECTED) != 0;

    FillRect(dc, &rc, selected ? theme.select_bg_brush : theme.content_bg_brush);

    if (dis->itemID != static_cast<UINT>(-1) && dis->itemID < sessions.size()) {
        const SessionSummary &s = sessions[dis->itemID];
        SetBkMode(dc, TRANSPARENT);

        const int pad_x = theme.sc(6);
        const int pad_y = theme.sc(3);
        const int half_h = (rc.bottom - rc.top - 2 * pad_y) / 2;

        // Satir 1: baslik
        HGDIOBJ old_f = SelectObject(dc, theme.ui_font);
        SetTextColor(dc, selected ? theme.colors.select_text : theme.colors.content_text);
        std::wstring title_w = utf8_to_utf16(sanitize_output(s.title));
        RECT r1 = {rc.left + pad_x, rc.top + pad_y, rc.right - pad_x,
                   rc.top + pad_y + half_h + 2};
        DrawTextW(dc, title_w.c_str(), static_cast<int>(title_w.size()), &r1,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

        // Satir 2: mesaj sayisi + tarih
        std::string sub =
            std::to_string(s.message_count) + L(" messages", " mesaj");
        std::string dt = format_unix_short_date(s.modified_unix);
        if (!dt.empty())
            sub += " \xC2\xB7 " + dt;
        SetTextColor(dc, selected ? theme.colors.select_text : theme.colors.muted_text);
        std::wstring sub_w = utf8_to_utf16(sub);
        RECT r2 = {rc.left + pad_x, rc.top + pad_y + half_h, rc.right - pad_x,
                   rc.bottom - pad_y};
        DrawTextW(dc, sub_w.c_str(), static_cast<int>(sub_w.size()), &r2,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, old_f);
    }

    if (!selected) {
        RECT sep = {rc.left + 4, rc.bottom - 1, rc.right - 4, rc.bottom};
        HBRUSH sep_br = CreateSolidBrush(RGB(232, 232, 232));
        if (sep_br != NULL) {
            FillRect(dc, &sep, sep_br);
            DeleteObject(sep_br);
        }
    }

    if ((dis->itemState & ODS_FOCUS) != 0)
        DrawFocusRect(dc, &rc);
}

void SidebarWidgets::paint_divider(HDC hdc, const ThemeGdi &theme) const {
    if (divider_rc.right <= divider_rc.left)
        return;
    HBRUSH br = CreateSolidBrush(theme.colors.divider_color);
    if (br != NULL) {
        FillRect(hdc, &divider_rc, br);
        DeleteObject(br);
    }
}

std::vector<SkillEntry> load_skills_entries(const std::string &home_utf8) {
    std::vector<SkillEntry> out;
    if (home_utf8.empty())
        return out;
    skills_set_home(home_utf8);
    ToolContext ctx;
    std::string raw = skills_list_tool("{}", ctx);
    cJSON *root = cJSON_Parse(raw.c_str());
    if (root == nullptr)
        return out;
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "skills");
    if (cJSON_IsArray(arr)) {
        const int n = cJSON_GetArraySize(arr);
        for (int i = 0; i < n; ++i) {
            const cJSON *it = cJSON_GetArrayItem(arr, i);
            if (!cJSON_IsObject(it))
                continue;
            SkillEntry e;
            e.name = json_str_field(it, "name");
            e.description = json_str_field(it, "description");
            e.category = json_str_field(it, "category");
            e.path = json_str_field(it, "path");
            if (!e.name.empty())
                out.push_back(e);
        }
    }
    cJSON_Delete(root);
    return out;
}

void show_skills_dialog(HWND parent, const std::vector<SkillEntry> &skills, int dpi_y) {
    std::string body;
    if (skills.empty()) {
        body = L("No loaded skill found.\n"
                 "Skills are read from <RASAT_HOME>\\skills\\<name>\\SKILL.md.",
                 "Y\xC3\xBCkl\xC3\xBC beceri bulunamad\xC4\xB1.\n"
                 "Beceriler <RASAT_HOME>\\skills\\<ad>\\SKILL.md konumundan okunur.");
    } else {
        body = std::string(L("Total ", "Toplam ")) + std::to_string(skills.size()) +
               L(" skills (read-only):\n\n", " beceri (salt-okuma):\n\n");
        for (size_t i = 0; i < skills.size(); ++i) {
            body += "- " + skills[i].name;
            if (!skills[i].category.empty())
                body += " [" + skills[i].category + "]";
            body += "\n";
            if (!skills[i].description.empty())
                body += "  " + skills[i].description + "\n";
            body += "\n";
        }
    }
    run_readonly_info_dialog(
        parent, L("Rasat Agent \xE2\x80\x94 Skills", "Rasat Agent \xE2\x80\x94 Beceriler"), body,
        dpi_y);
}

void show_memory_dialog(HWND parent, const MemoryTargetView &mem, const MemoryTargetView &usr,
                        int dpi_y) {
    auto append_section = [](std::string &out, const char *title, const MemoryTargetView &v) {
        out += "=== ";
        out += title;
        out += " (";
        out += std::to_string(v.used_chars) + " / " + std::to_string(v.limit_chars) +
               L(" characters, ", " karakter, ") + std::to_string(v.entry_count) +
               L(" entries", " kay\xC4\xB1t");
        if (!v.enabled)
            out += L(", disabled", ", kapal\xC4\xB1");
        out += ") ===\n";
        if (v.entries.empty()) {
            out += L("(empty)\n\n", "(bo\xC5\x9F)\n\n");
            return;
        }
        for (size_t i = 0; i < v.entries.size(); ++i) {
            out += std::to_string(i + 1) + ". " + v.entries[i] + "\n";
        }
        out += "\n";
    };

    std::string body;
    append_section(body, "MEMORY.md", mem);
    append_section(body, "USER.md", usr);
    run_readonly_info_dialog(parent,
                             L("Rasat Agent \xE2\x80\x94 Memory", "Rasat Agent \xE2\x80\x94 Haf\xC4\xB1za"),
                             body, dpi_y);
}

} // namespace rasat
