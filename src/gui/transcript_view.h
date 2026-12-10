// Rasat Agent — ozel cizim kaydirilabilir transcript paneli (v0.1).
// RichEdit KULLANMAZ (yeni DLL importu yok). Cift tamponlu WM_PAINT, kelime
// kaydirma, acilir-kapanir arac satirlari, satir ici 3 dugmeli onay karti,
// sag tik kopyalama menusu.
#ifndef RASAT_GUI_TRANSCRIPT_VIEW_H
#define RASAT_GUI_TRANSCRIPT_VIEW_H

#include <windows.h>

#include <functional>
#include <string>

#include "core/agent_loop.h"
#include "gui/theme.h"
#include "gui/transcript_model.h"

namespace rasat {

// Panoya UTF-8 metin kopyalar (CF_UNICODETEXT, CRLF normalize).
bool copy_utf8_to_clipboard(HWND owner, const std::string &utf8);

class TranscriptView {
public:
    TranscriptView();
    ~TranscriptView();
    TranscriptView(const TranscriptView &) = delete;
    TranscriptView &operator=(const TranscriptView &) = delete;

    bool create(HWND parent, HINSTANCE hinst, int control_id, TranscriptModel *model,
                const ThemeGdi *theme);
    void destroy();

    HWND hwnd() const { return hwnd_; }

    void set_approval_callback(std::function<void(unsigned long gen, ApprovalAnswer ans)> cb);

    // Model veya tema/boyut degistiginde yerlesimi ve kaydirma cubugunu yeniler.
    void sync_layout(bool force_scroll_bottom);

    // r19-U03: akista her SSE parcasinda TUM transcript'i yeniden sarmak yerine
    // yalniz son balonun (ya da yeni eklenen ogelerin) duzenini gunceller.
    void sync_layout_streaming();

    // Tema degisince kenarlik ve cizimi yeniler.
    void apply_theme();

    // v1-i18n: dil degisince onay dugme etiketlerini secili dile cevirir.
    void refresh_texts();

    // Calisan arac suresini canli yenilemek icin hafif yeniden cizim.
    void invalidate_running_tools();

    // r19-U03 testleri icin salt-okuma gorunum: toplam icerik yuksekligi ve
    // yerlesimi hesaplanmis oge sayisi (artimli sarma tam sarmayla ayni sonucu
    // vermeli). Davranisi degistirmez.
    int content_height() const { return total_height_; }
    size_t layout_count() const { return layout_.size(); }

    // R7-U3: bekleyen onay karti varsa "Reddet" dugmesine odak verir.
    bool focus_approval_reject();

    // Duzen > Kopyala: son/secili oge ya da tum transcript.
    void copy_all_or_selected();

    bool is_approval_button(HWND h) const;

private:
    struct LayoutItem {
        size_t model_index = 0;
        int y_top = 0;
        int height = 0;
        RECT box_rc;         // ana balon/kutu dikdortgeni (icerik koordinati, scroll=0)
        RECT tool_header_rc; // ToolCall tiklama alani (icerik koordinati)
        std::vector<std::string> lines;
        std::vector<std::string> extra_lines; // ToolCall detay veya ApprovalCard reason
        int header_h = 0;
        int summary_box_h = 0;
        int max_line_w = 0;
        bool visible_card = true;
    };

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handle_message(UINT msg, WPARAM wParam, LPARAM lParam);

    void create_approval_buttons(HINSTANCE hinst);
    void update_approval_buttons();
    // from_index: bu indeksten onceki LayoutItem'lar yeniden kullanilir (artimli
    // akis); 0 ise tumu bastan hesaplanir.
    void compute_layout(int client_w, size_t from_index = 0);
    void update_scrollbar(bool force_bottom);
    void set_scroll_pos(int new_pos);
    void paint(HDC hdc);
    void draw_item(HDC dc, const LayoutItem &li, int scroll_y, unsigned long now_ms);
    int hit_test_item(int client_x, int client_y) const;
    bool hit_test_tool_header(int client_x, int client_y, size_t &model_index_out) const;
    void show_context_menu(int screen_x, int screen_y, int client_x, int client_y);

    HWND hwnd_;
    HWND h_btn_yes_;
    HWND h_btn_session_;
    HWND h_btn_no_;
    TranscriptModel *model_;
    const ThemeGdi *theme_;
    std::function<void(unsigned long, ApprovalAnswer)> on_approval_;

    std::vector<LayoutItem> layout_;
    int last_layout_w_;
    int total_height_;
    int scroll_y_;
    int view_h_; // son boyanan istemci yuksekligi (satir duzeyi kirpma)
    bool auto_scroll_;
    int selected_item_; // sag tik veya tiklama ile secili oge indeksi (-1 = yok)
};

} // namespace rasat

#endif
