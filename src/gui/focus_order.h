// Rasat Agent — Tab/Shift+Tab odak sırası (v0.1).
// PLATFORMDAN BAĞIMSIZ: <windows.h> içermez; GUI ve birim testi aynı mantığı kullanır.
// Sıra listesini çağıran verir (yalnız görünür/etkin WS_TABSTOP denetimleri).
#ifndef RASAT_GUI_FOCUS_ORDER_H
#define RASAT_GUI_FOCUS_ORDER_H

#include <cstddef>
#include <vector>

namespace rasat {

// usable[i] true ise i konumundaki denetim odak alabilir (görünür + etkin).
// current: mevcut konum; -1 ya da liste dışı ise yön yönündeki ilk/son denetim.
// delta: +1 sonraki (Tab), -1 önceki (Shift+Tab).
// Dönüş: sıradaki konum; -1 ise odaklanabilir denetim yok (odak değişmez).
inline int focus_step(const std::vector<bool> &usable, int current, int delta) {
    const int n = static_cast<int>(usable.size());
    if (n <= 0 || delta == 0)
        return -1;
    const int step = (delta > 0) ? 1 : -1;
    int idx = (current >= 0 && current < n) ? current : ((step > 0) ? -1 : n);
    for (int i = 0; i < n; ++i) {
        idx += step;
        if (idx >= n)
            idx = 0;
        if (idx < 0)
            idx = n - 1;
        if (usable[static_cast<size_t>(idx)])
            return idx;
    }
    return -1;
}

} // namespace rasat

#endif
