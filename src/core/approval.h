// Rasat Agent — komut onay kapısı (fail-closed güvenli liste + Katman A Block).
// Tasarım:
//  * Normal mod fail-closed'dir: komut ancak cmd.exe kurallarına göre ayrıştırılabiliyor,
//    her segmentin komut sözcüğü güvenli listede ve hiçbir segmentte dosyaya yönlendirme /
//    değişken genişletme yoksa Allow. Aksi her şey Ask.
//  * Katman A (Block) her modda geçerlidir ama best-effort'tur: YOLO modunun güvencesi
//    değildir, yalnız bilinen yıkıcı/LOLBin biçimlerini yakalar.
//  * Platformdan bağımsız: <windows.h>/<winsock2.h> içermez, std::regex kullanmaz.
//  * classify_command istisna fırlatmaz; iç hata durumunda Block döner (fail-closed).
#pragma once
#include <string>

namespace rasat {

// Onay modu: Normal'de Ask sorulur, Yolo'da Ask otomatik izin olur.
// Block her modda Block kalır.
enum class ApprovalMode { Normal, Yolo };

// Karar: Allow = çalıştır, Ask = kullanıcıya sor, Block = çalıştırma.
enum class Verdict { Allow, Ask, Block };

struct ApprovalResult {
    // R27-U8: varsayılan reddetmedir (Block). Verdict'i hiç atamayan bir çağıran
    // Allow'a düşemez; classify_command her yolda verdict'i açıkça yazar.
    Verdict verdict = Verdict::Block;
    std::string reason;       // Türkçe kısa açıklama
    std::string matched_rule; // eşleşen kural kimliği ("A07" gibi), eşleşme yoksa boş
    // Komut cmd.exe kurallarına göre ayrıştırılamadı. YOLO modunda bile Ask kalır;
    // bu yüzden YOLO çağıranları apply_mode(const ApprovalResult&, ...) kullanmalı.
    bool unparsed = false;
};

// Komutu (UTF-8) ayrıştırır, segmentlere böler ve en kötü kararı döndürür.
ApprovalResult classify_command(const std::string& utf8_cmd);

// K-10: cwd bağlamlı sürüm. cwd bir sürücü kökü ise (`C:\`), kökü hedefleyen
// göreli silmeler (`rd /s /q .`, `del /s /q *`) A09 sayılır (Block).
ApprovalResult classify_command(const std::string& utf8_cmd, const std::string& cwd_utf8);

// Modu uygular: Yolo'da Ask -> Allow; Block her modda Block.
// Bilinmeyen verdict/mode değerinde Block döner (fail-closed).
Verdict apply_mode(Verdict v, ApprovalMode m);

// Parse hatasını bilen sürüm: unparsed ise Yolo'da da Ask kalır.
Verdict apply_mode(const ApprovalResult& r, ApprovalMode m);

// Log/testte okunur ad ("allow"/"ask"/"block").
const char* verdict_name(Verdict v);

// v0.1: onay paneli girdisi. v1-i18n ile tam girdiler HER IKI DILDE kabul edilir:
// y/yes/e/evet -> Yes; s/session/o/oturum -> Session; n/no/h/hayir/hayır -> No
// (buyuk/kucuk harf ve İ/ı varyantlari dahil). Bos satir, EOF (cagiranda) ve
// taninmayan her giris (exit, echo, open, yolo, ye, sess gibi) Invalid'dir; cagiran
// Invalid'i acik uyariyla yeniden sorar ya da reddeder, ASLA onay saymaz.
enum class ApprovalInput { Yes, Session, No, Invalid };
ApprovalInput parse_approval_input(const std::string& line);

}  // namespace rasat
