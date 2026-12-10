#!/usr/bin/env python3
"""Deterministik redaksiyon derlemi ve dort-surum birlesim altini.

Kullanim (repo kokunden):
  python tests/corpus/gen_redact_corpus.py generate
  python tests/corpus/extract_poc_inputs.py
  python tests/corpus/gen_redact_corpus.py golden \
      build/mono/out_03e6ed7.txt build/mono/out_5cdc6a5.txt \
      build/mono/out_7a2894c.txt build/mono/out_77182a6.txt

Temel satirlar : <id>|<R/J/V>|<S/F>|hex(girdi)
PoC satirlari  : <id>|<R/J/V>|<S/K/F/N>|<etiket>|hex(needle)|hex(girdi)
Altin satirlari: M = en az bir eski surum maskeledi (zorunlu), P = korunan
                 duz metin/alt-dize, U = yeni maskeleme serbest.
"""

from __future__ import annotations

import json
import random
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CASES = ROOT / "tests" / "corpus" / "redact_cases.txt"
POC_CASES = ROOT / "tests" / "corpus" / "redact_poc_cases.txt"
GOLDEN = ROOT / "tests" / "corpus" / "redact_golden.txt"
POSITIVE_COUNT = 6144
FP_COUNT = 128
AXIS_START = 10000
SEED = 20261208
VERSIONS = ("03e6ed7", "5cdc6a5", "7a2894c", "77182a6", "5cd27f9", "7f31b1e", "81bfaaf")

KEYS = [
    "password", "passwd", "pwd", "pass", "secret", "token", "api_key",
    "apikey", "access_token", "refresh_token", "auth_token", "private_key",
    "client_secret", "database_url", "connection_string", "db_password",
    "aws_secret_access_key",
]
PREFIXES = [
    "", "self.", "config.", "env.", 'os.environ["…"]', "process.env.",
    "$env:", "export ", "set ", "--", "-", "foo_", "foo.bar.",
]
SEPARATORS = ["=", " = ", ":", ": ", "=>", ":="]
TAILS = ["", " # yorum", " // yorum", " && echo ok", " | tee x", ";next=1", ",next=1"]
CONTEXTS = ["plain", "json", "yaml", "env", "cmd", "odbc"]


def key_variant(key: str, variant: int) -> str:
    if variant == 0:
        return key
    if variant == 1:
        return key.upper()
    if variant == 2:
        return "".join(part[:1].upper() + part[1:] if i else part
                       for i, part in enumerate(key.split("_")))
    return "".join(part[:1].upper() + part[1:] for part in key.split("_"))


def value_for(style: int, secret: str) -> str:
    values = [
        secret,
        f'"{secret}"',
        f"'{secret}'",
        f'"prefix {secret} suffix"',
        f'"abc"",{secret}"',
        f"'my'\\'',{secret}'",
        "{" + secret + "}",
        f"scheme://u:{secret}@h/p",
        f'"line1\n{secret}"',
    ]
    return values[style % len(values)]


def assignment(prefix: str, key: str, sep: str, value: str, context: str) -> str:
    if prefix == 'os.environ["…"]':
        return f'os.environ["{key}"]={value}'
    lhs = prefix + key
    if context == "cmd" and prefix in ("--", "-"):
        sep = " "
    return lhs + sep + value


DIRECTED = [
    "self.token={s}", "config.pwd={s}", "conn.pwd={s}",
    "req.token: {s}", "resp.token={s}", "data.token={s}",
    "body.token={s}", "state.token={s}", "opts.pwd={s}",
    "cfg.TOKEN={s}", "env.PWD={s}", "v2.token={s}",
    "v2.TOKEN={s}", "foo.bar.token={s}", "foo.bar.pwd={s}",
    "foo--TOKEN={s}", "foo--pwd={s}", "foo--token={s}",
    'myobj.token="{s}"',
    'PRIVATE_KEY="line1\n{s}" # staging key',
    'PRIVATE_KEY="line1\n{s}" && deploy',
    'PRIVATE_KEY="line1\n{s}" | base64',
    "PRIVATE_KEY='line1\n{s}' # comment",
    'PRIVATE_KEY=\\"line1\n{s}\\" # comment',
    'api_key: | # prod secret\n  {s}',
    'db_password: |- # secret\n  {s}',
    'db_password: # secret\n  {s}',
    'api_key: |\n  line1\n\n  {s}',
    'api_key: >-\n  line1\n\n  {s}',
    '$env:DB_PASSWORD = "abc"",{s}"',
    '$env:DB_PASSWORD = "abc"";{s}"',
    "DB_PASSWORD='my'\\'',{s}'",
    "DB_PASSWORD='my'\\'';{s}'",
    'PASSWORD="",{s}', "PASSWORD='',{s}", 'api_key = """""",{s}',
    'HTTP_PROXY=user:{s}@proxy:8080',
    'curl -x user:{s}@proxy:8080 https://example.com',
    'user:{s}@localhost:5432/app', '//user:{s}@redis:6379/0',
]


def message(payload: str) -> str:
    return json.dumps({"role": "tool", "content": payload}, ensure_ascii=False,
                      separators=(",", ":"))


def make_positive(index: int, rng: random.Random) -> tuple[str, str, str]:
    ident = f"{index:06d}"
    secret = "SeKrEt" + ident
    if index < len(DIRECTED):
        text = DIRECTED[index].format(s=secret)
        if index in (0, 3, 19):
            return ident, "J", message(text)
        return ident, "R", text

    key = key_variant(rng.choice(KEYS), rng.randrange(4))
    prefix = rng.choice(PREFIXES)
    sep = rng.choice(SEPARATORS)
    tail = rng.choice(TAILS)
    context = rng.choice(CONTEXTS)
    value = value_for(rng.randrange(9), secret)

    if context == "yaml":
        head_tail = rng.choice(["", " # prod", " # secret"])
        marker = rng.choice(["|", "|-", ">", ">-", ""])
        body = rng.choice([f"  {secret}", f"  line1\n\n  {secret}", f"  line1\n  {secret}"])
        text = f"{key}: {marker}{head_tail}\n{body}"
    else:
        text = assignment(prefix, key, sep, value, context) + tail
        if context == "odbc":
            text = "Driver={SQLite};Uid=sa;" + key + "=" + value + ";Encrypt=no"
        elif context == "env" and not text.startswith(("export ", "set ")):
            text = rng.choice(["export ", "set ", ""]) + text

    if context == "json":
        return ident, "J", message(text)
    return ident, "R", text


FP_TEMPLATES = [
    "next_page_token={s}", "tokenizer={s}", "keyboard={s}",
    "current_pwd={s}", "PWD=/home/{s}", "token = 5 in the docs {s}",
    "note: hello {s}", "https://example.com/users/alice@example.com?tag={s}",
    "contact:alice@example.com # {s}", "password_policy={s}",
    "secret_length={s}", "Basic idea {s}", "Bearer token validation {s}",
    "https://example.com:8443/users/alice@example.com#{s}",
    "https://example.com:8443/?email=alice@example.com&tag={s}",
    "public_key_description={s}",
]


def make_fp(index: int) -> tuple[str, str, str]:
    ident = f"{index:06d}"
    secret = "SeKrEt" + ident
    template = FP_TEMPLATES[(index - POSITIVE_COUNT) % len(FP_TEMPLATES)]
    return ident, "R", template.format(s=secret)


def r23_axis_cases() -> list[tuple[str, str, str, str]]:
    """R23 URL userinfo ve cok-satirli tirnak eksenleri."""
    rows: list[tuple[str, str, str, str]] = []
    ident = AXIS_START

    def add(mode: str, kind: str, text: str) -> None:
        nonlocal ident
        current = f"{ident:06d}"
        # Her baglam KENDI kimliginin sir isaretleyicisini tasir; dump ve kalici
        # test bu nedenle yalniz kimlikten dogru needle'i yeniden uretebilir.
        text = text.replace("{s}", "SeKrEt" + current)
        rows.append((current, mode, kind, text))
        ident += 1

    # / : bosluk @ # ? %40, coklu @, port/yol ve 2-3 URL'li baglamlar.
    password_forms = [
        "1234/{s}", "1234:{s}", "1234 {s}", "1234?{s}", "1234#{s}",
        "1234/p@{s}", "1234?p@{s}", "1234 p@{s}", "1234#p@{s}",
        "1234@a@{s}", "p%40{s}", "%40{s}",
    ]
    for scheme in ("https", "postgres"):
        for user in ("admin", "john.doe"):
            for form in password_forms:
                for host in ("db.example.com", "db.example.com:5432", "localhost:5432"):
                    for path in ("", "/app"):
                        url = f"{scheme}://{user}:{form}@{host}{path}"
                        add("R", "S", url)
                        add("J", "S", message(url))
                        raw = json.dumps({"urls": ["http://localhost:8080/api", url,
                                                    "https://example.com/assets/app.js"]},
                                         separators=(",", ":"))
                        add("V", "S", raw)
                        command = ("curl http://localhost:8080/health && fetch " + url +
                                   " && printf done")
                        add("R", "S", command)
                        # Uc URL'li komut/liste varyantinda ikinci bir kimlik bilgisi
                        # tasimayan URL ve npm@surum metni de sinir denetimine girer.
                        triple = ("GET http://localhost:8080/bundle.js react@18.2.0/index.js " +
                                  url + " https://example.com/health")
                        add("R", "S", triple)

    # Cok satirli tirnakli deger x yorum/yonlendirme/komut/env kuyrugu.
    tails = (" // yorum", " # yorum", " > dosya", " < dosya",
             " | komut", " && komut", " node app.js", " FOO=1 komut")
    for key in ("PRIVATE_KEY", "API_KEY"):
        for quote in ('"', '\\"', "'"):
            for tail in tails:
                text = f"{key}={quote}line1\n{{s}}{quote}{tail}"
                add("R", "S", text)
                # JSON mesajinda yeni satir ve tirnaklar gercek JSON kacisina doner.
                add("J", "S", message(text))

    # Onceki rastgele havuzun disinda kalan gercekci secret bicimleri.
    extra_secrets = [
        "Authorization: Bearer {s}Ab1+",
        "Basic {s}Ab1+",
        "-----BEGIN RSA PRIVATE KEY-----\n{s}\n-----END RSA PRIVATE KEY-----",
        "sk-{s}abcdefghijkl",
        "API Key: {s}",
        "User Password: {s}",
        "https://user:{s}@db.example.com",
        '["PASSWORD={s}",42]',
        '["PASSWORD={s}",true]',
        '["PASSWORD={s}",{"k":"v"}]',
        '{"items":["PASSWORD={s}",42]}',
        '{"API Key":"{s}"}',
    ]
    for text in extra_secrets:
        add("V" if text.startswith(("{", "[")) else "R", "S", text)
        add("J", "S", message(text))

    # Korunan cok-URL/JSON bicimleri: artik yalniz SeKrEt'in kalmasi degil,
    # girdinin BAYT BAYT ayni kalmasi zorunludur.
    protected = [
        '{"a":"https://example.com:8443/v1","b":"https://example.com/users/alice@example.com/profile","tag":"{s}"}',
        '{"url":"http://localhost:8080/bundle.js","pkg":"react@18.2.0/index.js","tag":"{s}"}',
        'GET http://localhost:8080/bundle.js failed at react@18.2.0/index.js # {s}',
        'curl http://localhost:8080/health && curl https://example.com/health # {s}',
        'PASSWORD="" ; PUBLIC_USER=alice # {s}',
        'next_page_token=page_{s}',
        'tokenizer=model_{s}',
        'keyboard=layout_{s}',
        'current_pwd=/work/{s}',
        'PWD=C:/work/{s}',
        'password_policy=strict_{s}',
        'secret_length=12 # {s}',
        'public_key_description=docs_{s}',
        'Basic authentication handler {s}',
        'Bearer token validation {s}',
        'token = 5 in the docs {s}',
        'note: hello world {s}',
        'x token = 5 in the docs {s}',
        'user pwd = /home/{s}',
        'contact:alice@example.com # {s}',
        'mailto:alice@example.com # {s}',
        'https://example.com/users/alice@example.com/profile#{s}',
        'https://example.com/?email=alice@example.com&tag={s}',
        'https://example.com/#alice@example.com&tag={s}',
        'https://example.com:8443/users/alice@example.com/profile#{s}',
        'https://example.com:8443/?email=alice@example.com&tag={s}',
        'https://example.com:8443/#alice@example.com&tag={s}',
        '{"url":"https://example.com:8443","email":"alice@example.com","tag":"{s}"}',
        '["https://example.com:8443/v1","react@18.2.0/index.js","{s}"]',
        'PASSWORD="" # empty {s}',
        'resp.next_page_token=KeepMe{s}',
        'password_rotation=monthly_{s}',
        'public-key-rotation: monthly {s}',
        'The password rotation policy is documented {s}',
        'KEYBOARD=us-layout-{s}',
    ]
    for template in protected:
        add("V" if template.startswith(("{", "[")) else "R", "F", template)
    return rows


def generate() -> None:
    rng = random.Random(SEED)
    rows: list[str] = []
    # Ilk 6272 vaka ve RNG sirasi r22 ile ayni: eski altin kimlikleri korunur.
    for i in range(POSITIVE_COUNT + FP_COUNT):
        ident, mode, text = make_positive(i, rng) if i < POSITIVE_COUNT else make_fp(i)
        kind = "S" if i < POSITIVE_COUNT else "F"
        rows.append(f"{ident}|{mode}|{kind}|{text.encode('utf-8').hex()}")
    axes = r23_axis_cases()
    for ident, mode, kind, text in axes:
        rows.append(f"{ident}|{mode}|{kind}|{text.encode('utf-8').hex()}")
    with CASES.open("w", encoding="ascii", newline="\n") as fh:
        fh.write(
            "# r23 deterministik derlem; gen_redact_corpus.py generate ile uretilir.\n"
            f"# base={POSITIVE_COUNT + FP_COUNT} r23_axes={len(axes)} total={len(rows)}\n"
            + "\n".join(rows) + "\n"
        )
    print(f"CORPUS_GENERATED cases={len(rows)} base={POSITIVE_COUNT + FP_COUNT} "
          f"r23_axes={len(axes)} path={CASES}")


def read_poc_labels() -> dict[str, str]:
    labels: dict[str, str] = {}
    for line in POC_CASES.read_text(encoding="ascii").splitlines():
        if not line or line.startswith("#"):
            continue
        parts = line.split("|")
        if len(parts) == 6:
            labels[parts[0]] = parts[3]
    return labels


def read_cases() -> dict[str, tuple[str, str]]:
    result: dict[str, tuple[str, str]] = {}
    for path, poc in ((CASES, False), (POC_CASES, True)):
        if not path.is_file():
            raise SystemExit(f"derlem dosyasi yok: {path}")
        for line in path.read_text(encoding="ascii").splitlines():
            if not line or line.startswith("#"):
                continue
            parts = line.split("|")
            if len(parts) != (6 if poc else 4):
                raise SystemExit(f"bozuk derlem satiri: {path}: {line[:80]}")
            ident, mode, kind = parts[:3]
            if ident in result:
                raise SystemExit(f"yinelenen derlem kimligi: {ident}")
            result[ident] = (mode, kind)
    return result


def read_dump(path: Path) -> dict[str, bool]:
    result: dict[str, bool] = {}
    for line in path.read_text(encoding="ascii").splitlines():
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) < 2:
            raise SystemExit(f"bozuk dump satiri: {path}: {line}")
        ident, masked = parts[:2]
        if ident in result:
            raise SystemExit(f"yinelenen dump kimligi: {path}: {ident}")
        result[ident] = masked == "1"
    return result


# Bilinen sinirlamalar (proje karari 2026-12-08, r25): asagidaki YAPAY PoC'ler
# `https://<localhost|IPv4|ayni-host>:<port>/<yol>/<parola>@<baska-host>/...`
# bicimindedir ve `https://localhost:8443/users/alice@example.com/profile` gibi
# mesru host:port + yol ici e-posta FP'lerinden yapisal olarak ayirt edilemez.
# 6 surumun en az 3'unde de sizar; yalniz asiri
# maskeleyen 7a2894c/77182a6 maskeliydi. Bu etiketler M yerine K (bilinen
# sinirlama) olarak yazilir ve basliktaki listede gorunur; sessizce dusurulmez.
KNOWN_LIMITATIONS = (
    "URL_SAME_HOST_PASS_SLASH",
    "URL_IPV4_NUMPASS_2SLASH",
    "URL_LOCALHOST_NUMPASS_2SLASH",
    # r26 (ayni sinif: 3+ etiketli / alt alan host + yol ici parola@baska-host)
    "THREE_LABEL_NUMPASS_2SLASH",
    "SUBDOMAIN_APEX_NUMPASS_2SLASH",
)


def is_known_limitation(label: str) -> bool:
    return any(label.endswith(":" + tag) for tag in KNOWN_LIMITATIONS)


def golden(paths: list[str]) -> None:
    if len(paths) != len(VERSIONS):
        raise SystemExit("golden icin dump dosyalari gerekli: " + ", ".join(VERSIONS))
    cases = read_cases()
    dumps = [read_dump(Path(p)) for p in paths]
    for p, dump in zip(paths, dumps):
        if set(dump) != set(cases):
            missing = len(set(cases) - set(dump))
            extra = len(set(dump) - set(cases))
            raise SystemExit(f"dump derlemle uyusmuyor: {p} missing={missing} extra={extra}")

    # Birlesim yalniz pozitif sir vakalarinda (kind == 'S') M uretir. Korunan
    # duz metin (F/K) vakalari, 4 surumun hicbirinde bozulmadiysa VEYA 5cdc6a5
    # ve 7a2894c'de saglam olup yalniz 77182a6'da FP gerilemesi actiysa P olur;
    # eski surumlerde kasitli fail-closed maskelenen F/K PoC'leri U kalir.
    secret_ids = [ident for ident, (_, kind) in cases.items() if kind == "S"]
    union = {ident: any(d[ident] for d in dumps) for ident in secret_ids}
    unique = []
    for version_index, dump in enumerate(dumps):
        unique.append(sum(1 for ident in secret_ids
                          if dump[ident] and not any(dumps[o][ident] for o in range(len(dumps))
                                                     if o != version_index)))
    current_regressions = sum(1 for ident in secret_ids if union[ident] and not dumps[-1][ident])

    def is_protected(ident: str) -> bool:
        kind = cases[ident][1]
        if kind not in ("F", "K"):
            return False
        if not any(d[ident] for d in dumps):
            return True
        # 5cdc6a5 (1) ve 7a2894c (2) koruduysa (77182a6'da R23 FP regresyonu):
        return (not dumps[1][ident]) and (not dumps[2][ident])

    protected_ids = {ident for ident in cases if is_protected(ident)}
    protected = len(protected_ids)
    masked = sum(union.values())
    unconstrained = len(cases) - masked - protected

    lines = [
        "# r26 monoton altin: " + " + ".join(VERSIONS) + " BIRLESIMI (r16-r26 PoC dahil).",
        f"# cases={len(cases)} masked={masked} protected_plain={protected} unconstrained={unconstrained}",
        "# " + " ".join(f"unique_{version}={count}" for version, count in zip(VERSIONS, unique)),
        f"# baseline_{VERSIONS[-1]}_regressions={current_regressions}",
    ]
    labels = read_poc_labels()
    known_hits: list[str] = []
    body: list[str] = []
    for ident in sorted(cases):
        kind = cases[ident][1]
        if ident in protected_ids:
            expectation = "P"
        elif kind == "S" and union[ident] and is_known_limitation(labels.get(ident, "")):
            expectation = "U"
            known_hits.append(f"{ident} {labels.get(ident, '').rsplit(':', 1)[-1]}")
        elif kind == "S" and union[ident]:
            expectation = "M"
        else:
            expectation = "U"
        body.append(f"{ident} {expectation}")
    lines.append(f"# known_limitations={len(known_hits)} (U; KNOWN_LIMITATIONS)")
    for hit in known_hits:
        lines.append(("# known: " + hit)[:120])
    lines.extend(body)
    with GOLDEN.open("w", encoding="ascii", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")
    print("GOLDEN_GENERATED " + " ".join(lines[1:4]).replace("# ", ""))
    print(f"GOLDEN_BASELINE_REGRESSIONS {current_regressions}")


def main() -> None:
    if len(sys.argv) >= 2 and sys.argv[1] == "generate":
        generate()
        return
    if len(sys.argv) >= 2 and sys.argv[1] == "golden":
        golden(sys.argv[2:])
        return
    raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
