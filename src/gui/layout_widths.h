// Rasat Agent — GUI genislik hesaplarinin saf mantigi (v1x-ux).
// PLATFORMDAN BAGIMSIZ: <windows.h> icermez; olcum (GetTextExtentPoint32W)
// cagirana aittir, burada yalniz piksel degerlerinden bolme/kenar hesabı var.
#ifndef RASAT_GUI_LAYOUT_WIDTHS_H
#define RASAT_GUI_LAYOUT_WIDTHS_H

namespace rasat {

// Durum cubugu bolmeleri: p1/p2 once olculen metin genisligini (want) alir,
// p0 kalan alani kullanir. Alan yetmezse p0 tabanina (min0) inilir; acik
// p1'den (min1'e kadar), sonra p2'den (min2'ye kadar) alinir — boylece
// "reasoning: ..." bolmesi (p2) en son kirpilir.
struct StatusPartWidths {
    int p0 = 0;
    int p1 = 0;
    int p2 = 0;
};

inline StatusPartWidths compute_status_part_widths(int client_w, int min0, int want1, int min1,
                                                   int want2, int min2) {
    StatusPartWidths r;
    r.p2 = want2 > min2 ? want2 : min2;
    r.p1 = want1 > min1 ? want1 : min1;
    if (client_w < 0)
        client_w = 0;
    int rem = client_w - r.p1 - r.p2;
    if (rem >= min0) {
        r.p0 = rem;
        return r;
    }
    r.p0 = min0;
    int deficit = min0 - rem;
    int take = deficit < (r.p1 - min1) ? deficit : (r.p1 - min1);
    if (take > 0) {
        r.p1 -= take;
        deficit -= take;
    }
    take = deficit < (r.p2 - min2) ? deficit : (r.p2 - min2);
    if (take > 0) {
        r.p2 -= take;
        deficit -= take;
    }
    (void)deficit; // alan min0+min1+min2'den de darsa bolumler tabanda kalir
    return r;
}

// Model combobox kutu genisligi: istenen olcum, [min_px, max_px] araligina sikistirilir.
inline int compute_combo_box_width(int want_px, int min_px, int max_px) {
    if (max_px < min_px)
        max_px = min_px;
    if (want_px < min_px)
        return min_px;
    return want_px > max_px ? max_px : want_px;
}

// Acilir liste genisligi: kutudan dar olamaz; en uzun metin + pay kadar acilir.
inline int compute_combo_drop_width(int box_px, int longest_text_px, int pad_px) {
    const int want = longest_text_px + pad_px;
    return want > box_px ? want : box_px;
}

} // namespace rasat

#endif
