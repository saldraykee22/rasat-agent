// Rasat Agent — Win32 surec calistirma (XP SP3 / Win2000 uyumlu).
// cmd.exe /s /c ile komut calistirir; her komut kendi Job Object'inde kosar
// (Win2000+), timeout/iptal/cikista butun torun agaci oldurulur.
// Cikti OEM kod sayfasindan UTF-8'e cevrilir; kesme UTF-8 bayt sinirinda yapilir.
// Bu baslik platform katmanidir; <windows.h> icermez, araç katmani bunu kullanir.
#ifndef RASAT_PLATFORM_PROC_WIN32_H
#define RASAT_PLATFORM_PROC_WIN32_H

#include <string>

namespace rasat {

// Tek komut calistirmasinin sonucu.
struct ProcResult {
    bool started = false;    // surec baslatilabildi mi (erken iptal de sayilir)
    std::string error;       // started == false ise insan okunur hata (UTF-8)
    int exit_code = -1;      // cmd.exe cikis kodu
    std::string output;      // UTF-8; max_output_bytes asilirsa head+tail kesilmis
    bool truncated = false;  // cikti kesildi mi
    bool timed_out = false;  // surec agaci timeout'ta olduruldu
    bool cancelled = false;  // cancel_flag nedeniyle olduruldu (ya da hic baslamadi)
    unsigned duration_ms = 0;
    std::string warning;     // kritik olmayan uyari (orn. job nesnesi kurulamadi)
};

// command: cmd satiri (UTF-8). cwd_utf8: lpCurrentDirectory (bos = surec CWD'si;
// bos degilken cevrilemezse hata doner, sessizce surec CWD'sine dusulmez).
// timeout_ms: 0 = sinirsiz. cancel_flag: != 0 olunca durur (nullptr olabilir);
// surec baslamadan once de kontrol edilir, o durumda komut hic calismaz.
// max_output_bytes: 0 = sinirsiz, degilse sonuc UTF-8 uzunlugu
// max_output_bytes + kesme isareti kadarini asmaz (ilk ~%40 + isaret + son ~%60).
// Istisna firlatmaz; hatalar ProcResult icinde doner.
ProcResult proc_run(const std::string &command, const std::string &cwd_utf8,
                    unsigned timeout_ms, volatile long *cancel_flag,
                    unsigned max_output_bytes);

// Sanal CWD: komut yalniz `cd <yol>`, `cd /d <yol>`, `chdir <yol>`, `cd..`,
// `cd\`, `cd/<yol>` veya `X:` ise surec acmadan cozer. Takipli bilesik komutlar
// (`cd x && dir`, `cd x | more`, `cd x > f`) sanal CWD degildir; normal surec
// olarak calisir (K-10). UNC yolu (`\\sunucu\pay`) sanal cd'de reddedilir.
// ctx degismez; cagiran gunceller.
enum CdResolve {
    CD_NOT_COMMAND = 0,  // komut cd degil, normal calistir
    CD_OK = 1,           // cozuldu, out_cwd_utf8 gecerli (sonda ters bolu yok)
    CD_INVALID = 2       // cd komutu ama hedef gecersiz; out_error dolu
};
CdResolve proc_resolve_cwd_command(const std::string &command, const std::string &cwd_utf8,
                                   std::string &out_cwd_utf8, std::string &out_error);

// UTF yardimcilari (terminal_tool tarafindan da kullanilir).
std::string proc_utf8_from_wide(const std::wstring &w);
std::wstring proc_wide_from_utf8(const std::string &u);

// Yalniz birim test derlemesinde: Win2000/OOM hata yollarini deterministik sinar.
// Uretim derlemesinde bu bildirimler ve enjeksiyon kodu yoktur.
#ifdef RASAT_PROC_TEST
void proc_test_reset();
void proc_test_fail_create(bool enabled);
void proc_test_mutate_command_line(bool enabled);
void proc_test_fail_set_limit(bool enabled);
void proc_test_fail_assign(int count);  // -1: her atama, N>0: ilk N atama
void proc_test_fail_resume(bool enabled);
void proc_test_throw_on_warning(bool enabled);
unsigned proc_test_create_calls();
unsigned proc_test_terminate_job_calls();
unsigned proc_test_snapshot_calls();
unsigned long proc_test_last_pid();
std::wstring proc_test_last_command_line(); // CreateProcessW'e verilen son satir
bool proc_test_spawn_lock_free();
#endif

} // namespace rasat

#endif
