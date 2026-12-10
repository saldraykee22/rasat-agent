// Rasat Agent — Win32 tema renkleri, GDI kaynaklari ve rasat-ui.ini okuma/yazma (v0.1).
#ifndef RASAT_GUI_THEME_H
#define RASAT_GUI_THEME_H

#include <windows.h>

#include <string>

#include "gui/transcript_model.h"

namespace rasat {

struct ThemeColors {
    COLORREF window_bg;
    COLORREF transcript_bg;
    COLORREF content_bg;
    COLORREF content_border;
    COLORREF label_text;
    COLORREF content_text;
    COLORREF muted_text;
    COLORREF select_bg;
    COLORREF select_text;
    COLORREF tool_bg;
    COLORREF tool_border;
    COLORREF tool_ok_text;
    COLORREF error_text;
    COLORREF warn_text;
    COLORREF approval_border;
    COLORREF approval_bg;
    COLORREF divider_color;
    bool use_sunken_edge;
};

ThemeColors get_theme_colors(UiTheme theme);

// Kalici GDI kaynaklari: tema degisince eskiler silinip yeniden uretilir;
// pencere kapaninca destroy() cagrilir (GDI sizintisi yok).
struct ThemeGdi {
    UiTheme theme;
    ThemeColors colors;
    int dpi_y;
    HFONT ui_font;
    HFONT ui_bold_font;
    HFONT mono_font;
    HBRUSH window_bg_brush;
    HBRUSH content_bg_brush;
    HBRUSH select_bg_brush;
    HBRUSH tool_bg_brush;

    ThemeGdi();
    ~ThemeGdi();
    ThemeGdi(const ThemeGdi &) = delete;
    ThemeGdi &operator=(const ThemeGdi &) = delete;

    void init(int dpi_y_in, UiTheme initial_theme);
    void set_theme(UiTheme next_theme);
    void destroy();

    int sc(int px) const { return MulDiv(px, dpi_y, 96); }

private:
    void rebuild_brushes();
    void destroy_brushes();
    void destroy_fonts();
};

// Icerik kontrollerinin kenarini temaya gore ayarlar:
// Teal -> 1 px siyah WS_BORDER; Klasik gri -> WS_EX_CLIENTEDGE (sunken).
void apply_control_border(HWND ctrl, bool sunken);

// RASAT_HOME\rasat-ui.ini okuma / atomik yazma.
// Dosya yoksa varsayilanlar (Teal, sidebar=1) + true doner.
bool load_ui_prefs(const std::string &home_utf8, UiPrefs &out);
bool save_ui_prefs(const std::string &home_utf8, const UiPrefs &prefs, std::string &err);

} // namespace rasat

#endif
