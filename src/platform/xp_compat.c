/* XP / Win2000 uyum shim'leri.
 *
 * GCC 13+ libgcc (gthr-win32.o) kernel32!GetThreadId import eder; bu fonksiyon
 * Vista / Server 2003 ile geldi, XP ve 2000'de yoktur ve exe açılışta düşer.
 * Burada __imp__GetThreadId@4 import işaretçisini kendimiz tanımlıyoruz; linker
 * libgcc'nin referansını libkernel32.a yerine bu tanıma bağlar, exe'nin import
 * tablosuna GetThreadId girmez. Uygulama NtQueryInformationThread (NT4+) kullanır.
 */
#include <windows.h>

typedef LONG (NTAPI *rasat_ntqit_fn)(HANDLE, int, PVOID, ULONG, PULONG);

typedef struct {
    LONG ExitStatus;
    PVOID TebBaseAddress;
    struct { HANDLE UniqueProcess; HANDLE UniqueThread; } ClientId;
    ULONG_PTR AffinityMask;
    LONG Priority;
    LONG BasePriority;
} rasat_thread_basic_info;

static DWORD WINAPI rasat_GetThreadId(HANDLE thread)
{
    static rasat_ntqit_fn ntqit = NULL;
    rasat_thread_basic_info tbi;

    if (thread == GetCurrentThread())
        return GetCurrentThreadId();

    if (ntqit == NULL) {
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        if (ntdll != NULL)
            ntqit = (rasat_ntqit_fn)(void (*)(void))GetProcAddress(ntdll, "NtQueryInformationThread");
    }
    /* ThreadBasicInformation = 0 */
    if (ntqit != NULL && ntqit(thread, 0, &tbi, sizeof(tbi), NULL) >= 0)
        return (DWORD)(ULONG_PTR)tbi.ClientId.UniqueThread;

    SetLastError(ERROR_INVALID_HANDLE);
    return 0;
}

/* i686: import işaretçisinin bağlayıcı adı tam olarak "__imp__GetThreadId@4". */
DWORD (WINAPI *rasat_imp_GetThreadId)(HANDLE) __asm__("__imp__GetThreadId@4") = rasat_GetThreadId;
