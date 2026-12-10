// Rasat Agent — ozel cizim kaydirilabilir transcript paneli (v0.1).
// XP SP3 / Win2000 SP4 uyumlu: yalniz user32 + gdi32 klasik API'ler;
// her WM_PAINT sonunda olusturulan tum GDI nesneleri silinir.
#include "gui/transcript_view.h"

#include <cstring>

#include "core/i18n.h"
#include "core/text.h"
#include "gui/ui_bridge.h"

namespace rasat {

namespace {

const wchar_t kTranscriptClassW[] = L"RasatTranscriptView";
bool g_transcript_class_registered = false;

enum {
    ID_TV_APPR_YES = 3101,
    ID_TV_APPR_SESSION = 3102,
    ID_TV_APPR_NO = 3103,
    ID_CTX_COPY_ITEM = 3201,
    ID_CTX_COPY_ALL = 3202,
};

bool ensure_transcript_class(HINSTANCE hinst, WNDPROC proc) {
    if (g_transcript_class_registered)
        return true;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = NULL; // WM_PAINT cift tamponlu tam boyar
    wc.lpszClassName = kTranscriptClassW;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    g_transcript_class_registered = true;
    return true;
}

int measure_utf8_px(HDC dc, const std::string &utf8) {
    if (utf8.empty())
        return 0;
    std::wstring w = utf8_to_utf16(utf8);
    if (w.empty())
        return 0;
    SIZE sz;
    sz.cx = 0;
    sz.cy = 0;
    if (!GetTextExtentPoint32W(dc, w.c_str(), static_cast<int>(w.size()), &sz))
        return 0;
    return sz.cx;
}

int font_line_height(HDC dc, HFONT font, int fallback_px) {
    if (dc == NULL)
        return fallback_px;
    HGDIOBJ old = (font != NULL) ? SelectObject(dc, font) : NULL;
    TEXTMETRICW tm;
    ZeroMemory(&tm, sizeof(tm));
    int h = fallback_px;
    if (GetTextMetricsW(dc, &tm) && tm.tmHeight > 0)
        h = tm.tmHeight + tm.tmExternalLeading;
    if (old != NULL)
        SelectObject(dc, old);
    return h > 0 ? h : fallback_px;
}

void draw_box_border(HDC dc, const RECT &rc, COLORREF border_color, bool sunken) {
    if (sunken) {
        RECT r = rc;
        DrawEdge(dc, &r, EDGE_SUNKEN, BF_RECT);
    } else {
        HBRUSH br = CreateSolidBrush(border_color);
        if (br != NULL) {
            FrameRect(dc, &rc, br);
            DeleteObject(br);
        }
    }
}

// Arac durum glifi (basarili/hata/calisiyor) GDI ile cizilir: ✓ U+2713 ve
// ✗ U+2717 XP fontlarinda (Tahoma/MS Sans Serif/Lucida Console) yoktur, metin
// olarak basildiginda bos kare cikar. Glif metni yalniz kopyalamada kalir.
void draw_status_glyph(HDC dc, int x, int cy, int size, ToolBadgeGlyph kind, COLORREF color) {
    if (size < 7)
        size = 7;
    const int half = size / 2;
    // Nokta kucuk oldugu icin ince kalem; onay/carpi 2 px kalemle net okunur.
    const int pen_w = (kind == ToolBadgeGlyph::Dot) ? 1 : ((size >= 9) ? 2 : 1);
    HPEN pen = CreatePen(PS_SOLID, pen_w, color);
    HBRUSH br = CreateSolidBrush(color);
    HGDIOBJ old_pen = (pen != NULL) ? SelectObject(dc, pen) : NULL;
    HGDIOBJ old_br = (br != NULL) ? SelectObject(dc, br) : NULL;

    switch (kind) {
    case ToolBadgeGlyph::Check: {
        // Onay cizgisi: kisa kol asagi, uzun kol yukari.
        POINT pts[3];
        pts[0].x = x;
        pts[0].y = cy;
        pts[1].x = x + size / 3;
        pts[1].y = cy + half;
        pts[2].x = x + size;
        pts[2].y = cy - half;
        Polyline(dc, pts, 3);
        break;
    }
    case ToolBadgeGlyph::Cross: {
        // Hata: iki capraz cizgi.
        MoveToEx(dc, x, cy - half, NULL);
        LineTo(dc, x + size, cy + half);
        MoveToEx(dc, x + size, cy - half, NULL);
        LineTo(dc, x, cy + half);
        break;
    }
    case ToolBadgeGlyph::Dot:
    default: {
        // Calisiyor: kucuk dolu daire (glif hucresinin ortasinda).
        int d = (size * 3) / 5;
        if (d < 5)
            d = 5;
        const int cx = x + (size - d) / 2;
        const int cyy = cy - d / 2;
        Ellipse(dc, cx, cyy, cx + d, cyy + d);
        break;
    }
    }

    if (old_br != NULL)
        SelectObject(dc, old_br);
    if (old_pen != NULL)
        SelectObject(dc, old_pen);
    if (br != NULL)
        DeleteObject(br);
    if (pen != NULL)
        DeleteObject(pen);
}

void draw_disclosure_triangle(HDC dc, int x, int cy, bool expanded, COLORREF color) {
    HBRUSH br = CreateSolidBrush(color);
    if (br == NULL)
        return;
    if (expanded) {
        // Asagi bakan 7x4 klasik ucgen (▾)
        for (int row = 0; row < 4; ++row) {
            RECT r = {x + row, cy - 2 + row, x + 7 - row, cy - 1 + row};
            FillRect(dc, &r, br);
        }
    } else {
        // Saga bakan 4x7 klasik ucgen (▸)
        for (int col = 0; col < 4; ++col) {
            RECT r = {x + 1 + col, cy - 3 + col, x + 2 + col, cy + 4 - col};
            FillRect(dc, &r, br);
        }
    }
    DeleteObject(br);
}

void draw_thick_border(HDC dc, const RECT &rc, COLORREF color, int px) {
    HBRUSH br = CreateSolidBrush(color);
    if (br == NULL)
        return;
    RECT r = rc;
    for (int i = 0; i < px; ++i) {
        FrameRect(dc, &r, br);
        InflateRect(&r, -1, -1);
    }
    DeleteObject(br);
}

void draw_line_w(HDC dc, int x, int y, int max_w, int line_h, const std::string &utf8,
                 COLORREF color, UINT flags) {
    if (utf8.empty())
        return;
    std::wstring w = utf8_to_utf16(utf8);
    if (w.empty())
        return;
    SetTextColor(dc, color);
    RECT r;
    r.left = x;
    r.top = y;
    r.right = x + max_w;
    r.bottom = y + line_h;
    DrawTextW(dc, w.c_str(), static_cast<int>(w.size()), &r, flags);
}

} // namespace

bool copy_utf8_to_clipboard(HWND owner, const std::string &utf8) {
    std::wstring w = utf8_to_utf16(normalize_crlf(utf8));
    if (!OpenClipboard(owner))
        return false;
    EmptyClipboard();
    const size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hmem == NULL) {
        CloseClipboard();
        return false;
    }
    void *ptr = GlobalLock(hmem);
    if (ptr == NULL) {
        GlobalFree(hmem);
        CloseClipboard();
        return false;
    }
    std::memcpy(ptr, w.c_str(), bytes);
    GlobalUnlock(hmem);
    if (SetClipboardData(CF_UNICODETEXT, hmem) == NULL) {
        GlobalFree(hmem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

TranscriptView::TranscriptView()
    : hwnd_(NULL),
      h_btn_yes_(NULL),
      h_btn_session_(NULL),
      h_btn_no_(NULL),
      model_(nullptr),
      theme_(nullptr),
      last_layout_w_(0),
      total_height_(0),
      scroll_y_(0),
      view_h_(0),
      auto_scroll_(true),
      selected_item_(-1) {}

TranscriptView::~TranscriptView() { destroy(); }

bool TranscriptView::create(HWND parent, HINSTANCE hinst, int control_id, TranscriptModel *model,
                            const ThemeGdi *theme) {
    model_ = model;
    theme_ = theme;
    if (!ensure_transcript_class(hinst, TranscriptView::wnd_proc))
        return false;

    const bool sunken = (theme_ != nullptr && theme_->colors.use_sunken_edge);
    DWORD style = WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | WS_CLIPCHILDREN |
                  WS_CLIPSIBLINGS;
    DWORD ex_style = sunken ? WS_EX_CLIENTEDGE : 0;
    if (!sunken)
        style |= WS_BORDER;

    hwnd_ = CreateWindowExW(ex_style, kTranscriptClassW, L"", style, 0, 0, 100, 100, parent,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(control_id)), hinst,
                            this);
    if (hwnd_ == NULL)
        return false;

    create_approval_buttons(hinst);
    sync_layout(true);
    return true;
}

void TranscriptView::destroy() {
    if (hwnd_ != NULL && IsWindow(hwnd_))
        DestroyWindow(hwnd_);
    hwnd_ = NULL;
    h_btn_yes_ = NULL;
    h_btn_session_ = NULL;
    h_btn_no_ = NULL;
}

void TranscriptView::set_approval_callback(
    std::function<void(unsigned long gen, ApprovalAnswer ans)> cb) {
    on_approval_ = cb;
}

void TranscriptView::create_approval_buttons(HINSTANCE hinst) {
    auto make_btn = [&](const char *label_utf8, int id) -> HWND {
        std::wstring w = utf8_to_utf16(std::string(label_utf8));
        HWND b = CreateWindowExW(0, L"BUTTON", w.c_str(),
                                 WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 80, 24, hwnd_,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hinst, NULL);
        if (b != NULL && theme_ != nullptr && theme_->ui_font != NULL)
            SendMessageW(b, WM_SETFONT, reinterpret_cast<WPARAM>(theme_->ui_font), FALSE);
        return b;
    };
    h_btn_yes_ = make_btn(L("Approve", "Onayla"), ID_TV_APPR_YES);
    h_btn_session_ = make_btn(L("This session", "Bu oturumda"), ID_TV_APPR_SESSION);
    h_btn_no_ = make_btn(L("Reject", "Reddet"), ID_TV_APPR_NO);
}

void TranscriptView::refresh_texts() {
    if (h_btn_yes_ != NULL)
        SetWindowTextW(h_btn_yes_, utf8_to_utf16(L("Approve", "Onayla")).c_str());
    if (h_btn_session_ != NULL)
        SetWindowTextW(h_btn_session_,
                       utf8_to_utf16(L("This session", "Bu oturumda")).c_str());
    if (h_btn_no_ != NULL)
        SetWindowTextW(h_btn_no_, utf8_to_utf16(L("Reject", "Reddet")).c_str());
    if (hwnd_ != NULL)
        InvalidateRect(hwnd_, NULL, FALSE);
}

void TranscriptView::apply_theme() {
    if (hwnd_ == NULL || theme_ == nullptr)
        return;
    apply_control_border(hwnd_, theme_->colors.use_sunken_edge);
    if (theme_->ui_font != NULL) {
        if (h_btn_yes_ != NULL)
            SendMessageW(h_btn_yes_, WM_SETFONT, reinterpret_cast<WPARAM>(theme_->ui_font), FALSE);
        if (h_btn_session_ != NULL)
            SendMessageW(h_btn_session_, WM_SETFONT, reinterpret_cast<WPARAM>(theme_->ui_font),
                         FALSE);
        if (h_btn_no_ != NULL)
            SendMessageW(h_btn_no_, WM_SETFONT, reinterpret_cast<WPARAM>(theme_->ui_font), FALSE);
    }
    sync_layout(false);
    InvalidateRect(hwnd_, NULL, FALSE);
}

void TranscriptView::invalidate_running_tools() {
    if (hwnd_ != NULL && IsWindow(hwnd_))
        InvalidateRect(hwnd_, NULL, FALSE);
}

bool TranscriptView::focus_approval_reject() {
    if (model_ == nullptr || !model_->has_pending_approval() || h_btn_no_ == NULL)
        return false;
    if (IsWindowVisible(h_btn_no_)) {
        SetFocus(h_btn_no_);
        return true;
    }
    return false;
}

bool TranscriptView::is_approval_button(HWND h) const {
    return h != NULL && (h == h_btn_yes_ || h == h_btn_session_ || h == h_btn_no_);
}

void TranscriptView::copy_all_or_selected() {
    if (model_ == nullptr || model_->empty())
        return;
    const unsigned long now = static_cast<unsigned long>(GetTickCount());
    if (selected_item_ >= 0 && static_cast<size_t>(selected_item_) < model_->size()) {
        copy_utf8_to_clipboard(hwnd_,
                               model_->item_copy_text(static_cast<size_t>(selected_item_), now));
    } else {
        copy_utf8_to_clipboard(hwnd_, model_->all_copy_text(now));
    }
}

void TranscriptView::sync_layout(bool force_scroll_bottom) {
    if (hwnd_ == NULL || !IsWindow(hwnd_))
        return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int cw = rc.right - rc.left;
    if (cw < 40)
        cw = 40;
    compute_layout(cw, 0);
    update_scrollbar(force_scroll_bottom);
    update_approval_buttons();
    InvalidateRect(hwnd_, NULL, FALSE);
}

void TranscriptView::sync_layout_streaming() {
    if (hwnd_ == NULL || !IsWindow(hwnd_))
        return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int cw = rc.right - rc.left;
    if (cw < 40)
        cw = 40;
    const size_t n = (model_ != nullptr) ? model_->size() : 0;
    size_t from = 0;
    if (cw == last_layout_w_) {
        if (layout_.size() == n && n > 0)
            from = n - 1; // ayni balon buyudu: yalniz son oge yeniden sarilir
        else if (layout_.size() < n)
            from = layout_.size(); // yeni ogeler: eskiler korunur
    }
    compute_layout(cw, from);
    update_scrollbar(false);
    update_approval_buttons();
    InvalidateRect(hwnd_, NULL, FALSE);
}

void TranscriptView::compute_layout(int client_w, size_t from_index) {
    if (model_ == nullptr || theme_ == nullptr || hwnd_ == NULL) {
        layout_.clear();
        total_height_ = 0;
        last_layout_w_ = client_w;
        return;
    }
    const size_t n = model_->size();
    if (from_index > n || from_index > layout_.size() || client_w != last_layout_w_) {
        from_index = 0;
    }
    if (from_index == 0) {
        layout_.clear();
        total_height_ = 0;
    } else {
        layout_.resize(from_index);
    }
    last_layout_w_ = client_w;

    HDC dc = GetDC(hwnd_);
    if (dc == NULL)
        return;

    const int sc_pad = theme_->sc(10);
    const int sc_gap = theme_->sc(8);
    const int sc_tight_gap = theme_->sc(4);
    const int bubble_pad_x = theme_->sc(10);
    const int bubble_pad_y = theme_->sc(7);
    const int ui_lh = font_line_height(dc, theme_->ui_font, theme_->sc(15)) + 2;
    const int mono_lh = font_line_height(dc, theme_->mono_font, theme_->sc(14)) + 2;
    const int btn_h = theme_->sc(24);

    const int avail_w = (client_w > 2 * sc_pad + 60) ? (client_w - 2 * sc_pad) : 60;
    const int user_max_w = (avail_w * 78) / 100;
    const int asst_max_w = (avail_w * 88) / 100;
    const int card_max_w = (avail_w * 92) / 100;

    auto wrap_with_font = [&](HFONT font, const std::string &text, int max_px,
                              int &widest_out) -> std::vector<std::string> {
        HGDIOBJ old = (font != NULL) ? SelectObject(dc, font) : NULL;
        std::function<int(const std::string &)> meas = [dc](const std::string &s) -> int {
            return measure_utf8_px(dc, s);
        };
        std::vector<std::string> lines = wrap_text_measured(text, max_px, meas);
        int wmax = 0;
        for (size_t k = 0; k < lines.size(); ++k) {
            int lw = measure_utf8_px(dc, lines[k]);
            if (lw > wmax)
                wmax = lw;
        }
        if (old != NULL)
            SelectObject(dc, old);
        widest_out = wmax;
        return lines;
    };

    int y = sc_pad;
    if (from_index > 0) {
        const LayoutItem &prev = layout_[from_index - 1];
        y = prev.y_top + prev.height;
    }
    for (size_t i = from_index; i < model_->size(); ++i) {
        const TranscriptItem &it = model_->at(i);
        if (i > 0) {
            const TranscriptItem &prev = model_->at(i - 1);
            bool tight = (it.kind == TranscriptKind::ToolCall &&
                          (prev.kind == TranscriptKind::AssistantMessage ||
                           prev.kind == TranscriptKind::ToolCall));
            y += tight ? sc_tight_gap : sc_gap;
        }

        LayoutItem li;
        li.model_index = i;
        li.y_top = y;
        ZeroMemory(&li.box_rc, sizeof(li.box_rc));
        ZeroMemory(&li.tool_header_rc, sizeof(li.tool_header_rc));

        switch (it.kind) {
        case TranscriptKind::UserMessage: {
            int text_max = user_max_w - 2 * bubble_pad_x;
            if (text_max < 40)
                text_max = 40;
            li.lines = wrap_with_font(theme_->ui_font, it.text, text_max, li.max_line_w);
            if (li.lines.empty())
                li.lines.push_back(std::string());
            int bw = li.max_line_w + 2 * bubble_pad_x + 4;
            int min_bw = theme_->sc(72);
            if (bw < min_bw)
                bw = min_bw;
            if (bw > user_max_w)
                bw = user_max_w;
            int bh = static_cast<int>(li.lines.size()) * ui_lh + 2 * bubble_pad_y;
            li.box_rc.right = client_w - sc_pad;
            li.box_rc.left = li.box_rc.right - bw;
            li.box_rc.top = y;
            li.box_rc.bottom = y + bh;
            li.height = bh;
            break;
        }
        case TranscriptKind::AssistantMessage: {
            int text_max = asst_max_w - 2 * bubble_pad_x;
            if (text_max < 40)
                text_max = 40;
            li.lines = wrap_with_font(theme_->ui_font, it.text, text_max, li.max_line_w);
            if (li.lines.empty())
                li.lines.push_back(std::string());
            int bw = li.max_line_w + 2 * bubble_pad_x + 4;
            int min_bw = theme_->sc(96);
            if (bw < min_bw)
                bw = min_bw;
            if (bw > asst_max_w)
                bw = asst_max_w;
            int bh = static_cast<int>(li.lines.size()) * ui_lh + 2 * bubble_pad_y;
            li.box_rc.left = sc_pad;
            li.box_rc.right = sc_pad + bw;
            li.box_rc.top = y;
            li.box_rc.bottom = y + bh;
            li.height = bh;
            break;
        }
        case TranscriptKind::ToolCall: {
            int bw = asst_max_w;
            int hdr_h = mono_lh + theme_->sc(10);
            li.header_h = hdr_h;
            int total_h = hdr_h;
            if (it.expanded && !it.tool_detail_preview.empty()) {
                int detail_max = bw - 2 * bubble_pad_x;
                if (detail_max < 40)
                    detail_max = 40;
                li.extra_lines =
                    wrap_with_font(theme_->mono_font, it.tool_detail_preview, detail_max,
                                   li.max_line_w);
                if (!li.extra_lines.empty()) {
                    total_h += theme_->sc(6) +
                               static_cast<int>(li.extra_lines.size()) * mono_lh + theme_->sc(6);
                }
            }
            li.box_rc.left = sc_pad;
            li.box_rc.right = sc_pad + bw;
            li.box_rc.top = y;
            li.box_rc.bottom = y + total_h;
            li.tool_header_rc = li.box_rc;
            li.tool_header_rc.bottom = y + hdr_h;
            li.height = total_h;
            break;
        }
        case TranscriptKind::ApprovalCard: {
            if (it.approval_state == ApprovalCardState::Pending) {
                int bw = card_max_w;
                int inner_w = bw - 2 * theme_->sc(12);
                if (inner_w < 60)
                    inner_w = 60;
                int sum_w = inner_w - 2 * theme_->sc(6);
                if (sum_w < 40)
                    sum_w = 40;
                li.lines = wrap_with_font(theme_->mono_font, it.approval_summary, sum_w,
                                          li.max_line_w);
                if (li.lines.empty())
                    li.lines.push_back(std::string());
                li.summary_box_h =
                    static_cast<int>(li.lines.size()) * mono_lh + 2 * theme_->sc(5);

                if (!it.approval_reason.empty()) {
                    int dummy = 0;
                    li.extra_lines = wrap_with_font(
                        theme_->ui_font,
                        std::string(L("Reason: ", "Neden: ")) + it.approval_reason, inner_w,
                        dummy);
                }
                int h_card = theme_->sc(10) + ui_lh + theme_->sc(6) + li.summary_box_h +
                             theme_->sc(6);
                if (!li.extra_lines.empty()) {
                    h_card += static_cast<int>(li.extra_lines.size()) * ui_lh + theme_->sc(8);
                }
                h_card += btn_h + theme_->sc(10);

                li.box_rc.left = sc_pad;
                li.box_rc.right = sc_pad + bw;
                li.box_rc.top = y;
                li.box_rc.bottom = y + h_card;
                li.height = h_card;
            } else {
                std::string line = format_approval_resolved_line(it);
                int text_max = asst_max_w - 2 * bubble_pad_x;
                if (text_max < 40)
                    text_max = 40;
                li.lines = wrap_with_font(theme_->ui_font, line, text_max, li.max_line_w);
                int bh = static_cast<int>(li.lines.size()) * ui_lh + 2 * theme_->sc(5);
                li.box_rc.left = sc_pad;
                li.box_rc.right = sc_pad + asst_max_w;
                li.box_rc.top = y;
                li.box_rc.bottom = y + bh;
                li.height = bh;
            }
            break;
        }
        case TranscriptKind::Notice:
        case TranscriptKind::Warning:
        case TranscriptKind::Error: {
            int text_max = asst_max_w - 2 * bubble_pad_x;
            if (text_max < 40)
                text_max = 40;
            li.lines = wrap_with_font(theme_->ui_font, it.text, text_max, li.max_line_w);
            if (li.lines.empty())
                li.lines.push_back(std::string());
            int bw = li.max_line_w + 2 * bubble_pad_x + 4;
            if (bw > asst_max_w)
                bw = asst_max_w;
            if (bw < theme_->sc(120))
                bw = theme_->sc(120);
            int bh = static_cast<int>(li.lines.size()) * ui_lh + 2 * theme_->sc(5);
            li.box_rc.left = sc_pad;
            li.box_rc.right = sc_pad + bw;
            li.box_rc.top = y;
            li.box_rc.bottom = y + bh;
            li.height = bh;
            break;
        }
        }

        y += li.height;
        layout_.push_back(li);
    }

    total_height_ = y + sc_pad;
    ReleaseDC(hwnd_, dc);
}

void TranscriptView::update_scrollbar(bool force_bottom) {
    if (hwnd_ == NULL)
        return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int ch = rc.bottom - rc.top;
    if (ch < 1)
        ch = 1;

    int max_scroll = (total_height_ > ch) ? (total_height_ - ch) : 0;
    if (force_bottom) {
        auto_scroll_ = true;
        scroll_y_ = max_scroll;
    } else if (auto_scroll_) {
        scroll_y_ = max_scroll;
    } else {
        if (scroll_y_ > max_scroll)
            scroll_y_ = max_scroll;
        if (scroll_y_ < 0)
            scroll_y_ = 0;
    }

    SCROLLINFO si;
    ZeroMemory(&si, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = (total_height_ > 0) ? (total_height_ - 1) : 0;
    si.nPage = static_cast<UINT>(ch);
    si.nPos = scroll_y_;
    SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
}

void TranscriptView::set_scroll_pos(int new_pos) {
    if (hwnd_ == NULL)
        return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int ch = rc.bottom - rc.top;
    int max_scroll = (total_height_ > ch) ? (total_height_ - ch) : 0;
    if (new_pos < 0)
        new_pos = 0;
    if (new_pos > max_scroll)
        new_pos = max_scroll;
    if (new_pos == scroll_y_)
        return;
    scroll_y_ = new_pos;
    // Kullanici en alta 16 px icinde degilse otomatik asagi cekme durur.
    auto_scroll_ = (max_scroll - scroll_y_) <= 16;

    SCROLLINFO si;
    ZeroMemory(&si, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_POS;
    si.nPos = scroll_y_;
    SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
    update_approval_buttons();
    InvalidateRect(hwnd_, NULL, FALSE);
}

void TranscriptView::update_approval_buttons() {
    if (h_btn_yes_ == NULL || h_btn_session_ == NULL || h_btn_no_ == NULL || theme_ == nullptr)
        return;

    size_t pending_idx = (model_ != nullptr) ? model_->pending_approval_index() : std::string::npos;
    const LayoutItem *card = nullptr;
    if (pending_idx != std::string::npos) {
        for (size_t i = 0; i < layout_.size(); ++i) {
            if (layout_[i].model_index == pending_idx) {
                card = &layout_[i];
                break;
            }
        }
    }

    if (card == nullptr) {
        ShowWindow(h_btn_yes_, SW_HIDE);
        ShowWindow(h_btn_session_, SW_HIDE);
        ShowWindow(h_btn_no_, SW_HIDE);
        return;
    }

    RECT client_rc;
    GetClientRect(hwnd_, &client_rc);
    const int btn_h = theme_->sc(24);
    const int btn_y = (card->box_rc.bottom - theme_->sc(10) - btn_h) - scroll_y_;
    const int pad_x = theme_->sc(12);
    const int gap = theme_->sc(6);
    const int bx = card->box_rc.left + pad_x;
    const int w_yes = theme_->sc(76);
    const int w_sess = theme_->sc(102);
    const int w_no = theme_->sc(76);

    bool in_view = (btn_y + btn_h > 0 && btn_y < client_rc.bottom);
    MoveWindow(h_btn_yes_, bx, btn_y, w_yes, btn_h, FALSE);
    MoveWindow(h_btn_session_, bx + w_yes + gap, btn_y, w_sess, btn_h, FALSE);
    MoveWindow(h_btn_no_, bx + w_yes + gap + w_sess + gap, btn_y, w_no, btn_h, FALSE);

    int cmd = in_view ? SW_SHOW : SW_HIDE;
    ShowWindow(h_btn_yes_, cmd);
    ShowWindow(h_btn_session_, cmd);
    ShowWindow(h_btn_no_, cmd);
}

void TranscriptView::draw_item(HDC dc, const LayoutItem &li, int scroll_y, unsigned long now_ms) {
    if (model_ == nullptr || theme_ == nullptr || li.model_index >= model_->size())
        return;
    const TranscriptItem &it = model_->at(li.model_index);
    const ThemeColors &col = theme_->colors;

    RECT r = li.box_rc;
    OffsetRect(&r, 0, -scroll_y);

    const int pad_x = theme_->sc(10);
    const int pad_y = theme_->sc(7);
    const int ui_lh = font_line_height(dc, theme_->ui_font, theme_->sc(15)) + 2;
    const int mono_lh = font_line_height(dc, theme_->mono_font, theme_->sc(14)) + 2;

    SetBkMode(dc, TRANSPARENT);

    // r19-U03: görünmeyen satırı DrawTextW'ye gönderme (tam yeniden sarma yerine
    // satır düzeyi kırpma; 50 KB onay/uzun balonda GDI yükü düşer).
    auto line_on = [this](int y, int lh) -> bool { return y + lh > 0 && y < view_h_; };

    switch (it.kind) {
    case TranscriptKind::UserMessage:
    case TranscriptKind::AssistantMessage: {
        FillRect(dc, &r, theme_->content_bg_brush);
        draw_box_border(dc, r, col.content_border, col.use_sunken_edge);
        HGDIOBJ old_f = SelectObject(dc, theme_->ui_font);
        int ty = r.top + pad_y;
        int tw = (r.right - r.left) - 2 * pad_x;
        for (size_t k = 0; k < li.lines.size(); ++k) {
            if (line_on(ty, ui_lh))
                draw_line_w(dc, r.left + pad_x, ty, tw, ui_lh, li.lines[k], col.content_text,
                            DT_LEFT | DT_NOPREFIX | DT_SINGLELINE);
            ty += ui_lh;
        }
        SelectObject(dc, old_f);
        break;
    }
    case TranscriptKind::ToolCall: {
        FillRect(dc, &r, theme_->tool_bg_brush);
        draw_box_border(dc, r, col.tool_border, col.use_sunken_edge);

        HGDIOBJ old_f = SelectObject(dc, theme_->mono_font);
        // Rozet: glif (GDI) + sure metni. Glif icin XP fontlarina guvenilmez.
        const std::string badge_text = format_tool_badge_text(it, now_ms);
        std::string title = it.tool_name;
        if (!it.tool_summary.empty()) {
            title += " ";
            title += it.tool_summary;
        }
        const int glyph_size = theme_->sc(9);
        const int glyph_gap = theme_->sc(8);
        const int glyph_area = glyph_size + glyph_gap;
        int badge_w = glyph_area + measure_utf8_px(dc, badge_text) + theme_->sc(8);
        int total_inner = (r.right - r.left) - 2 * pad_x;
        if (badge_w > total_inner / 2)
            badge_w = total_inner / 2;
        const int tri_space = theme_->sc(13);
        int title_w = total_inner - tri_space - badge_w - theme_->sc(6);
        if (title_w < 20)
            title_w = 20;

        int hdr_cy = r.top + li.header_h / 2;
        draw_disclosure_triangle(dc, r.left + pad_x, hdr_cy, it.expanded, col.content_text);
        int hdr_ty = r.top + (li.header_h - mono_lh) / 2;
        draw_line_w(dc, r.left + pad_x + tri_space, hdr_ty, title_w, mono_lh, title,
                    col.content_text, DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX | DT_SINGLELINE);

        COLORREF badge_col = col.muted_text;
        if (it.tool_status == ToolStatus::Success)
            badge_col = col.tool_ok_text;
        else if (it.tool_status == ToolStatus::Error)
            badge_col = col.error_text;
        const int badge_left = r.right - pad_x - badge_w;
        if (badge_w > glyph_area + theme_->sc(8)) {
            draw_status_glyph(dc, badge_left + theme_->sc(1), hdr_cy, glyph_size,
                              tool_badge_glyph(it), badge_col);
            draw_line_w(dc, badge_left + glyph_area, hdr_ty, badge_w - glyph_area, mono_lh,
                        badge_text, badge_col,
                        DT_RIGHT | DT_END_ELLIPSIS | DT_NOPREFIX | DT_SINGLELINE);
        }

        if (it.expanded && !li.extra_lines.empty()) {
            // Ayirici cizgi
            int div_y = r.top + li.header_h;
            RECT div_rc = {r.left + 2, div_y, r.right - 2, div_y + 1};
            HBRUSH div_br = CreateSolidBrush(col.tool_border);
            if (div_br != NULL) {
                FillRect(dc, &div_rc, div_br);
                DeleteObject(div_br);
            }
            int dy = div_y + theme_->sc(5);
            for (size_t k = 0; k < li.extra_lines.size(); ++k) {
                if (line_on(dy, mono_lh))
                    draw_line_w(dc, r.left + pad_x, dy, total_inner, mono_lh, li.extra_lines[k],
                                col.content_text,
                                DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX | DT_SINGLELINE);
                dy += mono_lh;
            }
        }
        SelectObject(dc, old_f);
        break;
    }
    case TranscriptKind::ApprovalCard: {
        if (it.approval_state == ApprovalCardState::Pending) {
            FillRect(dc, &r, theme_->content_bg_brush);
            draw_thick_border(dc, r, col.approval_border, 2);

            const int inner_pad = theme_->sc(12);
            const int inner_w = (r.right - r.left) - 2 * inner_pad;
            int cy = r.top + theme_->sc(10);

            // Kalin baslik: "Onay gerekiyor — <arac>"
            HGDIOBJ old_f = SelectObject(dc, theme_->ui_bold_font);
            std::string heading =
                std::string(L("Approval required \xE2\x80\x94 ", "Onay gerekiyor \xE2\x80\x94 ")) +
                it.approval_tool;
            draw_line_w(dc, r.left + inner_pad, cy, inner_w, ui_lh, heading, col.approval_border,
                        DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX | DT_SINGLELINE);
            cy += ui_lh + theme_->sc(6);

            // Monospace ozet kutusu
            RECT sum_rc = {r.left + inner_pad, cy, r.right - inner_pad, cy + li.summary_box_h};
            FillRect(dc, &sum_rc, theme_->tool_bg_brush);
            draw_box_border(dc, sum_rc, col.tool_border, false);

            SelectObject(dc, theme_->mono_font);
            int sy = sum_rc.top + theme_->sc(5);
            int sw = (sum_rc.right - sum_rc.left) - 2 * theme_->sc(6);
            for (size_t k = 0; k < li.lines.size(); ++k) {
                if (line_on(sy, mono_lh))
                    draw_line_w(dc, sum_rc.left + theme_->sc(6), sy, sw, mono_lh, li.lines[k],
                                col.content_text, DT_LEFT | DT_NOPREFIX | DT_SINGLELINE);
                sy += mono_lh;
            }
            cy = sum_rc.bottom + theme_->sc(6);

            // Neden satiri
            if (!li.extra_lines.empty()) {
                SelectObject(dc, theme_->ui_font);
                for (size_t k = 0; k < li.extra_lines.size(); ++k) {
                    if (line_on(cy, ui_lh))
                        draw_line_w(dc, r.left + inner_pad, cy, inner_w, ui_lh, li.extra_lines[k],
                                    col.content_text, DT_LEFT | DT_NOPREFIX | DT_SINGLELINE);
                    cy += ui_lh;
                }
            }
            SelectObject(dc, old_f);
        } else {
            FillRect(dc, &r, theme_->content_bg_brush);
            draw_box_border(dc, r, col.content_border, col.use_sunken_edge);
            HGDIOBJ old_f = SelectObject(dc, theme_->ui_font);
            COLORREF tc = (it.approval_state == ApprovalCardState::Rejected) ? col.error_text
                                                                             : col.tool_ok_text;
            int ty = r.top + theme_->sc(5);
            int tw = (r.right - r.left) - 2 * pad_x;
            for (size_t k = 0; k < li.lines.size(); ++k) {
                if (line_on(ty, ui_lh))
                    draw_line_w(dc, r.left + pad_x, ty, tw, ui_lh, li.lines[k], tc,
                                DT_LEFT | DT_NOPREFIX | DT_SINGLELINE);
                ty += ui_lh;
            }
            SelectObject(dc, old_f);
        }
        break;
    }
    case TranscriptKind::Notice:
    case TranscriptKind::Warning:
    case TranscriptKind::Error: {
        FillRect(dc, &r, theme_->content_bg_brush);
        draw_box_border(dc, r, col.content_border, col.use_sunken_edge);
        HGDIOBJ old_f = SelectObject(dc, theme_->ui_font);
        COLORREF tc = col.muted_text;
        if (it.kind == TranscriptKind::Error)
            tc = col.error_text;
        else if (it.kind == TranscriptKind::Warning)
            tc = col.warn_text;
        int ty = r.top + theme_->sc(5);
        int tw = (r.right - r.left) - 2 * pad_x;
        for (size_t k = 0; k < li.lines.size(); ++k) {
            if (line_on(ty, ui_lh))
                draw_line_w(dc, r.left + pad_x, ty, tw, ui_lh, li.lines[k], tc,
                            DT_LEFT | DT_NOPREFIX | DT_SINGLELINE);
            ty += ui_lh;
        }
        SelectObject(dc, old_f);
        break;
    }
    }
}

void TranscriptView::paint(HDC hdc) {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0 || theme_ == nullptr)
        return;

    HDC mem_dc = CreateCompatibleDC(hdc);
    HBITMAP bmp = (mem_dc != NULL) ? CreateCompatibleBitmap(hdc, cw, ch) : NULL;
    HDC draw_dc = hdc;
    HGDIOBJ old_bmp = NULL;
    if (mem_dc != NULL && bmp != NULL) {
        old_bmp = SelectObject(mem_dc, bmp);
        draw_dc = mem_dc;
    }

    FillRect(draw_dc, &rc, theme_->window_bg_brush);
    view_h_ = ch;

    const unsigned long now_ms = static_cast<unsigned long>(GetTickCount());
    if (model_ != nullptr && model_->empty()) {
        // Bos oturumda ince hosgeldin ipucu
        SetBkMode(draw_dc, TRANSPARENT);
        HGDIOBJ old_f = SelectObject(draw_dc, theme_->ui_font);
        std::wstring hint = utf8_to_utf16(L(
            "Type below to start chatting, or try the /help command.",
            "Sohbete ba\xC5\x9Flamak i\xC3\xA7in a\xC5\x9F" "a\xC4\x9F\xC4\xB1ya yaz\xC4\xB1n "
            "veya /help komutunu deneyin."));
        SetTextColor(draw_dc, theme_->colors.label_text);
        RECT hr = rc;
        InflateRect(&hr, -theme_->sc(16), -theme_->sc(16));
        DrawTextW(draw_dc, hint.c_str(), static_cast<int>(hint.size()), &hr,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(draw_dc, old_f);
    } else {
        for (size_t i = 0; i < layout_.size(); ++i) {
            const LayoutItem &li = layout_[i];
            int top_vis = li.box_rc.top - scroll_y_;
            int bot_vis = li.box_rc.bottom - scroll_y_;
            if (bot_vis < 0 || top_vis > ch)
                continue;
            draw_item(draw_dc, li, scroll_y_, now_ms);
        }
    }

    if (draw_dc == mem_dc) {
        BitBlt(hdc, 0, 0, cw, ch, mem_dc, 0, 0, SRCCOPY);
        SelectObject(mem_dc, old_bmp);
    }
    if (bmp != NULL)
        DeleteObject(bmp);
    if (mem_dc != NULL)
        DeleteDC(mem_dc);
}

int TranscriptView::hit_test_item(int client_x, int client_y) const {
    const int content_y = client_y + scroll_y_;
    for (size_t i = 0; i < layout_.size(); ++i) {
        const RECT &b = layout_[i].box_rc;
        if (client_x >= b.left && client_x <= b.right && content_y >= b.top &&
            content_y <= b.bottom) {
            return static_cast<int>(layout_[i].model_index);
        }
    }
    return -1;
}

bool TranscriptView::hit_test_tool_header(int client_x, int client_y,
                                          size_t &model_index_out) const {
    if (model_ == nullptr)
        return false;
    const int content_y = client_y + scroll_y_;
    for (size_t i = 0; i < layout_.size(); ++i) {
        const LayoutItem &li = layout_[i];
        if (li.model_index >= model_->size())
            continue;
        if (model_->at(li.model_index).kind != TranscriptKind::ToolCall)
            continue;
        const RECT &hr = li.tool_header_rc;
        if (client_x >= hr.left && client_x <= hr.right && content_y >= hr.top &&
            content_y <= hr.bottom) {
            model_index_out = li.model_index;
            return true;
        }
    }
    return false;
}

void TranscriptView::show_context_menu(int screen_x, int screen_y, int client_x, int client_y) {
    if (model_ == nullptr)
        return;
    int hit = hit_test_item(client_x, client_y);
    selected_item_ = hit;

    HMENU menu = CreatePopupMenu();
    if (menu == NULL)
        return;
    std::wstring w_copy = utf8_to_utf16(L("Copy", "Kopyala"));
    std::wstring w_all = utf8_to_utf16(L("Copy all", "T\xC3\xBCm\xC3\xBCn\xC3\xBC kopyala"));
    AppendMenuW(menu, MF_STRING | (hit >= 0 ? MF_ENABLED : MF_GRAYED), ID_CTX_COPY_ITEM,
                w_copy.c_str());
    AppendMenuW(menu, MF_STRING | (!model_->empty() ? MF_ENABLED : MF_GRAYED), ID_CTX_COPY_ALL,
                w_all.c_str());

    UINT cmd = static_cast<UINT>(TrackPopupMenu(
        menu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_RIGHTBUTTON, screen_x, screen_y,
        0, hwnd_, NULL));
    DestroyMenu(menu);

    const unsigned long now = static_cast<unsigned long>(GetTickCount());
    if (cmd == ID_CTX_COPY_ITEM && hit >= 0 && static_cast<size_t>(hit) < model_->size()) {
        copy_utf8_to_clipboard(hwnd_, model_->item_copy_text(static_cast<size_t>(hit), now));
    } else if (cmd == ID_CTX_COPY_ALL && !model_->empty()) {
        copy_utf8_to_clipboard(hwnd_, model_->all_copy_text(now));
    }
}

LRESULT CALLBACK TranscriptView::wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TranscriptView *self = reinterpret_cast<TranscriptView *>(
        static_cast<LONG_PTR>(GetWindowLongW(hwnd, GWL_USERDATA)));
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
        self = static_cast<TranscriptView *>(cs->lpCreateParams);
        if (self != nullptr) {
            self->hwnd_ = hwnd;
            SetWindowLongW(hwnd, GWL_USERDATA,
                           static_cast<LONG>(reinterpret_cast<LONG_PTR>(self)));
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self == nullptr)
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->handle_message(msg, wParam, lParam);
}

LRESULT TranscriptView::handle_message(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1; // cift tamponlu WM_PAINT arka plani tam boyar (titreme yok)

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd_, &ps);
        if (hdc != NULL)
            paint(hdc);
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_SIZE: {
        int cw = LOWORD(lParam);
        if (cw > 0 && cw != last_layout_w_)
            compute_layout(cw);
        update_scrollbar(false);
        update_approval_buttons();
        InvalidateRect(hwnd_, NULL, FALSE);
        return 0;
    }

    case WM_VSCROLL: {
        SCROLLINFO si;
        ZeroMemory(&si, sizeof(si));
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL;
        GetScrollInfo(hwnd_, SB_VERT, &si);
        int pos = si.nPos;
        const int line_step = (theme_ != nullptr) ? theme_->sc(24) : 24;
        switch (LOWORD(wParam)) {
        case SB_TOP:
            pos = si.nMin;
            break;
        case SB_BOTTOM:
            pos = si.nMax;
            break;
        case SB_LINEUP:
            pos -= line_step;
            break;
        case SB_LINEDOWN:
            pos += line_step;
            break;
        case SB_PAGEUP:
            pos -= static_cast<int>(si.nPage);
            break;
        case SB_PAGEDOWN:
            pos += static_cast<int>(si.nPage);
            break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            pos = si.nTrackPos;
            break;
        default:
            break;
        }
        set_scroll_pos(pos);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        short delta = static_cast<short>(HIWORD(wParam));
        const int step = (theme_ != nullptr) ? theme_->sc(48) : 48;
        int move = -(static_cast<int>(delta) * step) / WHEEL_DELTA;
        if (move == 0 && delta != 0)
            move = (delta > 0) ? -step : step;
        set_scroll_pos(scroll_y_ + move);
        return 0;
    }

    case WM_KEYDOWN: {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        int page = (rc.bottom - rc.top) - 24;
        if (page < 40)
            page = 40;
        const int step = (theme_ != nullptr) ? theme_->sc(24) : 24;
        switch (wParam) {
        case VK_UP:
            set_scroll_pos(scroll_y_ - step);
            return 0;
        case VK_DOWN:
            set_scroll_pos(scroll_y_ + step);
            return 0;
        case VK_PRIOR:
            set_scroll_pos(scroll_y_ - page);
            return 0;
        case VK_NEXT:
            set_scroll_pos(scroll_y_ + page);
            return 0;
        case VK_HOME:
            set_scroll_pos(0);
            return 0;
        case VK_END:
            set_scroll_pos(total_height_);
            return 0;
        default:
            break;
        }
        break;
    }

    case WM_LBUTTONUP: {
        int x = static_cast<short>(LOWORD(lParam));
        int y = static_cast<short>(HIWORD(lParam));
        SetFocus(hwnd_);
        size_t tool_idx = 0;
        if (hit_test_tool_header(x, y, tool_idx) && model_ != nullptr) {
            if (model_->toggle_tool_expanded(tool_idx)) {
                selected_item_ = static_cast<int>(tool_idx);
                sync_layout(false);
            }
            return 0;
        }
        selected_item_ = hit_test_item(x, y);
        return 0;
    }

    case WM_RBUTTONUP: {
        int x = static_cast<short>(LOWORD(lParam));
        int y = static_cast<short>(HIWORD(lParam));
        POINT pt = {x, y};
        ClientToScreen(hwnd_, &pt);
        show_context_menu(pt.x, pt.y, x, y);
        return 0;
    }

    case WM_CONTEXTMENU: {
        // Klavyeden Shift+F10 / Menu tusu gelirse lParam == -1
        if (lParam == static_cast<LPARAM>(-1)) {
            RECT rc;
            GetWindowRect(hwnd_, &rc);
            show_context_menu(rc.left + 16, rc.top + 16, 16, 16);
            return 0;
        }
        return 0;
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if (code == BN_CLICKED && on_approval_ && model_ != nullptr) {
            unsigned long gen = model_->pending_approval_gen();
            if (id == ID_TV_APPR_YES) {
                on_approval_(gen, ApprovalAnswer::Yes);
                return 0;
            }
            if (id == ID_TV_APPR_SESSION) {
                on_approval_(gen, ApprovalAnswer::Session);
                return 0;
            }
            if (id == ID_TV_APPR_NO) {
                on_approval_(gen, ApprovalAnswer::No);
                return 0;
            }
        }
        break;
    }

    case WM_DESTROY:
        SetWindowLongW(hwnd_, GWL_USERDATA, 0);
        hwnd_ = NULL;
        h_btn_yes_ = NULL;
        h_btn_session_ = NULL;
        h_btn_no_ = NULL;
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

} // namespace rasat
