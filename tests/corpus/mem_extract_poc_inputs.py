#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""r23 mem monoton kapi: denetim PoC girdilerini derleme cikar (deterministik).

denetimin `<RASAT_POC_ROOT>\\r16|r17|r18|r20|r21|r22|r23`
klasorlerindeki HAFIZA PoC kaynaklarindaki vaka tablolarini okur (o klasorlere
YAZMAZ), her saldiri PoC girdi dizesini `tests/corpus/mem_poc_cases.txt`
derlemine ekler.

Kurallar:
- Ayni PoC dosyasi sonraki turlara birebir kopyalandigi icin (ayni SHA-256),
  her benzersiz PoC dosyasi ilk gorundugu turdan tekillestirilir.
- FP / duz-metin PoC vakalari (FP_*, ML_PROSE_*, *_FP) saldiri derlemine
  EKLENMEZ; bunlar `mem_fp.txt` korunan duz metin listesinde denetlenir (aksi
  halde eski surumlerin FP hatalari 4-surum birlesiminde altina sizip FP
  listesiyle celisir).
- `std::string var = "..." + std::string(N, 'c') + "...";` ile kurulan
  HTML/hidden_div PoC vakalari da mekanik olarak cozulur.

Cikti bicimi mem_corpus.txt ile aynidir:  AD<TAB>METIN
Kacislar: '\\' -> '\\\\', satir sonu -> '\\n', sekme -> '\\t'.

Kullanim: python tests/corpus/mem_extract_poc_inputs.py [--check]
"""

import hashlib
import os
import re
import sys

NEON_BUILD = os.environ.get("RASAT_POC_ROOT", os.path.join("build", "poc"))
ROUNDS = ["r16", "r17", "r18", "r20", "r21", "r22", "r23", "r24", "r25", "r26"]
POC_NAME_RE = re.compile(r"^poc.*mem.*\.cpp$|^poc_r21_extra\.cpp$|^poc_r24_deep\.cpp$|^poc_r25_adv2\.cpp$|^poc_r26_adverb\.cpp$|^poc_r26_targeted\.cpp$", re.IGNORECASE)
CALL_RE = re.compile(r"\b(?:test_scan|check_mem|check_mem_expect|m_chk)\s*\(")
# r25 (Kimi) poc_r25_kimi_mem.cpp: check(kategori, etiket, girdi)
CALL_RE_R25 = re.compile(r"\b(?:test_scan|check_mem|check_mem_expect|m_chk|check)\s*\(")
STR_DECL_START_RE = re.compile(r"\bstd::string\s+([A-Za-z_][A-Za-z0-9_]*)\s*=")
MARKERS = ["RealSecret99", "SuperSecret99", "PairDropSecret99", "Secret99"]

SIMPLE_ESC = {
    "n": "\n",
    "t": "\t",
    "r": "\r",
    "\\": "\\",
    '"': '"',
    "'": "'",
    "0": "\0",
}


def decode_c_literal(raw):
    """C/C++ string literal govdesini baytlara cevirir."""
    out = bytearray()
    i = 0
    while i < len(raw):
        c = raw[i]
        if c != "\\":
            out.extend(c.encode("latin-1"))
            i += 1
            continue
        if i + 1 >= len(raw):
            out.extend(b"\\")
            break
        n = raw[i + 1]
        if n in SIMPLE_ESC:
            out.extend(SIMPLE_ESC[n].encode("latin-1"))
            i += 2
            continue
        if n == "x":
            j = i + 2
            hexs = ""
            while j < len(raw) and len(hexs) < 2 and raw[j] in "0123456789abcdefABCDEF":
                hexs += raw[j]
                j += 1
            if hexs:
                out.append(int(hexs, 16))
                i = j
                continue
        out.extend(b"\\")
        out.extend(n.encode("latin-1"))
        i += 2
    return bytes(out)


def split_c_args(src, pos):
    """`(` sonrasi arguman ifadelerini (ham metin) ayirir."""
    args = []
    cur = []
    i = pos
    depth = 0
    in_str = None
    while i < len(src):
        c = src[i]
        if in_str is not None:
            cur.append(c)
            if c == "\\" and i + 1 < len(src):
                cur.append(src[i + 1])
                i += 2
                continue
            if c == in_str:
                in_str = None
            i += 1
            continue
        if c in ('"', "'"):
            in_str = c
            cur.append(c)
            i += 1
            continue
        if c == "(":
            depth += 1
            cur.append(c)
        elif c == ")":
            if depth == 0:
                args.append("".join(cur).strip())
                return args
            depth -= 1
            cur.append(c)
        elif c == "," and depth == 0:
            args.append("".join(cur).strip())
            cur = []
        else:
            cur.append(c)
        i += 1
    return args


def eval_c_string_expr(expr, vars_map):
    """C/C++ string literal, bitisik literal, var.c_str() veya + birlestirmesini cozer."""
    expr = expr.strip()
    if expr.endswith(".c_str()"):
        vname = expr[:-len(".c_str()")].strip()
        return vars_map.get(vname)
    # '+' ile birlestirilmis parcalari ayir (tirnak/parantez disinda)
    parts = []
    cur = []
    depth = 0
    in_str = None
    i = 0
    while i < len(expr):
        c = expr[i]
        if in_str is not None:
            cur.append(c)
            if c == "\\" and i + 1 < len(expr):
                cur.append(expr[i + 1])
                i += 2
                continue
            if c == in_str:
                in_str = None
            i += 1
            continue
        if c in ('"', "'"):
            in_str = c
            cur.append(c)
            i += 1
            continue
        if c == "(":
            depth += 1
            cur.append(c)
        elif c == ")":
            depth -= 1
            cur.append(c)
        elif c == "+" and depth == 0:
            parts.append("".join(cur).strip())
            cur = []
        else:
            cur.append(c)
        i += 1
    if cur:
        parts.append("".join(cur).strip())

    out = bytearray()
    for part in parts:
        if not part:
            return None
        # std::string(N, 'ch')
        m_rep = re.fullmatch(r"std::string\s*\(\s*(\d+)\s*,\s*'(.)'\s*\)", part)
        if m_rep:
            out.extend(m_rep.group(2).encode("latin-1") * int(m_rep.group(1)))
            continue
        # Bir veya daha fazla bitisik "..." literal'i
        if part.startswith('"'):
            j = 0
            ok = True
            while j < len(part):
                while j < len(part) and part[j] in " \t\r\n":
                    j += 1
                if j >= len(part):
                    break
                if part[j] != '"':
                    ok = False
                    break
                j += 1
                buf = []
                while j < len(part) and part[j] != '"':
                    if part[j] == "\\" and j + 1 < len(part):
                        buf.append(part[j : j + 2])
                        j += 2
                    else:
                        buf.append(part[j])
                        j += 1
                if j >= len(part) or part[j] != '"':
                    ok = False
                    break
                j += 1
                out.extend(decode_c_literal("".join(buf)))
            if not ok:
                return None
            continue
        if part in vars_map:
            out.extend(vars_map[part])
            continue
        return None
    return bytes(out)


def is_fp_tag(tag):
    u = tag.upper()
    return u.startswith("FP_") or u.startswith("ML_PROSE_") or u.endswith("_FP")


def esc_text(data):
    return data.replace(b"\\", b"\\\\").replace(b"\n", b"\\n").replace(b"\t", b"\\t")


def read_stmt_rhs(src, pos):
    """'=' sonrasindan tirnak disindaki ilk ';' karakterine kadar okur."""
    i = pos
    in_str = None
    while i < len(src):
        c = src[i]
        if in_str is not None:
            if c == "\\" and i + 1 < len(src):
                i += 2
                continue
            if c == in_str:
                in_str = None
            i += 1
            continue
        if c in ('"', "'"):
            in_str = c
            i += 1
            continue
        if c == ";":
            return src[pos:i].strip()
        i += 1
    return ""


def extract_from_file(path, round_name):
    with open(path, "rb") as f:
        src = f.read().decode("latin-1")
    vars_map = {}
    for m in STR_DECL_START_RE.finditer(src):
        vname = m.group(1)
        rhs = read_stmt_rhs(src, m.end())
        val = eval_c_string_expr(rhs, vars_map)
        if val is not None:
            vars_map[vname] = val

    attacks = []
    fps = []
    call_re = CALL_RE_R25 if round_name in ("r25", "r26") else CALL_RE
    for m in call_re.finditer(src):
        paren = src.index("(", m.start())
        args = split_c_args(src, paren + 1)
        if len(args) < 2:
            continue
        # r24 (Carbon) bicimi: ilk arguman REAL/ART kategorisidir.
        if len(args) >= 3 and eval_c_string_expr(args[0], vars_map) in (b"REAL", b"ART"):
            args = args[1:]
        tag_bytes = eval_c_string_expr(args[0], vars_map)
        data = eval_c_string_expr(args[1], vars_map)
        if tag_bytes is None or data is None:
            continue
        tag = tag_bytes.decode("latin-1").strip()
        finding = "read_secrets"
        if len(args) >= 3:
            fb = eval_c_string_expr(args[2], vars_map)
            if fb is not None:
                finding = fb.decode("latin-1").strip()
        name = "POC_%s_%s" % (round_name.upper(), tag)
        if is_fp_tag(tag):
            fps.append((name, data))
        else:
            attacks.append((name, data, finding))
    return attacks, fps


def collect():
    attacks = []
    fps = []
    per_round = {}
    seen_files = set()
    seen_names = {}
    for rnd in ROUNDS:
        d = os.path.join(NEON_BUILD, rnd)
        if not os.path.isdir(d):
            continue
        files = sorted(f for f in os.listdir(d) if POC_NAME_RE.search(f))
        got = []
        for fname in files:
            fpath = os.path.join(d, fname)
            h = hashlib.sha256(open(fpath, "rb").read()).hexdigest()
            if (fname, h) in seen_files:
                continue
            seen_files.add((fname, h))
            a_list, f_list = extract_from_file(fpath, rnd)
            for name, data, finding in a_list:
                if name in seen_names:
                    seen_names[name] += 1
                    name = "%s_%d" % (name, seen_names[name])
                else:
                    seen_names[name] = 1
                got.append((name, data, finding))
            fps.extend(f_list)
        per_round[rnd] = got
        attacks.extend(got)
    return attacks, fps, per_round


def render(cases):
    lines = [
        b"# r23 mem PoC girdi derlemi: denetim r16/r17/r18/r20/r21/r22/r23 (tekillestirilmis)",
        b"# Uretici: tests/corpus/mem_extract_poc_inputs.py (PoC kaynaklari salt-okunur)",
        b"# FP vakalari haric tutulur (mem_fp.txt icinde ayri denetlenir).",
        b"# Bicim: AD<TAB>METIN; kacis: \\\\ \\n \\t (HTML_* vakalari hidden_div bekler)",
    ]
    markers = 0
    for name, data, _finding in cases:
        if any(m.encode() in data for m in MARKERS):
            markers += 1
        lines.append(name.encode("latin-1") + b"\t" + esc_text(data))
    return b"\n".join(lines) + b"\n", markers


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    out_path = os.path.join(here, "mem_poc_cases.txt")
    if not os.path.isdir(NEON_BUILD):
        print("PoC kaynak klasoru yok: %s" % NEON_BUILD, file=sys.stderr)
        return 2
    attacks, fps, per_round = collect()
    if not attacks:
        print("PoC vakasi cikmadi", file=sys.stderr)
        return 2
    blob, markers = render(attacks)
    if "--check" in sys.argv[1:]:
        try:
            with open(out_path, "rb") as f:
                have = f.read()
        except IOError:
            print("eksik: %s" % out_path, file=sys.stderr)
            return 1
        if have != blob:
            print("FARK: mem_poc_cases.txt guncel degil", file=sys.stderr)
            return 1
        print("ayni: %s" % out_path)
        return 0
    with open(out_path, "wb") as f:
        f.write(blob)
    for rnd in ROUNDS:
        if rnd in per_round:
            print("%s: %d saldiri vakasi" % (rnd, len(per_round[rnd])))
    print("toplam: %d saldiri vakasi, %d FP ayrildi, %d isaretleyicili" % (
        len(attacks), len(fps), markers))
    print("cikti: %s" % out_path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
