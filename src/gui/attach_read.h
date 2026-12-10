// Rasat Agent — ekli dosyalarin gonderim ani okumasi (v1x-ux).
// main_window'dan ayristirildi: birim test penceresiz kosabilsin diye.
// Guvenlik: ekleme anindaki tum-bilesen reparse denetimi GONDERIMDE de
// yeniden yapilir (ekleme↔gonderim arasi junction degisimi TOCTOU'su, R27-U7).
#ifndef RASAT_GUI_ATTACH_READ_H
#define RASAT_GUI_ATTACH_READ_H

#include <string>
#include <vector>

#include "gui/attach_model.h"

namespace rasat {

struct AttachReadItem {
    std::string path_utf8; // mutlak yol (UTF-8)
    std::string name;      // gorunen ad (hata mesajlari icin)
};

// Her dosya: fs_check_reparse (hedef + TUM atalar) → fs_read_file_checked
// (reparse/hard link + boyut) → fs_decode_text (ikili/NUL reddi) → toplam sinir.
// Basarisizlikta err dolar ve out BOS kalir: hicbir icerik mesaja eklenmez.
bool read_attach_files(const std::vector<AttachReadItem> &items,
                       std::vector<AttachContent> &out, std::string &err);

} // namespace rasat

#endif
