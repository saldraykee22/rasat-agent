// Rasat Agent — Win32 tema renkleri, GDI kaynaklari ve rasat-ui.ini okuma/yazma (v0.1).
#include "gui/theme.h"

#include "platform/fs_win32.h"
#include "platform/winenv.h"

namespace rasat {
namespace {

const size_t kMaxUiIniBytes = 4096;

std::string join_ini_path(const std::string &dir, const char *name) {
    if (dir.empty())
        return std::string(name);
    char last = dir[dir.size() - 1];
    if (last == '\\' || last == '/')
        return dir + name;
    return dir + "\\" + name;
}

HFONT create_ui_font_with_fallback(int dpi_y, int pt, int weight) {
    const int height = -MulDiv(pt, dpi_y, 72);
    HFONT f = CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                          DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    if (f == NULL)
        return NULL;
    HDC dc = GetDC(NULL);
    if (dc != NULL) {
        HGDIOBJ old = SelectObject(dc, f);
        wchar_t face[64];
        face[0] = L'\0';
        int n = GetTextFaceW(dc, 64, face);
        SelectObject(dc, old);
        ReleaseDC(NULL, dc);
        if (n <= 0 || _wcsicmp(face, L"Tahoma") != 0) {
            HFONT fallback = CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS,
                                         L"MS Sans Serif");
            if (fallback != NULL) {
                DeleteObject(f);
                return fallback;
            }
        }
    }
    return f;
}

HFONT create_mono_font(int dpi_y, int pt) {
    const int height = -MulDiv(pt, dpi_y, 72);
    return CreateFontW(height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                       FIXED_PITCH | FF_MODERN, L"Lucida Console");
}

} // namespace

ThemeColors get_theme_colors(UiTheme theme) {
    ThemeColors c;
    if (theme == UiTheme::Gray) {
        c.window_bg = GetSysColor(COLOR_BTNFACE);
        c.transcript_bg = GetSysColor(COLOR_BTNFACE);
        c.content_bg = GetSysColor(COLOR_WINDOW);
        c.content_border = GetSysColor(COLOR_BTNSHADOW);
        c.label_text = GetSysColor(COLOR_BTNTEXT);
        c.content_text = GetSysColor(COLOR_WINDOWTEXT);
        c.muted_text = GetSysColor(COLOR_GRAYTEXT);
        c.select_bg = GetSysColor(COLOR_HIGHLIGHT);
        c.select_text = GetSysColor(COLOR_HIGHLIGHTTEXT);
        c.tool_bg = RGB(242, 242, 242);
        c.tool_border = RGB(128, 128, 128);
        c.tool_ok_text = RGB(0, 110, 0);
        c.error_text = RGB(176, 0, 0);
        c.warn_text = RGB(128, 84, 0);
        c.approval_border = RGB(0, 0, 128);
        c.approval_bg = RGB(255, 255, 255);
        c.divider_color = GetSysColor(COLOR_BTNSHADOW);
        c.use_sunken_edge = true;
    } else {
        // Teal (varsayilan): Win98 masaustu teal'i + beyaz icerik alanlari + 1 px siyah kenar.
        c.window_bg = RGB(0, 128, 128);
        c.transcript_bg = RGB(0, 128, 128);
        c.content_bg = RGB(255, 255, 255);
        c.content_border = RGB(0, 0, 0);
        c.label_text = RGB(255, 255, 255);
        c.content_text = RGB(0, 0, 0);
        c.muted_text = RGB(96, 96, 96);
        c.select_bg = RGB(0, 128, 128);
        c.select_text = RGB(255, 255, 255);
        c.tool_bg = RGB(236, 236, 236);
        c.tool_border = RGB(0, 0, 0);
        c.tool_ok_text = RGB(0, 110, 0);
        c.error_text = RGB(176, 0, 0);
        c.warn_text = RGB(128, 84, 0);
        c.approval_border = RGB(0, 0, 128);
        c.approval_bg = RGB(255, 255, 255);
        c.divider_color = RGB(0, 92, 92);
        c.use_sunken_edge = false;
    }
    return c;
}

ThemeGdi::ThemeGdi()
    : theme(UiTheme::Teal),
      colors(get_theme_colors(UiTheme::Teal)),
      dpi_y(96),
      ui_font(NULL),
      ui_bold_font(NULL),
      mono_font(NULL),
      window_bg_brush(NULL),
      content_bg_brush(NULL),
      select_bg_brush(NULL),
      tool_bg_brush(NULL) {}

ThemeGdi::~ThemeGdi() { destroy(); }

void ThemeGdi::init(int dpi_y_in, UiTheme initial_theme) {
    destroy();
    dpi_y = (dpi_y_in > 0) ? dpi_y_in : 96;
    theme = initial_theme;
    colors = get_theme_colors(theme);
    ui_font = create_ui_font_with_fallback(dpi_y, 8, FW_NORMAL);
    ui_bold_font = create_ui_font_with_fallback(dpi_y, 8, FW_BOLD);
    mono_font = create_mono_font(dpi_y, 8);
    rebuild_brushes();
}

void ThemeGdi::set_theme(UiTheme next_theme) {
    theme = next_theme;
    colors = get_theme_colors(theme);
    rebuild_brushes();
}

void ThemeGdi::destroy_brushes() {
    if (window_bg_brush != NULL) {
        DeleteObject(window_bg_brush);
        window_bg_brush = NULL;
    }
    if (content_bg_brush != NULL) {
        DeleteObject(content_bg_brush);
        content_bg_brush = NULL;
    }
    if (select_bg_brush != NULL) {
        DeleteObject(select_bg_brush);
        select_bg_brush = NULL;
    }
    if (tool_bg_brush != NULL) {
        DeleteObject(tool_bg_brush);
        tool_bg_brush = NULL;
    }
}

void ThemeGdi::destroy_fonts() {
    if (ui_font != NULL) {
        DeleteObject(ui_font);
        ui_font = NULL;
    }
    if (ui_bold_font != NULL) {
        DeleteObject(ui_bold_font);
        ui_bold_font = NULL;
    }
    if (mono_font != NULL) {
        DeleteObject(mono_font);
        mono_font = NULL;
    }
}

void ThemeGdi::rebuild_brushes() {
    destroy_brushes();
    window_bg_brush = CreateSolidBrush(colors.window_bg);
    content_bg_brush = CreateSolidBrush(colors.content_bg);
    select_bg_brush = CreateSolidBrush(colors.select_bg);
    tool_bg_brush = CreateSolidBrush(colors.tool_bg);
}

void ThemeGdi::destroy() {
    destroy_brushes();
    destroy_fonts();
}

void apply_control_border(HWND ctrl, bool sunken) {
    if (ctrl == NULL || !IsWindow(ctrl))
        return;
    LONG style = GetWindowLongW(ctrl, GWL_STYLE);
    LONG ex_style = GetWindowLongW(ctrl, GWL_EXSTYLE);
    if (sunken) {
        style &= ~WS_BORDER;
        ex_style |= WS_EX_CLIENTEDGE;
    } else {
        style |= WS_BORDER;
        ex_style &= ~WS_EX_CLIENTEDGE;
    }
    SetWindowLongW(ctrl, GWL_STYLE, style);
    SetWindowLongW(ctrl, GWL_EXSTYLE, ex_style);
    SetWindowPos(ctrl, NULL, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

bool load_ui_prefs(const std::string &home_utf8, UiPrefs &out) {
    out = UiPrefs();
    if (home_utf8.empty())
        return true;
    const std::string path = join_ini_path(home_utf8, "rasat-ui.ini");
    const std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty())
        return false;

    bool exists = false;
    bool is_dir = false;
    std::string stat_err;
    if (fs_path_exists(wpath, exists, is_dir, stat_err) && !exists)
        return true;

    std::string raw;
    std::string rerr;
    if (!fs_read_file_checked(wpath, kMaxUiIniBytes, raw, rerr, nullptr))
        return false;
    out = parse_ui_prefs_ini(raw);
    return true;
}

bool save_ui_prefs(const std::string &home_utf8, const UiPrefs &prefs, std::string &err) {
    err.clear();
    if (home_utf8.empty()) {
        err = "ev dizini bos";
        return false;
    }
    const std::string path = join_ini_path(home_utf8, "rasat-ui.ini");
    const std::wstring wpath = wide_from_utf8(path);
    if (wpath.empty()) {
        err = "gecersiz dosya yolu";
        return false;
    }
    const std::string body = serialize_ui_prefs_ini(prefs);
    unsigned long long written = 0;
    return fs_write_file_atomic(wpath, body, written, err);
}

} // namespace rasat
