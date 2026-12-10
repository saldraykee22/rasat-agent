// Rasat Agent — oturum dosyası (JSONL) platform katmanı (v0.0.4) uygulaması.
// Windows XP SP3 / 2000 SP4 uyumlu Win32: CreateFileW (FILE_SHARE_READ), WriteFile
// (64 KiB parçalar) + FlushFileBuffers, ReadFile. Uzun yollar winenv long_path_w ile
// \\?\ öneki alır.
//
// r10-K05:
//  - UNC / ağ yolu ve \\?\ / \\.\ ad alanı yolları fail-closed reddedilir.
//  - RASAT_HOME (exe klasörü) ile hedef arasındaki bileşenlerde reparse point
//    (junction/symlink) varsa yazım reddedilir. RASAT_HOME'un üstündeki meşru
//    reparse noktaları denetlenmez (yanlış pozitif yok).
//  - Klasör ve dosya, Rasat onları OLUŞTURURKEN sahibi-yalnız DACL (geçerli kullanıcı +
//    SYSTEM, FILE_ALL_ACCESS) ile doğar; SECURITY_ATTRIBUTES yalnız oluşturma anında
//    verilir. ÖNCEDEN VAR OLAN klasör/dosyanın DACL'ine dokunulmaz (SetFileSecurityW /
//    SetSecurityInfo / SetNamedSecurityInfo YOK; yanlış ACE yazımı nesneyi kilitler).
//    XP/2000 advapi32: OpenProcessToken, GetTokenInformation, InitializeAcl,
//    AddAccessAllowedAceEx, InitializeSecurityDescriptor, SetSecurityDescriptorDacl,
//    SetSecurityDescriptorControl, MakeSelfRelativeSD. Vista+ API yok.
//    DACL kurulamazsa yazım yine sürer ve notes'a uyarı eklenir (FAT32).
//
// v0.0.5 (r14 TAHMIN / P4a):
//  - RASAT_HOME'un (taban klasörün) KENDİSİ junction/symlink ise de reddedilir; taban
//    artık "güvenilen kök" varsayılmaz. Üstündeki bileşenler hâlâ denetlenmez
//    (home_path_free_of_reparse ile aynı politika). Taban yoksa oluşturma davranışı
//    değişmez.
//
// r11-O03:
//  - Taban klasör artık ÇAĞIRANDAN gelir (RASAT_HOME). Hedef tabanın altında değilse
//    fail-closed reddedilir (eski `if (!under) return true` kaldırıldı).
//  - '.'/'..' bileşeni taşıyan yol normalleştirilmez, doğrudan reddedilir.
//  - Dosya FILE_FLAG_OPEN_REPARSE_POINT ile açılır; handle'da FILE_ATTRIBUTE_REPARSE_POINT
//    görülürse (dosya symlink'i) reddedilir. Kontrol artık ölü değil.
//  - Satır sınırı session_log.h kSessionMaxLineBytes ile aynıdır.
#include "platform/session_file.h"

#include <windows.h>
#include <aclapi.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/session_log.h" // kSessionMaxLineBytes / kSessionMaxFileBytes
#include "platform/fs_win32.h"
#include "platform/winenv.h"

namespace rasat {
namespace {

const size_t kReadChunk = 64u * 1024u;
const size_t kWriteChunk = 64u * 1024u;

std::string sys_error(const char *what, DWORD code) {
    char buf[64];
    std::snprintf(buf, sizeof buf, " (Win32 %lu)", (unsigned long)code);
    return std::string(what) + buf;
}

bool seek_to(HANDLE h, unsigned long long offset) {
    LONG high = (LONG)(offset >> 32);
    SetLastError(ERROR_SUCCESS);
    const DWORD low = SetFilePointer(h, (LONG)(offset & 0xFFFFFFFFull), &high, FILE_BEGIN);
    if (low == INVALID_SET_FILE_POINTER && GetLastError() != ERROR_SUCCESS)
        return false;
    return true;
}

wchar_t lower_w(wchar_t c) {
    if (c >= L'A' && c <= L'Z')
        return (wchar_t)(c - L'A' + L'a');
    return c;
}

bool prefix_equal_ci(const std::wstring &path, const std::wstring &prefix, size_t len) {
    if (path.size() < len)
        return false;
    for (size_t i = 0; i < len; ++i) {
        if (lower_w(path[i]) != lower_w(prefix[i]))
            return false;
    }
    return true;
}

// '\' ya da '/' ile başlayan çift ayırıcı: UNC, \\?\ ve \\.\ ad alanı.
bool is_network_or_namespace_path(const std::wstring &wp) {
    if (wp.size() < 2)
        return false;
    const bool s0 = wp[0] == L'\\' || wp[0] == L'/';
    const bool s1 = wp[1] == L'\\' || wp[1] == L'/';
    return s0 && s1;
}

// Yol mutlak mı ("C:\..." ya da "C:/...")? Sürücü harfi + ':' + ayırıcı.
bool is_absolute_drive_w(const std::wstring &p) {
    if (p.size() < 3)
        return false;
    const wchar_t d = p[0];
    const bool letter = (d >= L'A' && d <= L'Z') || (d >= L'a' && d <= L'z');
    return letter && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/');
}

// Yolda '.'/'..' bileşeni var mı? Sözcüksel daraltma YAPILMAZ: bu bileşenleri taşıyan
// yol doğrudan reddedilir (r11-O03). Win32 bileşen sonundaki boşluk/noktaları kırptığı
// için ".. " ve "..." gibi biçimler de yakalanır.
bool has_dot_component(const std::wstring &path, std::wstring &bad) {
    size_t i = 0;
    while (i <= path.size()) {
        size_t j = path.find_first_of(L"\\/", i);
        if (j == std::wstring::npos)
            j = path.size();
        std::wstring comp = path.substr(i, j - i);
        std::wstring trimmed = comp;
        while (!trimmed.empty() && (trimmed[trimmed.size() - 1] == L' ' ||
                                    trimmed[trimmed.size() - 1] == L'.'))
            trimmed.erase(trimmed.size() - 1);
        if (trimmed == L"." || trimmed == L".." || (trimmed.empty() && !comp.empty())) {
            bad = comp;
            return true;
        }
        if (j == path.size())
            break;
        i = j + 1;
    }
    return false;
}

// r13-U02: bilesen sonundaki nokta/bosluk Win32'de sessizce kirpilir
// ("s.jsonl." -> "s.jsonl"); okuma/yazma hedefi degismesin diye fail-closed
// reddedilir. Bos bilesen (ayirici tekrari) denetlenmez.
bool has_trailing_dot_space_component(const std::wstring &path, std::wstring &bad) {
    size_t i = 0;
    while (i < path.size()) {
        size_t j = path.find_first_of(L"\\/", i);
        if (j == std::wstring::npos)
            j = path.size();
        const std::wstring comp = path.substr(i, j - i);
        if (!comp.empty() &&
            (comp[comp.size() - 1] == L'.' || comp[comp.size() - 1] == L' ')) {
            bad = comp;
            return true;
        }
        if (j == path.size())
            break;
        i = j + 1;
    }
    return false;
}

// v0.0.5 (r14 TAHMIN / P4a): TABAN klasörün KENDİSİ reparse (junction/symlink) ise
// fail-closed reddedilir. Tabanın ÜSTÜNDEKİ bileşenler denetlenmez
// (home_path_free_of_reparse ile aynı politika; meşru junction'lı kurulumlar yanlış
// pozitif üretmesin). Taban henüz yoksa hata değildir: aşağıda oluşturulur.
// R17-U01: yoklama artık fs_win32::fs_query_component ile AYNI modeldedir: uzun yol
// normalizasyonu, ERROR_INVALID_NAME / ERROR_FILENAME_EXCED_RANGE fail-closed, ve
// "bulunamadı" hükmü ancak iki bağımsız yoklama da aynı sonucu verirse kabul edilir.
bool base_dir_not_reparse(const std::wstring &base, std::string &error) {
    unsigned long attr = 0;
    bool present = false;
    if (!fs_query_component(base, attr, present, error))
        return false; // denetlenemedi: fail-closed (geçersiz ad/boyut hatası yok sayılmaz)
    if (!present)
        return true; // taban yok: oluşturma davranışı aynen korunur
    if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        error = "RASAT_HOME (taban klasör) junction/symlink (reparse) noktası: reddedildi";
        return false;
    }
    return true;
}

// base ile target arasındaki her bileşen reparse point mi? base'in kendisi ayrıca
// denetlenir (base_dir_not_reparse); üstündeki bileşenler denetlenmez (meşru
// junction'lı kurulumlar yanlış pozitif üretmesin). target base ALTINDA değilse
// fail-closed: false (r11-O03).
bool check_reparse_below(const std::wstring &base, const std::wstring &target, std::string &error) {
    if (base.empty()) {
        error = "RASAT_HOME belirlenemedi: oturum yolu güveni denetlenemedi";
        return false;
    }
    if (!base_dir_not_reparse(base, error))
        return false;
    const size_t hl = base.size();
    bool under = target.size() > hl && prefix_equal_ci(target, base, hl);
    if (under) {
        const wchar_t last = base[hl - 1];
        if (last != L'\\' && last != L'/')
            under = target[hl] == L'\\' || target[hl] == L'/';
    }
    if (!under) {
        error = "hedef yol RASAT_HOME (taban klasör) altında değil: reddedildi";
        return false;
    }
    size_t i = (base[hl - 1] == L'\\' || base[hl - 1] == L'/') ? hl : hl + 1;
    while (i <= target.size()) {
        size_t j = target.find_first_of(L"\\/", i);
        if (j == std::wstring::npos)
            j = target.size();
        if (j > i) {
            const std::wstring prefix = target.substr(0, j);
            // R17-U01: fs_win32 ile aynı yoklama modeli (bkz. base_dir_not_reparse).
            unsigned long attr = 0;
            bool present = false;
            if (!fs_query_component(prefix, attr, present, error))
                return false; // denetlenemedi: fail-closed
            if (!present)
                return true; // bu ve altındaki bileşenler henüz yok
            if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                error = "hedef yol junction/symlink (reparse) noktasından geçiyor";
                return false;
            }
        }
        if (j == target.size())
            break;
        i = j + 1;
    }
    return true;
}

// Sahibi-yalnız DACL: geçerli kullanıcı + SYSTEM, FILE_ALL_ACCESS. Yalnız nesne
// OLUŞTURULURKEN SECURITY_ATTRIBUTES ile verilir; var olan nesnenin DACL'i asla
// değiştirilmez.
struct OwnerOnlyAcl {
    std::vector<unsigned char> token_buf;
    std::vector<unsigned char> acl_buf;
    std::vector<unsigned char> sd_buf;
    SECURITY_ATTRIBUTES sa;
    PACL acl;
    PSECURITY_DESCRIPTOR sd;
    bool valid;
    std::string error;

    OwnerOnlyAcl() : acl(0), sd(0), valid(false) { std::memset(&sa, 0, sizeof sa); }
};

// Geçerli kullanıcının SID'ini belirteçten alır (XP/2000: OpenProcessToken +
// GetTokenInformation(TokenUser)). Sid, buf içine işaret eder.
bool query_user_sid(std::vector<unsigned char> &buf, PSID &sid) {
    sid = 0;
    HANDLE tok = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
        return false;
    DWORD len = 0;
    GetTokenInformation(tok, TokenUser, NULL, 0, &len);
    if (len == 0) {
        CloseHandle(tok);
        return false;
    }
    buf.resize(len);
    const bool ok = GetTokenInformation(tok, TokenUser, &buf[0], len, &len) != FALSE;
    CloseHandle(tok);
    if (!ok)
        return false;
    sid = ((TOKEN_USER *)&buf[0])->User.Sid;
    return sid != 0 && IsValidSid(sid) != FALSE;
}

// SYSTEM SID: S-1-5-18 (InitializeSid + GetSidSubAuthority; XP/2000).
bool make_system_sid(BYTE *buf) {
    SID_IDENTIFIER_AUTHORITY nt = {{0, 0, 0, 0, 0, 5}};
    if (!InitializeSid((PSID)buf, &nt, 1))
        return false;
    *GetSidSubAuthority((PSID)buf, 0) = SECURITY_LOCAL_SYSTEM_RID;
    return true;
}

// ... (build_owner_only_acl doc)
void build_owner_only_acl(OwnerOnlyAcl &o, bool inherit_children) {
    PSID user = 0;
    if (!query_user_sid(o.token_buf, user)) {
        o.error = sys_error("kullanıcı SID alınamadı", GetLastError());
        return;
    }

    BYTE sys_sid[68];
    if (!make_system_sid(sys_sid)) {
        o.error = sys_error("SYSTEM SID oluşturulamadı", GetLastError());
        return;
    }

    // FILE_ALL_ACCESS: GENERIC_ALL gibi eşleme gerektirmez; SetSecurityInfo yolu yok,
    // yine de dosya nesnesine yazılan bitler doğrudan dosya haklarıdır.
    const DWORD ace_flags =
        inherit_children ? (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE) : 0;
    const DWORD acl_len = (DWORD)(sizeof(ACL) +
                                  2 * (sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD)) +
                                  GetLengthSid(user) + GetLengthSid((PSID)sys_sid) + 32);
    o.acl_buf.resize(acl_len);
    o.acl = (PACL)&o.acl_buf[0];
    if (!InitializeAcl(o.acl, acl_len, ACL_REVISION) ||
        !AddAccessAllowedAceEx(o.acl, ACL_REVISION, ace_flags, FILE_ALL_ACCESS, user) ||
        !AddAccessAllowedAceEx(o.acl, ACL_REVISION, ace_flags, FILE_ALL_ACCESS, (PSID)sys_sid)) {
        o.error = sys_error("ACL oluşturulamadı", GetLastError());
        return;
    }

    SECURITY_DESCRIPTOR abs_sd;
    if (!InitializeSecurityDescriptor(&abs_sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&abs_sd, TRUE, o.acl, FALSE)) {
        o.error = sys_error("güvenlik tanımlayıcısı oluşturulamadı", GetLastError());
        return;
    }
    // Miras ACE'leri ayıkla: DACL korumalı (protected) olarak işaretlenir. Böylece
    // üst klasörün Everyone/Users ACE'leri yeni nesneye geçmez.
    if (!SetSecurityDescriptorControl(&abs_sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED)) {
        o.error = sys_error("DACL koruması ayarlanamadı", GetLastError());
        return;
    }
    // SECURITY_ATTRIBUTES için kendi kendine yeterli (self-relative) kopya gerekir.
    DWORD sd_len = 0;
    MakeSelfRelativeSD(&abs_sd, NULL, &sd_len);
    if (sd_len == 0) {
        o.error = sys_error("güvenlik tanımlayıcısı boyutu alınamadı", GetLastError());
        return;
    }
    o.sd_buf.resize(sd_len);
    if (!MakeSelfRelativeSD(&abs_sd, (PSECURITY_DESCRIPTOR)&o.sd_buf[0], &sd_len)) {
        o.error = sys_error("güvenlik tanımlayıcısı dönüştürülemedi", GetLastError());
        return;
    }
    o.sd = (PSECURITY_DESCRIPTOR)&o.sd_buf[0];
    o.sa.nLength = (DWORD)sizeof o.sa;
    o.sa.lpSecurityDescriptor = o.sd;
    o.sa.bInheritHandle = FALSE;
    o.valid = true;
}

void add_note(std::vector<std::string> *notes, const std::string &text) {
    if (notes != 0)
        notes->push_back(text);
}

// Yeni oluşturulan nesnenin DACL'i gerçekten sahibi-yalnız mı? YALNIZ OKUR
// (GetSecurityInfo nesneyi değiştirmez). FAT32 gibi ACL desteklemeyen birimlerde
// SECURITY_ATTRIBUTES sessizce yok sayılır; o durumda false döner ve çağıran
// yazımı sürdürüp notes'a bilgi ekler.
bool object_dacl_owner_only(HANDLE h) {
    PACL dacl = 0;
    PSECURITY_DESCRIPTOR sd = 0;
    if (GetSecurityInfo(h, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL,
                        &sd) != ERROR_SUCCESS)
        return false;
    std::vector<unsigned char> user_buf;
    PSID user = 0;
    BYTE sys_sid[68];
    bool ok = false;
    if (dacl != 0 && query_user_sid(user_buf, user) && make_system_sid(sys_sid)) {
        ACL_SIZE_INFORMATION ai;
        if (GetAclInformation(dacl, &ai, sizeof ai, AclSizeInformation) && ai.AceCount > 0) {
            ok = true;
            for (DWORD i = 0; i < ai.AceCount; ++i) {
                LPVOID ace = 0;
                if (!GetAce(dacl, i, &ace) || ace == 0) {
                    ok = false;
                    break;
                }
                const ACE_HEADER *hdr = (const ACE_HEADER *)ace;
                if (hdr->AceType != ACCESS_ALLOWED_ACE_TYPE) {
                    ok = false; // deny/audit ACE'si beklenmiyor
                    break;
                }
                const PSID sid = (PSID)&((const ACCESS_ALLOWED_ACE *)ace)->SidStart;
                if (EqualSid(sid, user) == FALSE && EqualSid(sid, (PSID)sys_sid) == FALSE) {
                    ok = false; // sahip/SYSTEM dışında bir hesap
                    break;
                }
            }
        }
    }
    if (sd != 0)
        LocalFree(sd);
    return ok;
}

// Klasör bileşenini oluşturur; başarısız olsa da yol zaten klasörse devam eder
// (XP/2000 sürücü kökünde CreateDirectoryW("C:\") ERROR_ACCESS_DENIED (5), Win11
// ERROR_ALREADY_EXISTS (183) döner). Var olan klasörün DACL'ine dokunulmaz.
bool make_dir_component(const std::wstring &wpath, SECURITY_ATTRIBUTES *sa, std::string &error) {
    if (CreateDirectoryW(wpath.c_str(), sa))
        return true;
    const DWORD created_err = GetLastError();
    const DWORD attr = GetFileAttributesW(wpath.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return true; // zaten klasör: XP'de 5, Vista+'da 183 buraya düşer
    error = sys_error("klasör oluşturulamadı", created_err);
    return false;
}

// Üst klasör zincirini oluşturur (var olanlara dokunmaz); sonunda hedefin klasör
// olduğunu doğrular. sa yalnız HEDEF klasöre ve yalnız o an oluşturuluyorsa verilir.
bool ensure_directory(const std::wstring &dir, SECURITY_ATTRIBUTES *sa, std::string &error) {
    if (dir.empty()) {
        error = "hedef klasör belirlenemedi";
        return false;
    }
    std::vector<std::wstring> chain;
    std::wstring cur = dir;
    for (;;) {
        chain.push_back(cur);
        const std::wstring up = parent_dir_w(cur);
        if (up.empty() || up == cur)
            break;
        cur = up;
    }
    for (size_t i = chain.size(); i-- > 0;) {
        const std::wstring w = long_path_w(chain[i]);
        if (w.empty()) {
            error = "geçersiz klasör yolu";
            return false;
        }
        if (!make_dir_component(w, i == 0 ? sa : NULL, error))
            return false;
    }
    const std::wstring check = long_path_w(dir);
    const DWORD attr = check.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(check.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        error = "hedef klasör değil";
        return false;
    }
    return true;
}

// 64 KiB parçalarla WriteFile + tek FlushFileBuffers. Eksik yazma hata sayılır
// (çağıran yalnız gerçekten yazılan baytı öğrenir; yarım kuyruğu yükleyici atar).
bool write_and_flush(HANDLE h, const std::string &bytes, unsigned long long &written,
                     std::string &error) {
    written = 0;
    if (bytes.empty())
        return true;
    if (bytes.size() > 0x40000000u) {
        error = "satır 1 GiB sınırını aşıyor";
        return false;
    }
    const char *p = bytes.data();
    size_t left = bytes.size();
    while (left > 0) {
        const DWORD want = (DWORD)(left < kWriteChunk ? left : kWriteChunk);
        DWORD n = 0;
        if (!WriteFile(h, p, want, &n, NULL)) {
            const DWORD e = GetLastError();
            written += n;
            error = sys_error("yazma başarısız", e);
            return false;
        }
        written += n;
        if (n != want) {
            error = "eksik yazma (disk dolu olabilir)";
            return false;
        }
        p += n;
        left -= n;
    }
    if (!FlushFileBuffers(h)) {
        error = sys_error("flush başarısız", GetLastError());
        return false;
    }
    return true;
}

// v0.1: yol doğrulaması open() ve read_session_head() için ORTAKtır (tek politika:
// iki okuma yolundan biri gevşek kalamaz). Başarıda wpath/base dolar.
bool validate_session_path(const std::string &base_dir_utf8, const std::string &abs_path_utf8,
                           std::wstring &wpath, std::wstring &base, std::string &error) {
    wpath.clear();
    base.clear();
    if (abs_path_utf8.empty() || abs_path_utf8.find('\0') != std::string::npos) {
        error = "geçersiz yol (boş ya da NUL içeriyor)";
        return false;
    }
    wpath = wide_from_utf8(abs_path_utf8);
    if (wpath.empty()) {
        error = "geçersiz UTF-8 yol";
        return false;
    }
    // r10-K05: UNC / ağ paylaşımı ve \\?\ , \\.\ ad alanı yolları reddedilir.
    if (is_network_or_namespace_path(wpath)) {
        error = "UNC/ağ yolu reddedildi: oturum kaydı yerel diskte olmalı";
        return false;
    }
    // r11-O03: hedef mutlak olmalı; '.'/'..' bileşeni taşıyan yol reddedilir.
    if (!is_absolute_drive_w(wpath)) {
        error = "yol mutlak değil (sürücü harfli tam yol bekleniyor)";
        return false;
    }
    std::wstring dot_comp;
    if (has_dot_component(wpath, dot_comp)) {
        error = "yol '.'/'..' bileşeni içeriyor (" + utf8_from_wide(dot_comp) +
                "): normalleştirilmez, reddedildi";
        return false;
    }
    // r13 (U02): bileşen sonundaki nokta/boşluk Win32'de kırpılır; hedef sessizce
    // değişmesin diye fail-closed reddedilir ("s.jsonl.", "s.jsonl ", "sess. \\x").
    std::wstring trailing_comp;
    if (has_trailing_dot_space_component(wpath, trailing_comp)) {
        error = "yol bileşeni sonunda nokta/boşluk içeriyor (" +
                utf8_from_wide(trailing_comp) + "): Win32 normalizasyonu reddedildi";
        return false;
    }
    // r12 (U03b): NTFS alternatif veri akışı (ADS) reddedilir: "s.jsonl:ads".
    // Sürücü harfinden sonraki ':' (2. karakter) yalnız ADS olabilir; "\\?\" öneki
    // yukarıda reddedildiği için indeks 2 sabittir.
    if (wpath.find(L':', 2) != std::wstring::npos) {
        error = "yol NTFS alternatif veri akışı (ADS) içeriyor: reddedildi";
        return false;
    }
    const std::wstring dir = parent_dir_w(wpath);
    if (dir.empty() || dir == wpath) {
        error = "yol bir dosya adı belirtmiyor";
        return false;
    }
    // r11-O03: taban klasör çağırandan gelir (RASAT_HOME); boş/göreli taban fail-closed.
    base = wide_from_utf8(base_dir_utf8);
    if (base.empty() || !is_absolute_drive_w(base)) {
        error = "RASAT_HOME (taban klasör) geçersiz: oturum yolu güveni denetlenemedi";
        return false;
    }
    // r11-O03: taban dışı hedef reddedilir; taban ile hedef arasında reparse varsa da.
    if (!check_reparse_below(base, wpath, error))
        return false;
    return true;
}

// FILETIME (1601) -> UTC saniye; geçersiz/eski değerde 0.
unsigned long long filetime_to_unix(const FILETIME &ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    const unsigned long long k1601to1970 = 116444736000000000ULL; // 100 ns
    if (u.QuadPart < k1601to1970)
        return 0;
    return (unsigned long long)((u.QuadPart - k1601to1970) / 10000000ULL);
}

} // namespace

bool ensure_dir_component_w(const std::wstring &abs_path, const void *security_attributes,
                            std::string &error) {
    error.clear();
    if (abs_path.empty()) {
        error = "hedef klasör belirlenemedi";
        return false;
    }
    const std::wstring w = long_path_w(abs_path);
    if (w.empty()) {
        error = "geçersiz klasör yolu";
        return false;
    }
    return make_dir_component(w, (SECURITY_ATTRIBUTES *)security_attributes, error);
}

struct SessionFile::Impl {
    HANDLE handle = INVALID_HANDLE_VALUE;
    unsigned long long size = 0;
    // R27-U5: dosya yarim kuyrukla bitti ('\n' yok). Kuyruk acilista KAPATILMAZ:
    // dup/dogrulama reddi boyunca dosyaya hicbir bayt yazilamaz. '\n' ilk
    // append_line'da, yeni satirin onune eklenir.
    bool tail_open = false;
};

SessionFile::SessionFile() : impl_(0) {}

SessionFile::~SessionFile() {
    close();
    delete impl_;
    impl_ = 0;
}

bool SessionFile::is_open() const {
    return impl_ != 0 && impl_->handle != INVALID_HANDLE_VALUE;
}

void SessionFile::close() {
    if (impl_ != 0 && impl_->handle != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(impl_->handle);
        CloseHandle(impl_->handle);
    }
    if (impl_ != 0) {
        impl_->handle = INVALID_HANDLE_VALUE;
        impl_->size = 0;
        impl_->tail_open = false;
    }
}

unsigned long long SessionFile::size() const { return impl_ != 0 ? impl_->size : 0; }

bool SessionFile::open(const std::string &base_dir_utf8, const std::string &abs_path_utf8,
                       std::string &error, std::vector<std::string> *notes) {
    error.clear();
    close();
    if (impl_ == 0)
        impl_ = new Impl();
    if (abs_path_utf8.empty() || abs_path_utf8.find('\0') != std::string::npos) {
        error = "geçersiz yol (boş ya da NUL içeriyor)";
        return false;
    }
    // v0.1: yol doğrulaması read_session_head ile ORTAK yardımcıda (tek politika).
    std::wstring wpath;
    std::wstring base;
    if (!validate_session_path(base_dir_utf8, abs_path_utf8, wpath, base, error))
        return false;
    const std::wstring dir = parent_dir_w(wpath);
    if (dir.empty() || dir == wpath) {
        error = "yol bir dosya adı belirtmiyor";
        return false;
    }

    // r10-K05: sahibi-yalnız DACL yalnız OLUŞTURULAN nesnelere verilir. Var olan
    // klasör/dosyanın DACL'i değiştirilmez (kilitlenme riski).
    OwnerOnlyAcl dir_sec;
    build_owner_only_acl(dir_sec, true);
    if (!dir_sec.valid)
        add_note(notes, "oturum güvenliği: klasör DACL'i hazırlanamadı (" + dir_sec.error +
                            "); oturum klasörü varsayılan DACL ile açılır");
    if (!ensure_directory(dir, dir_sec.valid ? &dir_sec.sa : NULL, error))
        return false;
    // r11-O03: klasörler oluşturulduktan SONRA yeniden doğrula: bu arada beliren ya da
    // önceden var olan derin bileşen reparse ise yine fail-closed (TOCTOU daraltması).
    if (!check_reparse_below(base, wpath, error))
        return false;

    OwnerOnlyAcl file_sec;
    build_owner_only_acl(file_sec, false);
    if (!file_sec.valid)
        add_note(notes, "oturum güvenliği: dosya DACL'i hazırlanamadı (" + file_sec.error +
                            "); oturum dosyası varsayılan DACL ile açılır");

    const std::wstring open_path = long_path_w(wpath);
    if (open_path.empty()) {
        error = "geçersiz uzun yol";
        return false;
    }
    // Önce CREATE_NEW: SECURITY_ATTRIBUTES yalnız gerçekten yeni dosyaya uygulanır.
    // r11-O03: FILE_FLAG_OPEN_REPARSE_POINT — hedef bir reparse noktasıysa takip edilmez;
    // aşağıdaki handle denetimi hem yeni hem var olan dosya için gerçekten çalışır.
    HANDLE h = CreateFileW(open_path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                           file_sec.valid ? &file_sec.sa : NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    bool created_new = h != INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD create_err = GetLastError();
        if (create_err == ERROR_FILE_EXISTS || create_err == ERROR_ALREADY_EXISTS) {
            // Var olan dosya: DACL'ine DOKUNULMAZ (SECURITY_ATTRIBUTES verilmez).
            h = CreateFileW(open_path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                            NULL);
            if (h == INVALID_HANDLE_VALUE) {
                error = sys_error("oturum dosyası açılamadı", GetLastError());
                return false;
            }
        } else {
            error = sys_error("oturum dosyası oluşturulamadı", create_err);
            return false;
        }
    }

    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        CloseHandle(h);
        error = "yol normal bir dosya değil";
        return false;
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        // r11-O03: handle açıkça reparse noktasının kendisini gösteriyor (dosya
        // symlink'i). Windows hedefi takip etmedi; yazım reddedilir.
        CloseHandle(h);
        error = "hedef dosya bir reparse (junction/symlink) noktası";
        return false;
    }
    if (info.nNumberOfLinks > 1) {
        // r16-K02: sert bağ (hard link) taban dışındaki bir dosyayı gösterebilir;
        // yol denetimi bunu göremez. Okuma/yazma reddedilir (fail-closed).
        CloseHandle(h);
        error = "oturum dosyasının birden fazla sert bağı (hard link) var: reddedildi";
        return false;
    }
    // FAT32 gibi ACL'siz birimlerde DACL sessizce yok sayılır: yazım sürer, not düşülür.
    if (created_new && file_sec.valid && !object_dacl_owner_only(h))
        add_note(notes, "oturum güvenliği: dosya DACL'i doğrulanamadı (birim ACL "
                        "desteklemiyor olabilir); oturum yine kaydedilir");

    impl_->handle = h;
    impl_->size = ((unsigned long long)info.nFileSizeHigh << 32) | info.nFileSizeLow;

    // R27-U5: yarım kuyruk açılışta DİSKTE kapatılmaz (dosyaya hiçbir bayt
    // yazılmaz; çağıranın dup/doğrulama reddi dosyayı değiştirmez). Yalnız
    // bayrak işaretlenir; '\n', ilk append_line'da yeni satırın önüne eklenir.
    impl_->tail_open = false;
    if (impl_->size > 0) {
        char last = 0;
        DWORD got = 0;
        if (!seek_to(h, impl_->size - 1) || !ReadFile(h, &last, 1, &got, NULL) || got != 1) {
            error = sys_error("dosya sonu okunamadı", GetLastError());
            close();
            return false;
        }
        if (last != '\n')
            impl_->tail_open = true;
    }
    if (!seek_to(h, impl_->size)) {
        error = sys_error("dosya sonuna konumlanılamadı", GetLastError());
        close();
        return false;
    }
    return true;
}

bool SessionFile::append_line(const std::string &line_utf8, std::string &error) {
    error.clear();
    if (!is_open()) {
        error = "oturum dosyası açık değil";
        return false;
    }
    if (line_utf8.empty()) {
        error = "boş satır yazılmaz";
        return false;
    }
    if (line_utf8.find('\n') != std::string::npos || line_utf8.find('\r') != std::string::npos) {
        error = "satır ham satır sonu içeriyor";
        return false;
    }
    if (line_utf8.find('\0') != std::string::npos) {
        error = "satır NUL baytı içeriyor";
        return false;
    }
    // Yazma/okuma simetrisi: sınırı aşan satır diske yazılmaz (okuyucu da bu sınırı
    // kullanır). encode_msg_line satırı önceden kısaltıp işaretler.
    if (line_utf8.size() > kSessionMaxLineBytes) {
        error = "satır 8 MiB sınırını aşıyor (yazılmadı)";
        return false;
    }
    std::string bytes;
    if (impl_->tail_open)
        bytes.push_back('\n'); // R27-U5: ertelenen yarım-kuyruk kapatması
    bytes += line_utf8;
    bytes.push_back('\n');
    if (impl_->size + (unsigned long long)bytes.size() > kSessionMaxFileBytes) {
        error = "oturum dosyası 64 MiB sınırını aşıyor (satır yazılmadı)";
        return false;
    }
    unsigned long long written = 0;
    const bool ok = write_and_flush(impl_->handle, bytes, written, error);
    impl_->size += written;
    if (impl_->tail_open && written >= 1)
        impl_->tail_open = false;
    return ok;
}

bool SessionFile::read_all(std::string &out, std::string &error) {
    out.clear();
    error.clear();
    if (!is_open()) {
        error = "oturum dosyası açık değil";
        return false;
    }
    if (impl_->size > kSessionMaxFileBytes) {
        error = "oturum dosyası 64 MiB sınırını aşıyor";
        return false;
    }
    if (!seek_to(impl_->handle, 0)) {
        error = sys_error("dosya başına konumlanılamadı", GetLastError());
        return false;
    }
    std::vector<char> buf(kReadChunk);
    unsigned long long total = 0;
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(impl_->handle, &buf[0], (DWORD)buf.size(), &got, NULL)) {
            error = sys_error("okuma başarısız", GetLastError());
            out.clear();
            seek_to(impl_->handle, impl_->size);
            return false;
        }
        if (got == 0)
            break;
        total += got;
        if (total > kSessionMaxFileBytes) {
            error = "oturum dosyası 64 MiB sınırını aşıyor";
            out.clear();
            seek_to(impl_->handle, impl_->size);
            return false;
        }
        out.append(&buf[0], got);
    }
    if (!seek_to(impl_->handle, impl_->size)) {
        error = sys_error("dosya sonuna konumlanılamadı", GetLastError());
        return false;
    }
    return true;
}

bool read_session_head(const std::string &base_dir_utf8, const std::string &abs_path_utf8,
                       size_t max_bytes, std::string &head, unsigned long long &total_size,
                       unsigned long long &modified_unix, std::string &error) {
    head.clear();
    total_size = 0;
    modified_unix = 0;
    error.clear();
    if (max_bytes == 0) {
        error = "geçersiz okuma tavanı (0)";
        return false;
    }
    std::wstring wpath;
    std::wstring base;
    if (!validate_session_path(base_dir_utf8, abs_path_utf8, wpath, base, error))
        return false;
    const std::wstring open_path = long_path_w(wpath);
    if (open_path.empty()) {
        error = "geçersiz uzun yol";
        return false;
    }
    // r11-O03: FILE_FLAG_OPEN_REPARSE_POINT — dosya symlink'i takip edilmez, reddedilir.
    HANDLE h = CreateFileW(open_path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                           NULL);
    if (h == INVALID_HANDLE_VALUE) {
        error = sys_error("oturum dosyası açılamadı", GetLastError());
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        CloseHandle(h);
        error = "yol normal bir dosya değil";
        return false;
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        CloseHandle(h);
        error = "hedef dosya bir reparse (junction/symlink) noktası";
        return false;
    }
    if (info.nNumberOfLinks > 1) {
        // r16-K02: sert bağ taban dışındaki bir dosyayı gösterebilir; okuma reddedilir.
        CloseHandle(h);
        error = "oturum dosyasının birden fazla sert bağı (hard link) var: reddedildi";
        return false;
    }
    const unsigned long long size =
        ((unsigned long long)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    if (size > kSessionMaxFileBytes) {
        CloseHandle(h);
        error = "oturum dosyası 64 MiB sınırını aşıyor";
        return false;
    }
    total_size = size;
    modified_unix = filetime_to_unix(info.ftLastWriteTime);

    const unsigned long long want = size < (unsigned long long)max_bytes
                                        ? size
                                        : (unsigned long long)max_bytes;
    head.reserve((size_t)want);
    char buf[64 * 1024];
    unsigned long long left = want;
    while (left > 0) {
        const DWORD ask = (DWORD)(left < sizeof buf ? left : sizeof buf);
        DWORD got = 0;
        if (!ReadFile(h, buf, ask, &got, NULL)) {
            const DWORD e = GetLastError();
            CloseHandle(h);
            head.clear();
            error = sys_error("okuma başarısız", e);
            return false;
        }
        if (got == 0)
            break;
        head.append(buf, got);
        left -= got;
    }
    CloseHandle(h);
    return true;
}

std::string new_session_id() {
    const std::string hex = random_hex32();    if (hex.size() < 32)
        return std::string();
    return hex.substr(0, 16);
}

std::string new_message_uid() { return random_hex32(); }

} // namespace rasat
