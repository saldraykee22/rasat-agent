Proje hafızası: repo dışında, bakımcının yerel not kasasında (karar, durum, yol haritası; repoya yazılmaz)

# Rasat Agent (`rasat.exe`)

## Ne
Windows XP SP3+ (hedef: 2000 SP4) için tek `.exe`, Hermes Agent dosya formatıyla uyumlu native AI ajanı. C++17, MinGW-w64 i686, MSVCRT, win32 thread modeli, statik link, BearSSL, cJSON.

## Çalıştırma ve test
- Toolchain: `C:\projeler\toolchains\mingw32\bin` (niXman mingw-builds, i686 win32 dwarf msvcrt). PATH'e öne ekle.
- Derleme: `bash tools/build.sh` → `build/rasat.exe`
- Import denetimi (her derlemede zorunlu, fail-closed): `bash tools/audit_imports.sh build/rasat.exe`
- Canlı model testleri (ask, agent loop, tool_calls, akış) **DeepSeek** ile: OpenCode Go `deepseek-v4.1-flash` (varsayılan `RASAT_MODEL`); anahtar ortamdaki `OPENCODE_API_KEY`, dosyaya/loga yazılmaz.
- Gerçek doğrulama: VirtualBox "Windows XP" ve "Win2000" VM'lerinde exe'yi çalıştır. Import denetimi geçmesi XP'de açılma kanıtı değildir.

## Yapı
- `src/` kaynak; `src/core/` içinde `<windows.h>`/`<winsock2.h>` yasak (platform kodu `src/platform/`).
- `third_party/` BearSSL ve cJSON (vendored, değiştirilmez).
- `tools/` build ve denetim betikleri. `build/` çıktı (git'e girmez).

## Kurallar
- UCRT yasak; Vista+ API yasak (`GetTickCount64`, SRWLock, CONDITION_VARIABLE, `InitializeCriticalSectionEx`, `InitOnce*`, `Fls*`, `api-ms-win-*`).
- `std::thread`, `std::mutex`, `std::condition_variable`, `std::call_once`, `std::shared_mutex`, `std::filesystem` yasak; Win32 `CreateThread`/`CRITICAL_SECTION`/Event kullan.
- Önemsiz olmayan başlatmalı fonksiyon içi `static` yasak (libstdc++ `__cxa_guard` → Vista+ condition variable importu); namespace düzeyi değişken + düz bayrakla tembel başlatma kullan. `<fstream>`/`std::regex` da aynı nedenle yok.
- Mutasyon testinde tehlikeli komut (`format`, `del /s`) gerçekten çalışabilir: korumayı kapatan mutantı zararsız sahte komutla sına.
- `-Wl,--subsystem,console:5.0` / `windows:5.0`; denetim `subsystem <= 5.1` ister.
- API anahtarı koda, loga, commit'e girmez; `.env` git dışı.

## Ayrıntılar
