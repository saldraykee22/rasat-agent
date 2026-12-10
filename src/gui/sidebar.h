// Rasat Agent — sol kenar cubugu (owner-draw oturum listesi + gezinti) ve
// salt-okuma Beceriler / Hafiza iletisim kutulari (v0.1).
#ifndef RASAT_GUI_SIDEBAR_H
#define RASAT_GUI_SIDEBAR_H

#include <windows.h>

#include <string>
#include <vector>

#include "app/session_archive.h"
#include "app/slash.h"
#include "core/skills.h"
#include "gui/theme.h"

namespace rasat {

enum SidebarControlId {
    IDC_SB_BTN_NEW = 2001,
    IDC_SB_LBL_SESSIONS = 2002,
    IDC_SB_LST_SESSIONS = 2003,
    IDC_SB_LBL_NAV = 2004,
    IDC_SB_BTN_SKILLS = 2005,
    IDC_SB_BTN_MEMORY = 2006,
    IDC_SB_BTN_SETTINGS = 2007,
};

struct SidebarWidgets {
    HWND h_btn_new;
    HWND h_lbl_sessions;
    HWND h_lst_sessions;
    HWND h_lbl_nav;
    HWND h_btn_skills;
    HWND h_btn_memory;
    HWND h_btn_settings;
    RECT divider_rc;

    std::vector<SessionSummary> sessions;
    std::string active_session_id;
    size_t skills_count = 0; // v1-i18n: dil yenilemesinde etiket sayisi korunur

    SidebarWidgets();

    bool create(HWND parent, HINSTANCE hinst, const ThemeGdi &theme);
    // v1-i18n: dil degisince sabit etiketleri/duğme adlarini secili dile cevirir.
    void refresh_texts();
    void set_visible(bool visible);
    void set_enabled(bool enabled);
    void apply_theme(const ThemeGdi &theme);
    void layout(int x, int y, int w, int h, const ThemeGdi &theme);

    void set_sessions(const std::vector<SessionSummary> &list, const std::string &selected_id);
    void populate_preview_sessions();
    void update_skills_count(size_t count);

    int selected_index() const;
    const SessionSummary *selected_session() const;

    void handle_measure_item(MEASUREITEMSTRUCT *mis, const ThemeGdi &theme) const;
    void handle_draw_item(const DRAWITEMSTRUCT *dis, const ThemeGdi &theme) const;
    void paint_divider(HDC hdc, const ThemeGdi &theme) const;
};

// RASAT_HOME\skills altindaki becerileri salt-okuma listeler (skills_list_tool uzerinden).
std::vector<SkillEntry> load_skills_entries(const std::string &home_utf8);

// Salt-okuma modal iletisim kutulari (Windows Klasik, Tahoma 8 pt).
void show_skills_dialog(HWND parent, const std::vector<SkillEntry> &skills, int dpi_y);
void show_memory_dialog(HWND parent, const MemoryTargetView &mem, const MemoryTargetView &usr,
                        int dpi_y);

} // namespace rasat

#endif
