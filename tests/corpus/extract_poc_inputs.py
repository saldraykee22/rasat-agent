#!/usr/bin/env python3
"""r16-r23 redact PoC girdilerini mekanik olarak derleme cikarir.

Kaynak agac salt-okunur; tek yazim hedefi tests/corpus/redact_poc_cases.txt.
Dogrudan sizinti/FP cagrilari, ham JSON cagrilari, basit cases[] tablolari ve
r21_extra'daki dogrudan JSON yapragi desteklenir. C++ string/raw-string
literal'lari derlenip calistirilmadan cozulur.

Kullanim (repo kokunden):
  python tests/corpus/extract_poc_inputs.py
  python tests/corpus/extract_poc_inputs.py --source-root C:/baska/build
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "tests" / "corpus" / "redact_poc_cases.txt"
DEFAULT_SOURCE_ROOT = Path("build/poc")
ROUNDS = ("r16", "r17", "r18", "r20", "r21", "r22", "r23", "r24", "r25", "r26")
FIRST_ID = 100000


def skip_quoted(text: str, pos: int) -> int | None:
    """pos'taki literal/yorumun ilk sonraki baytini dondur."""
    raw = re.match(r'(?:u8|u|U|L)?R"([^ ()\\\t\r\n]{0,16})\(', text[pos:])
    if raw:
        delim = raw.group(1)
        end = text.find(")" + delim + '"', pos + raw.end())
        if end < 0:
            raise ValueError("kapanmamis raw string")
        return end + len(delim) + 2
    ordinary = re.match(r'(?:u8|u|U|L)?(["\'])', text[pos:])
    if ordinary:
        quote = ordinary.group(1)
        i = pos + ordinary.end()
        while i < len(text):
            if text[i] == "\\":
                i += 2
            elif text[i] == quote:
                return i + 1
            else:
                i += 1
        raise ValueError("kapanmamis string/char literal")
    if text.startswith("//", pos):
        end = text.find("\n", pos + 2)
        return len(text) if end < 0 else end + 1
    if text.startswith("/*", pos):
        end = text.find("*/", pos + 2)
        if end < 0:
            raise ValueError("kapanmamis yorum")
        return end + 2
    return None


def find_matching(text: str, opening: int, left: str = "(", right: str = ")") -> int:
    depth = 0
    i = opening
    while i < len(text):
        skipped = skip_quoted(text, i)
        if skipped is not None:
            i = skipped
            continue
        if text[i] == left:
            depth += 1
        elif text[i] == right:
            depth -= 1
            if depth == 0:
                return i
        i += 1
    raise ValueError(f"kapanmamis {left}{right} blogu")


def split_top_level(text: str) -> list[str]:
    result: list[str] = []
    start = 0
    depths = {"(": 0, "[": 0, "{": 0}
    pairs = {")": "(", "]": "[", "}": "{"}
    i = 0
    while i < len(text):
        skipped = skip_quoted(text, i)
        if skipped is not None:
            i = skipped
            continue
        c = text[i]
        if c in depths:
            depths[c] += 1
        elif c in pairs:
            depths[pairs[c]] -= 1
        elif c == "," and not any(depths.values()):
            result.append(text[start:i].strip())
            start = i + 1
        i += 1
    result.append(text[start:].strip())
    return result


def decode_escape(body: str, pos: int) -> tuple[str, int]:
    c = body[pos]
    simple = {
        "a": "\a", "b": "\b", "f": "\f", "n": "\n", "r": "\r",
        "t": "\t", "v": "\v", "\\": "\\", "\"": "\"", "'": "'", "?": "?",
    }
    if c in simple:
        return simple[c], pos + 1
    if c == "\n":
        return "", pos + 1
    if c == "\r":
        return "", pos + 2 if pos + 1 < len(body) and body[pos + 1] == "\n" else pos + 1
    if c == "x":
        end = pos + 1
        while end < len(body) and body[end] in "0123456789abcdefABCDEF":
            end += 1
        if end == pos + 1:
            raise ValueError("bos \\x kacisi")
        return chr(int(body[pos + 1:end], 16)), end
    if c in ("u", "U"):
        width = 4 if c == "u" else 8
        digits = body[pos + 1:pos + 1 + width]
        if len(digits) != width or any(x not in "0123456789abcdefABCDEF" for x in digits):
            raise ValueError("bozuk unicode kacisi")
        return chr(int(digits, 16)), pos + 1 + width
    if c in "01234567":
        end = pos + 1
        while end < min(pos + 3, len(body)) and body[end] in "01234567":
            end += 1
        return chr(int(body[pos:end], 8)), end
    # C++ bilinmeyen kacista derleyici uyarir; PoC'lerde gercek bayti korumak
    # sessizce sir dusurmekten daha guvenlidir.
    return c, pos + 1


def string_expr(expr: str) -> str | None:
    """Yalniz bitisik C++ string literal'larindan olusan ifadeyi coz."""
    expr = expr.strip()
    if expr.startswith("std::string(") and expr.endswith(")"):
        expr = expr[len("std::string("):-1].strip()
    out: list[str] = []
    found = False
    i = 0
    while i < len(expr):
        if expr[i].isspace():
            i += 1
            continue
        if expr.startswith("//", i) or expr.startswith("/*", i):
            skipped = skip_quoted(expr, i)
            assert skipped is not None
            i = skipped
            continue
        raw = re.match(r'(?:u8|u|U|L)?R"([^ ()\\\t\r\n]{0,16})\(', expr[i:])
        if raw:
            delim = raw.group(1)
            body_start = i + raw.end()
            end = expr.find(")" + delim + '"', body_start)
            if end < 0:
                return None
            out.append(expr[body_start:end])
            i = end + len(delim) + 2
            found = True
            continue
        ordinary = re.match(r'(?:u8|u|U|L)?"', expr[i:])
        if ordinary:
            body_start = i + ordinary.end()
            j = body_start
            body: list[str] = []
            while j < len(expr):
                if expr[j] == '"':
                    break
                if expr[j] == "\\":
                    decoded, j = decode_escape(expr, j + 1)
                    body.append(decoded)
                else:
                    body.append(expr[j])
                    j += 1
            if j >= len(expr):
                return None
            out.append("".join(body))
            i = j + 1
            found = True
            continue
        return None
    return "".join(out) if found else None


def line_of(text: str, pos: int) -> int:
    return text.count("\n", 0, pos) + 1


def bool_expr(expr: str, default: bool = False) -> bool:
    value = expr.strip() if expr else ""
    if not value:
        return default
    if value == "true":
        return True
    if value == "false":
        return False
    raise ValueError(f"desteklenmeyen bool ifadesi: {value}")


def clean_label(value: str) -> str:
    return re.sub(r"[|\r\n]", "_", value)


def extract_file(path: Path) -> list[dict[str, object]]:
    text = path.read_text(encoding="utf-8")
    if 'core/redact.h' not in text:
        return []
    rows: list[dict[str, object]] = []

    def add(mode: str, kind: str, label: str, needle: str, payload: str) -> None:
        rows.append({
            "mode": mode, "kind": kind,
            "label": clean_label(f"{path.parent.name}/{path.name}:{label}"),
            "needle": needle, "input": payload,
        })

    call_names = (
        "check_leak", "run_leak", "run_case", "check_no_fp", "run_fp",
        "run_raw_json_validity", "r_leak", "r_fp",
    )
    call_re = re.compile(r"\b(" + "|".join(call_names) + r")\s*\(")
    for match in call_re.finditer(text):
        name = match.group(1)
        opening = text.find("(", match.start())
        try:
            closing = find_matching(text, opening)
            args = split_top_level(text[opening + 1:closing])
            if len(args) < 3:
                continue
            # r24 (Carbon) bicimi: ilk arguman REAL/ART kategorisidir.
            if len(args) >= 4 and string_expr(args[0]) in ("REAL", "ART"):
                args = args[1:]
            tag = string_expr(args[0])
            payload = string_expr(args[1])
            needle = string_expr(args[2])
            if tag is None or payload is None or needle is None:
                continue
            location = f"{line_of(text, match.start())}:{tag}"
            if name in ("check_leak", "run_leak", "r_leak"):
                mode = "J" if len(args) > 3 and bool_expr(args[3]) else "R"
                add(mode, "S", location, needle, payload)
            elif name == "run_case":
                add("J", "S", location, needle, payload)
            elif name in ("check_no_fp", "run_fp", "r_fp"):
                mode = "J" if len(args) > 3 and bool_expr(args[3]) else "R"
                add(mode, "K", location, needle, payload)
            else:
                # run_raw_json_validity: redact_secrets + zorunlu ham JSON.
                add("V", "S" if needle else "F", location, needle, payload)
        except ValueError:
            # Taninmayan dinamik ifade bir sonraki mekanik cagriyi engellemez.
            continue

    # Basit const char *cases[] / flat_cases[] tablolari. Bunlarin needle'i
    # tabloda yok; N vakalari JSON/bicim kapisi icin U olarak derleme girer.
    array_re = re.compile(r"\bconst\s+char\s*\*\s*(\w*(?:cases|Cases)\w*)\s*\[\s*\]\s*=\s*\{")
    for match in array_re.finditer(text):
        opening = text.find("{", match.start())
        try:
            closing = find_matching(text, opening, "{", "}")
            for index, expr in enumerate(split_top_level(text[opening + 1:closing])):
                payload = string_expr(expr)
                if payload is None:
                    continue
                base = f"{line_of(text, match.start())}:{match.group(1)}_{index}"
                add("R", "N", base + "_FLAT", "", payload)
                add("J", "N", base + "_MSG", "", payload)
        except ValueError:
            continue

    # r21_extra: std::string in = <literal>; redact_message_json(in, known).
    decl_re = re.compile(r"\bstd::string\s+in\s*=\s*")
    for match in decl_re.finditer(text):
        i = match.end()
        try:
            skipped = skip_quoted(text, i)
            if skipped is None:
                continue
            payload = string_expr(text[i:skipped])
            tail = text[skipped:skipped + 700]
            if payload is None or "redact_message_json(in" not in tail:
                continue
            needle_match = re.search(r'out\.find\(\s*"((?:\\.|[^"\\])*)"\s*\)', tail)
            tag_match = re.search(r'printf\(\s*"\[([^]]+)\]', tail)
            needle = string_expr('"' + needle_match.group(1) + '"') if needle_match else ""
            tag = tag_match.group(1) if tag_match else "DIRECT_JSON_LEAF"
            add("J", "S", f"{line_of(text, match.start())}:{tag}", needle or "", payload)
        except ValueError:
            continue
    return rows


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-root", type=Path, default=DEFAULT_SOURCE_ROOT)
    args = parser.parse_args()
    sources: list[Path] = []
    for round_name in ROUNDS:
        directory = args.source_root / round_name
        if not directory.is_dir():
            raise SystemExit(f"PoC dizini yok: {directory}")
        sources.extend(sorted(directory.glob("poc_*.cpp")))

    rows: list[dict[str, object]] = []
    seen_keys: set[tuple[str, str, str, str]] = set()
    red_sources = 0
    raw_count = 0
    for source in sources:
        extracted = extract_file(source)
        if extracted:
            red_sources += 1
            raw_count += len(extracted)
            for row in extracted:
                key = (str(row["mode"]), str(row["kind"]),
                       str(row["needle"]), str(row["input"]))
                if key in seen_keys:
                    continue
                seen_keys.add(key)
                rows.append(row)
    if not rows:
        raise SystemExit("hic redact PoC girdisi cikarilmadi")

    lines = [
        "# r16-r23 PoC girdileri; extract_poc_inputs.py ile mekanik uretilir.",
        "# <id>|<R/J/V>|<S/K/F/N>|<kaynak:satir:etiket>|hex(needle)|hex(girdi)",
        "# S=sir yok olmali K=alt-dize korunmali F=girdi byte-ayni V=ham JSON N=yalniz kapsam/JSON",
        f"# scanned_sources={len(sources)} redact_sources={red_sources} raw_cases={raw_count} cases={len(rows)} first_id={FIRST_ID}",
    ]
    critical_tags = 0
    for offset, row in enumerate(rows):
        ident = FIRST_ID + offset
        if ident > 999999:
            raise SystemExit("alti haneli kimlik alani doldu")
        label = str(row["label"])
        if "r23/" in label:
            critical_tags += 1
        needle = str(row["needle"]).encode("utf-8").hex()
        payload = str(row["input"]).encode("utf-8").hex()
        lines.append(f"{ident:06d}|{row['mode']}|{row['kind']}|{label}|{needle}|{payload}")
    with OUT.open("w", encoding="ascii", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")
    print(f"POC_INPUTS_EXTRACTED scanned={len(sources)} redact_sources={red_sources} "
          f"cases={len(rows)} r23_cases={critical_tags} path={OUT}")


if __name__ == "__main__":
    main()
