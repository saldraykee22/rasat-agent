// Rasat Agent — testler için NTFS junction (mount point) oluşturucu.
// `mklink /J` Vista+ cmd komutudur; XP SP3 / 2000 SP4'te yoktur. Junction'ı doğrudan
// FSCTL_SET_REPARSE_POINT ile kurar (Win2000+). Yalnız test kodunda kullanılır.
#ifndef RASAT_TEST_JUNCTION_H
#define RASAT_TEST_JUNCTION_H

#include <windows.h>
#include <winioctl.h>

#include <string>
#include <vector>

#ifndef IO_REPARSE_TAG_MOUNT_POINT
#define IO_REPARSE_TAG_MOUNT_POINT 0xA0000003L
#endif

namespace rasat_test {

// target: var olan klasörün mutlak yolu (\\?\ öneksiz, C:\... biçiminde).
// link: oluşturulacak (henüz var olmayan) boş klasörün yolu.
inline bool make_junction_w(const std::wstring &link, const std::wstring &target) {
    std::wstring tgt = target;
    if (tgt.compare(0, 4, L"\\\\?\\") == 0)
        tgt = tgt.substr(4);
    while (tgt.size() > 3 && (tgt[tgt.size() - 1] == L'\\' || tgt[tgt.size() - 1] == L'/'))
        tgt.erase(tgt.size() - 1);
    if (tgt.size() < 3 || tgt[1] != L':')
        return false;
    const std::wstring subst = L"\\??\\" + tgt;

    if (!CreateDirectoryW(link.c_str(), NULL))
        return false;
    HANDLE h = CreateFileW(link.c_str(), GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        RemoveDirectoryW(link.c_str());
        return false;
    }
    // REPARSE_DATA_BUFFER (MountPointReparseBuffer) elle: başlık 8 bayt + 4 USHORT +
    // PathBuffer (SubstituteName NUL + PrintName NUL).
    const USHORT sub_bytes = (USHORT)(subst.size() * sizeof(wchar_t));
    const USHORT path_bytes = (USHORT)(sub_bytes + sizeof(wchar_t) + sizeof(wchar_t));
    const USHORT data_len = (USHORT)(4 * sizeof(USHORT) + path_bytes);
    std::vector<BYTE> buf(8 + data_len, 0);
    BYTE *p = &buf[0];
    *(DWORD *)(p + 0) = IO_REPARSE_TAG_MOUNT_POINT;
    *(USHORT *)(p + 4) = data_len;
    *(USHORT *)(p + 8) = 0;                                    // SubstituteNameOffset
    *(USHORT *)(p + 10) = sub_bytes;                           // SubstituteNameLength
    *(USHORT *)(p + 12) = (USHORT)(sub_bytes + sizeof(wchar_t)); // PrintNameOffset
    *(USHORT *)(p + 14) = 0;                                   // PrintNameLength
    memcpy(p + 16, subst.c_str(), sub_bytes);
    DWORD ret = 0;
    const BOOL ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, p, (DWORD)buf.size(), NULL, 0,
                                    &ret, NULL);
    CloseHandle(h);
    if (!ok) {
        RemoveDirectoryW(link.c_str());
        return false;
    }
    return true;
}

} // namespace rasat_test

#endif
