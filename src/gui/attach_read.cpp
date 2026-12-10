// Rasat Agent — ekli dosyalarin gonderim ani okumasi (v1x-ux).
// Davranis main_window.cpp'deki eski read_attachments ile ayni; tek fark
// okumadan once ekleme anindaki tum-bilesen reparse denetiminin tekraridir.
#include "gui/attach_read.h"

#include <string>
#include <vector>

#include "core/i18n.h"
#include "core/text.h"
#include "platform/fs_win32.h"

namespace rasat {

bool read_attach_files(const std::vector<AttachReadItem> &items,
                       std::vector<AttachContent> &out, std::string &err) {
    out.clear();
    err.clear();
    size_t total = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        const std::wstring wpath = fs_wide_from_utf8(items[i].path_utf8);
        if (wpath.empty()) {
            err = std::string(L("invalid file path: ", "dosya yolu geçersiz: ")) +
                  sanitize_output(items[i].name);
            return false;
        }
        // TOCTOU (R27-U7): ekleme aninda denetlenen tum bilesenler (hedef +
        // atalar) gonderimde yeniden denetlenir; arada junction olustuysa
        // dosya okunmadan reddedilir. fs_read_file_checked yalniz hedef
        // bileseni denetledigi icin bu denetim onun ONUNDE kosar.
        FsPathFlags flags;
        std::string ferr;
        if (!fs_check_reparse(wpath, flags, ferr) || flags.target_reparse ||
            flags.ancestor_reparse) {
            err = items[i].name + ": " +
                  sanitize_output(std::string(
                      L("file rejected (reparse/check)", "dosya reddedildi (reparse/denetim)")) +
                                  (ferr.empty() ? std::string() : ": " + ferr));
            return false;
        }
        std::string raw;
        std::string rerr;
        bool too_large = false;
        if (!fs_read_file_checked(wpath, kAttachFileMaxBytes, raw, rerr, &too_large)) {
            err = items[i].name + ": " +
                  sanitize_output(
                      too_large ? std::string(L("256 KB limit exceeded", "256 KB sınırı aşıldı"))
                                : rerr);
            return false;
        }
        std::string text;
        FsEncoding enc = FS_ENC_UTF8;
        if (!fs_decode_text(raw, text, enc, rerr)) {
            err = items[i].name + ": " + sanitize_output(rerr);
            return false;
        }
        if (!attach_total_within_limit(total, text.size())) {
            err = std::string(L("total attachments exceed the 1 MB limit (",
                                "toplam ek 1 MB sınırı aşıldı (")) +
                              sanitize_output(items[i].name) + ")";
            return false;
        }
        total += text.size();
        AttachContent c;
        c.name = items[i].name;
        c.text = text;
        out.push_back(c);
    }
    return true;
}

} // namespace rasat
