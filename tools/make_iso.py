"""Test dosyalarını VM'ye taşımak için ISO9660 (+Joliet) imajı üretir.
Kullanım:
  python tools/make_iso.py build/rasat-test.iso build/hello.exe [diğer dosyalar...]
  python tools/make_iso.py build/rasat-test.iso --dir build/iso   (klasörü alt klasörleriyle)
Gerektirir: pycdlib (proje bağımlılığı değil; yalnız test aracı).
"""
import os
import sys

import pycdlib


def iso_component(name: str, is_dir: bool) -> str:
    base, ext = os.path.splitext(name)
    if is_dir:
        return (base.upper()[:8]).replace("-", "_").replace(".", "_")
    return (base.upper()[:8] + ext.upper()[:4] + ";1").replace("-", "_")


def main() -> int:
    out = sys.argv[1]
    iso = pycdlib.PyCdlib()
    iso.new(interchange_level=3, joliet=3, vol_ident="RASAT")
    count = 0
    if len(sys.argv) >= 4 and sys.argv[2] == "--dir":
        root = sys.argv[3]
        for cur, dirs, files in os.walk(root):
            dirs.sort()
            rel = os.path.relpath(cur, root)
            parts = [] if rel == "." else rel.replace("\\", "/").split("/")
            iso_dir = "/" + "/".join(iso_component(p, True) for p in parts) if parts else ""
            jol_dir = "/" + "/".join(parts) if parts else ""
            if parts:
                iso.add_directory(iso_dir, joliet_path=jol_dir)
            for f in sorted(files):
                iso.add_file(os.path.join(cur, f), iso_path=iso_dir + "/" + iso_component(f, False),
                             joliet_path=jol_dir + "/" + f)
                count += 1
    else:
        for path in sys.argv[2:]:
            name = os.path.basename(path)
            iso.add_file(path, iso_path="/" + iso_component(name, False), joliet_path="/" + name)
            count += 1
    iso.write(out)
    iso.close()
    print("ISO:", out, os.path.getsize(out), "bayt,", count, "dosya")
    return 0


if __name__ == "__main__":
    sys.exit(main())
