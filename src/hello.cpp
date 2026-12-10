// Toolchain duman testi: XP/2000'de açılıyor mu, import tablosu temiz mi?
#include <windows.h>
#include <string>
#include <vector>
#include <cstdio>

static std::string g_static = "statik-init";

// libgcc'nin yaptığı gibi normal dllimport çağrısı; shim __imp__GetThreadId@4'ü karşılar.
extern "C" __declspec(dllimport) DWORD WINAPI GetThreadId(HANDLE);
static DWORD WINAPI worker(LPVOID p) { *(DWORD*)p = GetCurrentThreadId(); return 0; }

int main() {
    std::vector<std::string> v;
    v.push_back("rasat");
    v.push_back(g_static);
    OSVERSIONINFOA vi;
    ZeroMemory(&vi, sizeof(vi));
    vi.dwOSVersionInfoSize = sizeof(vi);
    GetVersionExA(&vi);
    std::printf("hello %s %s | Windows %lu.%lu build %lu\n", v[0].c_str(), v[1].c_str(),
                vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber);
    try { throw std::string("istisna-ok"); }
    catch (const std::string& s) { std::printf("%s\n", s.c_str()); }
    DWORD tid_in = 0, tid_created = 0;
    HANDLE h = CreateThread(NULL, 0, worker, &tid_in, 0, &tid_created);
    WaitForSingleObject(h, INFINITE);
    DWORD tid_shim = GetThreadId(h);
    CloseHandle(h);
    std::printf("GetThreadId shim: %s (%lu/%lu/%lu)\n",
                (tid_shim == tid_in && tid_in == tid_created) ? "OK" : "HATA", tid_shim, tid_in, tid_created);
    return 0;
}
