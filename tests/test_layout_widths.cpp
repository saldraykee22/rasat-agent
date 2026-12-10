// Rasat Agent — GUI genislik hesaplari (v1x-ux) birim testleri.
// Saf mantik (src/gui/layout_widths.h): pencere acilmaz, olcum cagirana ait
// piksel degerleri testten verilir. Kapsam: durum cubugu bolmeleri (genis
// pencerede olculen genislik korunur, dar pencerede p0 tabani + p1/p2 sirasi
// kirpilir, p2 en son), combo kutu ve acilir liste genisligi kisitlari.
#include <cstdio>

#include "gui/layout_widths.h"

static int g_pass = 0;
static int g_fail = 0;

static void check_impl(const char *file, int line, const char *expr, bool ok) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
    }
}

#define CHECK(cond) check_impl(__FILE__, __LINE__, #cond, (cond))

static void test_status_wide_window() {
    // XP VM senaryosu: ~880px pencere, "reasoning: default" olculen p2 = 168'den buyuk.
    const rasat::StatusPartWidths r = rasat::compute_status_part_widths(
        /*client_w=*/880, /*min0=*/120, /*want1=*/210, /*min1=*/70, /*want2=*/235, /*min2=*/120);
    CHECK(r.p2 == 235); // olculen metin tam sigar (eski sabit 168 kirpiyordu)
    CHECK(r.p1 == 210);
    CHECK(r.p0 == 880 - 210 - 235);
    CHECK(r.p0 + r.p1 + r.p2 == 880);
}

static void test_status_narrow_window_shrinks_p1_first() {
    // Toplam want + min0 client'i asar: eksik once p1'den alinir, p2 korunur.
    const rasat::StatusPartWidths r = rasat::compute_status_part_widths(
        /*client_w=*/480, /*min0=*/120, /*want1=*/210, /*min1=*/70, /*want2=*/235, /*min2=*/120);
    CHECK(r.p0 == 120);
    CHECK(r.p2 == 235);
    CHECK(r.p1 == 480 - 120 - 235);
    CHECK(r.p0 + r.p1 + r.p2 == 480);
}

static void test_status_tiny_window_mins() {
    // Alan tum tabanlardan kucuk: bolumler tabanlarinda kalir (toplam tasma kabul).
    const rasat::StatusPartWidths r = rasat::compute_status_part_widths(
        /*client_w=*/200, /*min0=*/120, /*want1=*/210, /*min1=*/70, /*want2=*/235, /*min2=*/120);
    CHECK(r.p0 == 120);
    CHECK(r.p1 == 70);
    CHECK(r.p2 == 120);
}

static void test_status_want_below_min_uses_min() {
    const rasat::StatusPartWidths r = rasat::compute_status_part_widths(
        /*client_w=*/800, /*min0=*/120, /*want1=*/10, /*min1=*/70, /*want2=*/0, /*min2=*/120);
    CHECK(r.p1 == 70);
    CHECK(r.p2 == 120);
    CHECK(r.p0 == 800 - 70 - 120);
}

static void test_status_zero_client() {
    const rasat::StatusPartWidths r = rasat::compute_status_part_widths(
        /*client_w=*/0, /*min0=*/120, /*want1=*/210, /*min1=*/70, /*want2=*/235, /*min2=*/120);
    CHECK(r.p0 == 120);
    CHECK(r.p1 == 70);
    CHECK(r.p2 == 120);
}

static void test_combo_widths() {
    // Kutu: istenen en az taban, en cok tavan.
    CHECK(rasat::compute_combo_box_width(50, 112, 400) == 112);
    CHECK(rasat::compute_combo_box_width(260, 112, 400) == 260);
    CHECK(rasat::compute_combo_box_width(500, 112, 400) == 400);
    CHECK(rasat::compute_combo_box_width(260, 112, 80) == 112); // tavan tabanin altindaysa taban
    // Acilir liste: kutudan dar degil, en uzun metin + pay kadar.
    CHECK(rasat::compute_combo_drop_width(200, 260, 24) == 284);
    CHECK(rasat::compute_combo_drop_width(200, 120, 24) == 200);
    CHECK(rasat::compute_combo_drop_width(200, 176, 24) == 200);
}

int main() {
    test_status_wide_window();
    test_status_narrow_window_shrinks_p1_first();
    test_status_tiny_window_mins();
    test_status_want_below_min_uses_min();
    test_status_zero_client();
    test_combo_widths();
    std::printf("%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
