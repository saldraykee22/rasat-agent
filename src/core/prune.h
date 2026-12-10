// Rasat Agent — sifir-token baglam budama (v0.0.4). Saftir: platform cagrisi
// yapmaz, <windows.h> icermez, deterministtir (ayni girdi -> ayni cikti).
//
// Girdi OpenAI uyumlu messages dizisinin JSON metnidir; cikti yeni dizinin JSON
// metnidir. Kurallar (Dev-Plan §3.3):
//   1) Birebir ayni icerikli eski tool mesajlari tek satirlik dedup yer tutucusuna
//      iner; en yenisi tam kalir (kayipsiz: yeni kopya baglamda durur).
//   2) Son K mesajin (varsayilan 20) disindaki, karakter sayisi esigi asan tool
//      sonuclari "[<tool_name>] (<N> chars result, pruned)" yer tutucusuna iner.
//   3) Sistem/user/assistant mesajlari ve tool_call_id eslesmesi asla bozulmaz;
//      calisan turun basladigi son user mesajindan sonraki hicbir sey kisaltilmaz.
//   4) Kazanc esigi (varsayilan 4096 token ~ 4 karakter/token) altinda hicbir
//      degisiklik uygulanmaz; cikti girdi metninin BIREBIR aynisidir (prompt
//      cache kirilmasin).
#ifndef RASAT_CORE_PRUNE_H
#define RASAT_CORE_PRUNE_H

#include <cstddef>
#include <string>

namespace rasat {

struct PruneConfig {
    int protect_last_n = 20;                 // son K mesaj dokunulmaz
    size_t large_tool_chars = 8000;          // bu karakter sayisini asan tool sonucu stub'lanir
    size_t dedup_min_chars = 200;            // bundan az KARAKTERLI tool sonuclari dedup'a girmez
    long long min_gain_chars = 4096 * 4;     // commit icin en az kazanc (token*4 kestirimi)
};

struct PruneResult {
    std::string messages_json;   // yeni dizi; committed=false ise girdinin aynisi
    long long saved_chars = 0;   // kisaltilan tool iceriklerinden kazanilan UTF-8 karakter
    int replaced = 0;            // degistirilen mesaj sayisi (committed=false ise 0)
    bool committed = false;      // degisiklik esigi asildi ve cikti uygulandi
    std::string error;           // dolu ise girdi gecersiz; cikti girdinin aynisi
};

// Saf fonksiyon; istisna firlatmaz. Gecersiz/array olmayan JSON'da error dolar ve
// messages_json girdi metninin aynisi olur.
PruneResult prune_tool_results(const std::string &messages_json,
                               const PruneConfig &cfg = PruneConfig());

} // namespace rasat

#endif
