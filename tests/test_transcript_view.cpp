// Rasat Agent — TranscriptView artimli yerlesim birim testleri (v0.1).
// r19-U03: akista her SSE parcasinda tum transcript yeniden sarilmamali, ama
// artimli sarma TAM sarmayla ayni yerlesimi/yuksekligi uretmeli.
// Pencere yalniz kendi surecimizde ve gizli olusturulur (masaustu girdisi yok).
#include <windows.h>

#include <cstdio>
#include <string>

#include "gui/theme.h"
#include "gui/transcript_model.h"
#include "gui/transcript_view.h"

namespace {

int g_pass = 0;
int g_fail = 0;

void check_impl(const char *file, int line, const char *expr, bool ok) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
    }
}

#define CHECK(cond) check_impl(__FILE__, __LINE__, #cond, (cond))
#define CHECK_INT(got, want)                                                                       \
    check_impl(__FILE__, __LINE__, #got " == " #want,                                              \
               static_cast<long long>(got) == static_cast<long long>(want))

// Uzun, sarmayi zorlayan balonlar ureten model.
void fill_model(rasat::TranscriptModel &model, int pairs) {
    for (int i = 0; i < pairs; ++i) {
        const std::string n = std::to_string(i);
        model.add_user_message("Soru " + n + ": build klasorunu listele ve sonucu kisaca ozetle, "
                                         "uzun satir sarma davranisini da kontrol et.");
        model.append_assistant_stream("Cevap " + n +
                                      ": build altinda rasat.exe, obj, verify ve tests klasorleri "
                                      "var; toplam boyut kucuk, sarma tek kelime sinirinda.");
        model.finalize_assistant_stream();
    }
}

void test_streaming_layout_matches_full() {
    HINSTANCE hinst = GetModuleHandleW(NULL);
    HWND parent = CreateWindowExW(0, L"STATIC", L"tv-test", WS_OVERLAPPEDWINDOW, 0, 0, 700, 520,
                                  NULL, NULL, hinst, NULL);
    CHECK(parent != NULL);
    if (parent == NULL)
        return;

    rasat::ThemeGdi theme;
    theme.init(96, rasat::UiTheme::Teal);

    rasat::TranscriptModel model;
    fill_model(model, 6);

    rasat::TranscriptView view;
    CHECK(view.create(parent, hinst, 9001, &model, &theme));
    if (view.hwnd() == NULL) {
        theme.destroy();
        DestroyWindow(parent);
        return;
    }
    MoveWindow(view.hwnd(), 0, 0, 600, 400, FALSE);

    // Tam yerlesim referansi.
    view.sync_layout(false);
    const int full_h = view.content_height();
    const size_t full_n = view.layout_count();
    CHECK(full_h > 0);
    CHECK_INT(full_n, model.size());

    // Akis: 300 parca, her parcada yalniz artimli sarma.
    const std::string chunk = " akis parcasi kelime kelime ";
    for (int i = 0; i < 300; ++i) {
        model.append_assistant_stream(chunk);
        view.sync_layout_streaming();
    }
    model.finalize_assistant_stream();
    view.sync_layout_streaming();

    const int inc_h = view.content_height();
    const size_t inc_n = view.layout_count();
    CHECK_INT(inc_n, model.size());

    // Ayni model icin tam sarma: yukseklik ve oge sayisi birebir ayni olmali.
    view.sync_layout(false);
    const int full2_h = view.content_height();
    const size_t full2_n = view.layout_count();
    CHECK_INT(full2_n, model.size());
    CHECK_INT(inc_h, full2_h);
    CHECK_INT(inc_n, full2_n);
    CHECK_INT(inc_h, view.content_height());

    // Metin buyudukce yukseklik artmali (artimli sarma gercekten sardi).
    CHECK(full2_h > full_h);

    // Genislik degisirse artimli yol tam sarmaya duser; sonuc yine birebir.
    MoveWindow(view.hwnd(), 0, 0, 320, 400, FALSE);
    view.sync_layout_streaming();
    const int narrow_inc = view.content_height();
    const size_t narrow_n = view.layout_count();
    view.sync_layout(false);
    CHECK_INT(narrow_inc, view.content_height());
    CHECK_INT(narrow_n, view.layout_count());
    CHECK(view.content_height() > 0);

    // Model kuculunce (temizle + tek oge) artimli yol bozulmaz.
    model.clear();
    model.add_user_message("tek oge");
    view.sync_layout_streaming();
    CHECK_INT(view.layout_count(), model.size());
    view.sync_layout(false);
    CHECK_INT(view.layout_count(), model.size());

    view.destroy();
    theme.destroy();
    DestroyWindow(parent);
}

} // namespace

int main() {
    test_streaming_layout_matches_full();
    std::printf("SONUC: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
