#!/usr/bin/env python3
"""Bidirectional Hermes v0.23.6 <-> Rasat MEMORY.md / USER.md compatibility tool.

Usage:
  python tools/hermes_memory_roundtrip.py --generate-fixtures tests/fixtures/hermes/memories
  python tools/hermes_memory_roundtrip.py --verify-dir <rasat_home> --expect-json <expected.json>
"""

import argparse
import json
import os
import shutil
import sys
from pathlib import Path

HERMES_REPO = Path(os.environ.get("HERMES_REPO", "hermes-agent"))  # Hermes Agent kaynak agaci


def load_hermes(hermes_home: Path):
    os.environ["HERMES_HOME"] = str(hermes_home)
    if str(HERMES_REPO) not in sys.path:
        sys.path.insert(0, str(HERMES_REPO))
    from tools.memory_tool_store import ENTRY_DELIMITER, MemoryStore  # noqa: E402
    return MemoryStore, ENTRY_DELIMITER


def generate_fixtures(out_dir: Path, worktree_root: Path):
    tmp_home = (worktree_root / "build" / "hermes-home-tmp" / "gen").resolve()
    if tmp_home.exists():
        shutil.rmtree(tmp_home)
    (tmp_home / "memories").mkdir(parents=True, exist_ok=True)

    MemoryStore, ENTRY_DELIMITER = load_hermes(tmp_home)
    store = MemoryStore()

    mem_entries = [
        "Rasat hedefi: Windows XP SP3 ve 2000 SP4 tek exe \U0001f680",
        "Türkçe karakterler: çğıöşü ÇĞİÖŞÜ — bölüm işareti § satır içi korunur",
        "Çok satırlı not:\n1. Önce oku\n2. Sonra atomik yaz",
    ]
    user_entries = [
        "Kullanıcı: Deniz (ekonometri, Türkçe varsayılan) \U0001f9e0",
        "Tercih: Kısa ve doğrudan yanıtlar; sahte PASS yok.",
    ]

    for e in mem_entries:
        res = store.add("memory", e)
        assert res["success"], f"Hermes add(memory) failed: {res}"
    for e in user_entries:
        res = store.add("user", e)
        assert res["success"], f"Hermes add(user) failed: {res}"

    out_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(tmp_home / "memories" / "MEMORY.md", out_dir / "MEMORY.md")
    shutil.copy2(tmp_home / "memories" / "USER.md", out_dir / "USER.md")

    # Reload via fresh MemoryStore to confirm snapshot & zero drift
    check_store = MemoryStore()
    check_store.load_from_disk()
    assert check_store.memory_entries == mem_entries
    assert check_store.user_entries == user_entries
    assert not check_store._has_oversized_entry(
        "memory", (tmp_home / "memories" / "MEMORY.md").read_text(encoding="utf-8-sig")
    )
    assert not check_store._has_oversized_entry(
        "user", (tmp_home / "memories" / "USER.md").read_text(encoding="utf-8-sig")
    )

    manifest = {
        "delimiter": ENTRY_DELIMITER,
        "memory_entries": mem_entries,
        "user_entries": user_entries,
        "memory_snapshot": check_store.format_for_system_prompt("memory"),
        "user_snapshot": check_store.format_for_system_prompt("user"),
    }
    (out_dir / "expected.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    print(f"OK: generated Hermes v0.23.6 fixtures in {out_dir}")
    print(f"  memory_entries={len(mem_entries)}, user_entries={len(user_entries)}")


def verify_dir(rasat_home: Path, expect_json: Path | None):
    MemoryStore, _ = load_hermes(rasat_home.resolve())
    store = MemoryStore()
    store.load_from_disk()

    mem_path = rasat_home / "memories" / "MEMORY.md"
    user_path = rasat_home / "memories" / "USER.md"
    mem_raw = mem_path.read_text(encoding="utf-8-sig") if mem_path.exists() else ""
    user_raw = user_path.read_text(encoding="utf-8-sig") if user_path.exists() else ""

    mem_drift = store._has_oversized_entry("memory", mem_raw)
    user_drift = store._has_oversized_entry("user", user_raw)
    if mem_drift or user_drift:
        print(f"FAIL: Hermes detected drift (memory={mem_drift}, user={user_drift})")
        sys.exit(1)

    if expect_json is not None:
        exp = json.loads(expect_json.read_text(encoding="utf-8"))
        if "memory_entries" in exp and store.memory_entries != exp["memory_entries"]:
            print(f"FAIL: memory_entries mismatch:\n  got ={store.memory_entries}\n  want={exp['memory_entries']}")
            sys.exit(1)
        if "user_entries" in exp and store.user_entries != exp["user_entries"]:
            print(f"FAIL: user_entries mismatch:\n  got ={store.user_entries}\n  want={exp['user_entries']}")
            sys.exit(1)
        if "memory_snapshot" in exp and store.format_for_system_prompt("memory") != exp["memory_snapshot"]:
            print("FAIL: memory_snapshot mismatch!")
            print("GOT:\n" + (store.format_for_system_prompt("memory") or ""))
            print("WANT:\n" + (exp["memory_snapshot"] or ""))
            sys.exit(1)
        if "user_snapshot" in exp and store.format_for_system_prompt("user") != exp["user_snapshot"]:
            print("FAIL: user_snapshot mismatch!")
            print("GOT:\n" + (store.format_for_system_prompt("user") or ""))
            print("WANT:\n" + (exp["user_snapshot"] or ""))
            sys.exit(1)

    print(
        f"OK: Hermes loaded Rasat files cleanly without drift "
        f"(memory={len(store.memory_entries)}, user={len(store.user_entries)})"
    )


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--generate-fixtures", type=Path)
    p.add_argument("--verify-dir", type=Path)
    p.add_argument("--expect-json", type=Path)
    args = p.parse_args()

    worktree_root = Path(__file__).resolve().parent.parent
    if args.generate_fixtures:
        generate_fixtures(args.generate_fixtures, worktree_root)
    elif args.verify_dir:
        verify_dir(args.verify_dir, args.expect_json)
    else:
        p.error("Specify --generate-fixtures or --verify-dir")


if __name__ == "__main__":
    main()
