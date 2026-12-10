// Rasat Agent — Ctrl+C isleme (v0.0.2).
// Tur sirasinda Ctrl+C sureci oldurmez; iptal bayragini kurar (araclarin ve
// tasimanin gordugu ToolContext::cancel_flag / ChatTransport cancel_flag).
// Tur disinda (komut isteminde) Ctrl+C temiz cikis (exit 130) demektir.
// Ctrl+Break / kapatma olaylari iptal bayragini kurar ve varsayilan sonlanmaya
// izin verir.
#ifndef RASAT_PLATFORM_CTRLC_H
#define RASAT_PLATFORM_CTRLC_H

namespace rasat {

// Iptal bayragi. Araclar ve tasima bunu yoklar; != 0 ise isi birakirlar.
extern volatile long g_cancel;

// SetConsoleCtrlHandler'i kurar (bir kez cagrilir; tekrar cagirmak zararsiz).
void install_ctrlc_handler();

// Tur siniri: tur basinda 1, tur bitiminde 0. Ctrl+C'nin "iptal mi, cikis mi"
// davranisi bu bayraga baglidir.
void set_turn_active(int active);

// Tur disinda Ctrl+C gorulduyse true (handler cikisi kendi yaptigi icin genelde
// ulasilmaz; yine de cagiran taraf denetleyebilir).
bool ctrlc_interrupted();

} // namespace rasat

#endif
