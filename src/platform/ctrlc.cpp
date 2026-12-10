#include "ctrlc.h"

#include <windows.h>

namespace rasat {

volatile long g_cancel = 0;

namespace {

volatile long g_turn_active = 0;
volatile long g_interrupted = 0;

// Ctrl+C tur sirasinda: iptal bayragini kur, TRUE don (surec yasamaya devam eder).
// Ctrl+C komut isteminde: temiz cikis 130. Handler icinde cikmak zorundayiz;
// ReadConsoleW ctrl olayindan sonra okumayi yeniden baslattigi icin "bayrak kur,
// ana dongude gor" yaklasimi istemi bloklu birakirdi (TAHMIN: XP'de davranis
// belgelenmemis; ExitProcess her surumde deterministik).
// Ctrl+Break ve kapatma/logoff olaylari: iptal bayragi + FALSE (varsayilan sonlanma).
BOOL WINAPI ctrl_handler(DWORD type) {
    switch (type) {
    case CTRL_C_EVENT:
        if (InterlockedExchange(&g_turn_active, 1) != 0) {
            InterlockedExchange(&g_cancel, 1);
            return TRUE;
        }
        InterlockedExchange(&g_interrupted, 1);
        ExitProcess(130);
        return TRUE; // ulasilmaz
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
    default:
        InterlockedExchange(&g_cancel, 1);
        return FALSE;
    }
}

} // namespace

void install_ctrlc_handler() { SetConsoleCtrlHandler(ctrl_handler, TRUE); }

void set_turn_active(int active) { InterlockedExchange(&g_turn_active, active ? 1 : 0); }

bool ctrlc_interrupted() { return InterlockedCompareExchange(&g_interrupted, 1, 1) != 0; }

} // namespace rasat
