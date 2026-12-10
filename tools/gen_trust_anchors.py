#!/usr/bin/env python3
"""certifi cacert.pem -> BearSSL br_x509_trust_anchor dizisi (src/platform/trust_anchors.c).

Yalniz su kok sertifikalar alinir (SHA-256 pin ile dogrulanir):
  GTS Root R1, GTS Root R2, GTS Root R3, GTS Root R4,
  GlobalSign Root CA - R3, ISRG Root X1, ISRG Root X2

Kullanim:
  python tools/gen_trust_anchors.py [cacert.pem] [-o src/platform/trust_anchors.c]

cryptography paketi varsa onu kullanir; yoksa DER'i elle ayristirir (kucuk parser).
cikti: br_x509_trust_anchor rasat_trust_anchors[] + rasat_trust_anchors_num.
"""

import argparse
import base64
import hashlib
import os
import sys

# (etiket, sha256 parmak izi) -- parmak izi eslesmesi birincil kimliktir.
PINS = {
    "GTS Root R1": "d947432abde7b7fa90fc2e6b59101b1280e0e1c7e4e40fa3c6887fff57a7f4cf",
    "GTS Root R2": "8d25cd97229dbf70356bda4eb3cc734031e24cf00fafcfd32dc76eb5841c7ea8",
    "GTS Root R3": "34d8a73ee208d9bcdb0d956520934b4e40e69482596e8b6f73c8426b010a6f48",
    "GTS Root R4": "349dfa4058c5e263123b398ae795573c4e1313c83fe68f93556cd5e8031b3c7d",
    "GlobalSign Root CA - R3": "cbb522d7b7f127ad6a0113865bdf1cd4102e7d0759af635a7cf4720dc963c53b",
    "ISRG Root X1": "96bcec06264976f37460779acf28c5a7cfe8a3c0aae11a8ffcee05c0bddf08c6",
    "ISRG Root X2": "69729b8e15a86efc177a57afb7171dfc64add28c2fca8cf1507e34453ccb1470",
}
LABELS = list(PINS.keys())

DEFAULT_CACERT = os.path.join(
    os.path.expanduser("~"), "miniconda3", "Lib", "site-packages", "certifi", "cacert.pem"
)
DEFAULT_OUT = os.path.join("src", "platform", "trust_anchors.c")

# BearSSL br_ec_curve katsayilari (bearssl_ec.h)
EC_CURVES = {"secp256r1": 23, "secp384r1": 24, "secp521r1": 25}


# ---------------------------------------------------------------- PEM ayristirma


def read_pem_certificates(path):
    """PEM dosyasindan DER sertifika listesi dondurur."""
    with open(path, "rb") as f:
        data = f.read()
    out = []
    marker = b"-----BEGIN CERTIFICATE-----"
    endmark = b"-----END CERTIFICATE-----"
    pos = 0
    while True:
        s = data.find(marker, pos)
        if s < 0:
            break
        e = data.find(endmark, s)
        if e < 0:
            break
        body = data[s + len(marker):e]
        try:
            out.append(base64.b64decode(b"".join(body.split())))
        except Exception:
            pass
        pos = e + len(endmark)
    return out


# ------------------------------------------------------- cryptography (tercih 1)


def parse_with_cryptography(der_list, by_pin):
    from cryptography import x509
    from cryptography.hazmat.primitives.asymmetric import ec, rsa
    from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

    found = {}
    for label, der in by_pin.items():
        cert = x509.load_der_x509_certificate(der)
        pub = cert.public_key()
        item = {"label": label, "dn": cert.subject.public_bytes()}
        try:
            bc = cert.extensions.get_extension_for_class(x509.BasicConstraints).value
            item["ca"] = bool(bc.ca)
        except Exception:
            # BasicConstraints yok: RFC 5280 geregi CA degil. DER yolundaki
            # varsayilanla AYNI olmali (iki yol ayni sertifikaya ayni cA degeri verir).
            item["ca"] = False
        if isinstance(pub, rsa.RSAPublicKey):
            n = pub.public_numbers().n
            e = pub.public_numbers().e
            item["type"] = "RSA"
            item["n"] = n.to_bytes((n.bit_length() + 7) // 8, "big")
            item["e"] = e.to_bytes((e.bit_length() + 7) // 8, "big")
        elif isinstance(pub, ec.EllipticCurvePublicKey):
            item["type"] = "EC"
            item["curve"] = pub.curve.name
            item["q"] = pub.public_bytes(Encoding.X962, PublicFormat.UncompressedPoint)
        else:
            continue
        found[label] = item
    return found


# ------------------------------------------------------ elle DER (yedek yol)


def _tlv(buf, i):
    """(tag, tlv_start, value_start, value_end) dondurur."""
    start = i
    tag = buf[i]
    i += 1
    b = buf[i]
    i += 1
    if b < 0x80:
        ln = b
    else:
        n = b & 0x7F
        ln = 0
        for _ in range(n):
            ln = (ln << 8) | buf[i]
            i += 1
    return tag, start, i, i + ln


def _oid_str(raw):
    if not raw:
        return ""
    parts = [str(raw[0] // 40), str(raw[0] % 40)]
    v = 0
    for b in raw[1:]:
        v = (v << 7) | (b & 0x7F)
        if not b & 0x80:
            parts.append(str(v))
            v = 0
    return ".".join(parts)


def _asn1_int(buf, start):
    t, ts, vs, ve = _tlv(buf, start)
    return int.from_bytes(buf[vs:ve], "big"), ve


def _basic_constraints_ca(buf, start, end):
    """extnValue (OCTET STRING icerigi) -> BasicConstraints SEQUENCE icindeki cA.

    BasicConstraints ::= SEQUENCE { cA BOOLEAN DEFAULT FALSE, pathLenConstraint ... }
    BOOLEAN yoksa varsayilan FALSE'tur.
    """
    if start >= end:
        return False
    t, ts, vs, ve = _tlv(buf, start)  # SEQUENCE
    if ve > end:
        ve = end
    if vs >= ve:
        return False
    ft, fs_, fvs, fve = _tlv(buf, vs)  # ilk eleman
    if ft != 0x01:  # BOOLEAN degil (pathLen INTEGER) -> cA varsayilan FALSE
        return False
    return any(buf[fvs:fve])


def _extensions_ca(buf, start, end):
    """[3] EXPLICIT Extensions icinden BasicConstraints (2.5.29.19) cA degerini alir."""
    t, ts, vs, ve = _tlv(buf, start)  # SEQUENCE OF Extension
    if ve > end:
        ve = end
    i = vs
    while i < ve:
        et, es, evs, eve = _tlv(buf, i)  # Extension ::= SEQUENCE
        if eve > ve:
            eve = ve
        j = evs
        ot, ots, ovs, ove = _tlv(buf, j)  # extnID OID
        oid = _oid_str(buf[ovs:ove])
        j = ove
        ct, cts, cvs, cve2 = _tlv(buf, j)
        if ct == 0x01:  # critical BOOLEAN DEFAULT FALSE (opsiyonel)
            j = cve2
            ct, cts, cvs, cve2 = _tlv(buf, j)
        if ct == 0x04 and oid == "2.5.29.19":  # extnValue OCTET STRING
            return _basic_constraints_ca(buf, cvs, cve2)
        i = eve
    return False


def _parse_spki(buf, start):
    """SPKI -> ('RSA', (n, e)) veya ('EC', (curve_name, point))."""
    t, ts, vs, ve = _tlv(buf, start)  # SEQUENCE
    at, ats, avs, ave = _tlv(buf, vs)  # AlgorithmIdentifier
    oid_t, oids, oidvs, oidve = _tlv(buf, avs)
    oid = _oid_str(buf[oidvs:oidve])
    curve_oid = None
    if oidve < ave:
        t2, t2s, t2vs, t2ve = _tlv(buf, oidve)
        if t2 == 0x06:
            curve_oid = _oid_str(buf[t2vs:t2ve])
    bt, bts, bvs, bve = _tlv(buf, ave)  # subjectPublicKey BIT STRING
    bits = buf[bvs:bve]
    if bits and bits[0] == 0:
        bits = bits[1:]
    if oid == "1.2.840.113549.1.1.1":
        # bits = RSAPublicKey SEQUENCE
        t, s, vs2, ve2 = _tlv(bits, 0)
        n, after_n = _asn1_int(bits, vs2)
        e, _ = _asn1_int(bits, after_n)
        return "RSA", (n, e)
    if oid == "1.2.840.10045.2.1":
        cmap = {
            "1.2.840.10045.3.1.7": "secp256r1",
            "1.3.132.0.34": "secp384r1",
            "1.3.132.0.35": "secp521r1",
        }
        if curve_oid in cmap:
            return "EC", (cmap[curve_oid], bits)
    raise ValueError("desteklenmeyen anahtar")


def _parse_der_cert(der):
    """(subject_tlv, spki_tuple, is_ca) dondurur."""
    t, cs, cvs, cve = _tlv(der, 0)  # Certificate
    t, tbs_start, tbs_vs, tbs_ve = _tlv(der, cvs)  # tbsCertificate
    i = tbs_vs
    t, s, vs, ve = _tlv(der, i)
    if t == 0xA0:  # version
        i = ve
        t, s, vs, ve = _tlv(der, i)
    # serial
    i = ve
    # signature algorithm
    t, s, vs, ve = _tlv(der, i)
    i = ve
    # issuer
    t, s, vs, ve = _tlv(der, i)
    i = ve
    # validity
    t, s, vs, ve = _tlv(der, i)
    i = ve
    # subject (tam TLV, tag+len dahil)
    t, subj_start, subj_vs, subj_ve = _tlv(der, i)
    subject_tlv = der[subj_start:subj_ve]
    i = subj_ve
    # subjectPublicKeyInfo
    t, spki_start, spki_vs, spki_ve = _tlv(der, i)
    kind, key = _parse_spki(der, spki_start)

    # basicConstraints: uzantilari yapisal olarak ayristir (critical != cA)
    is_ca = False
    i = spki_ve
    while i < tbs_ve:
        t, es, evs, eve = _tlv(der, i)
        if t == 0xA3:  # extensions [3] EXPLICIT
            is_ca = _extensions_ca(der, evs, eve)
        i = eve
    return subject_tlv, (kind, key), is_ca


def parse_with_der(by_pin):
    found = {}
    for label, der in by_pin.items():
        try:
            subject_tlv, (kind, key), is_ca = _parse_der_cert(der)
        except Exception as exc:  # pragma: no cover
            print("UYARI: %s DER ayristirilamadi: %s" % (label, exc), file=sys.stderr)
            continue
        item = {"label": label, "dn": subject_tlv, "ca": is_ca}
        if kind == "RSA":
            n, e = key
            item.update(
                type="RSA",
                n=n.to_bytes((n.bit_length() + 7) // 8, "big"),
                e=e.to_bytes((e.bit_length() + 7) // 8, "big"),
            )
        else:
            curve, point = key
            item.update(type="EC", curve=curve, q=point)
        found[label] = item
    return found


# ------------------------------------------------------------------ C uretimi


def c_bytes(ident, data):
    lines = ["static const unsigned char %s[] = {" % ident]
    for i in range(0, len(data), 12):
        chunk = data[i:i + 12]
        lines.append("\t" + ", ".join("0x%02X" % b for b in chunk) + ",")
    lines.append("};")
    return "\n".join(lines)


def emit_c(found, out_path, source_path):
    parts = [
        "/* Otomatik uretildi: tools/gen_trust_anchors.py -- elle duzenlemeyin. */",
        "/* Kaynak: %s */" % os.path.basename(source_path),
        '#include "trust_anchors.h"',
        "",
    ]

    for idx, label in enumerate(LABELS):
        it = found[label]
        parts.append("/* %s (%s, sha256 %s...) */" % (label, it["type"], PINS[label][:16]))
        parts.append(c_bytes("ta%d_dn" % idx, it["dn"]))
        if it["type"] == "RSA":
            parts.append(c_bytes("ta%d_n" % idx, it["n"]))
            parts.append(c_bytes("ta%d_e" % idx, it["e"]))
        else:
            parts.append(c_bytes("ta%d_q" % idx, it["q"]))
        parts.append("")

    parts.append("const br_x509_trust_anchor rasat_trust_anchors[] = {")
    for idx, label in enumerate(LABELS):
        it = found[label]
        flags = "BR_X509_TA_CA" if it.get("ca", False) else "0"
        parts.append("\t{ /* %s */" % label)
        parts.append("\t\t{ (unsigned char *)ta%d_dn, sizeof ta%d_dn }, %s,"
                     % (idx, idx, flags))
        if it["type"] == "RSA":
            parts.append("\t\t{ BR_KEYTYPE_RSA,")
            parts.append("\t\t  { .rsa = { (unsigned char *)ta%d_n, sizeof ta%d_n,"
                         % (idx, idx))
            parts.append("\t\t             (unsigned char *)ta%d_e, sizeof ta%d_e } } }"
                         % (idx, idx))
        else:
            curve = EC_CURVES[it["curve"]]
            parts.append("\t\t{ BR_KEYTYPE_EC,")
            parts.append("\t\t  { .ec = { %d, (unsigned char *)ta%d_q, sizeof ta%d_q } } }"
                         % (curve, idx, idx))
        parts.append("\t},")
    parts.append("};")
    parts.append("")
    parts.append("const size_t rasat_trust_anchors_num =")
    parts.append("\tsizeof rasat_trust_anchors / sizeof rasat_trust_anchors[0];")
    parts.append("")

    with open(out_path, "w", newline="\n") as f:
        f.write("\n".join(parts))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cacert", nargs="?", default=DEFAULT_CACERT)
    ap.add_argument("-o", "--out", default=DEFAULT_OUT)
    args = ap.parse_args()

    if not os.path.isfile(args.cacert):
        sys.exit("cacert.pem yok: %s" % args.cacert)
    der_list = read_pem_certificates(args.cacert)
    if not der_list:
        sys.exit("PEM icinde sertifika bulunamadi: %s" % args.cacert)

    by_pin = {}
    for der in der_list:
        fp = hashlib.sha256(der).hexdigest()
        for label, pin in PINS.items():
            if fp == pin and label not in by_pin:
                by_pin[label] = der
    missing = [l for l in LABELS if l not in by_pin]
    if missing:
        sys.exit("eksik kok sertifika (sha256 pin): %s" % ", ".join(missing))

    try:
        found = parse_with_cryptography(der_list, by_pin)
        mode = "cryptography"
    except ImportError:
        found = parse_with_der(by_pin)
        mode = "der"
    missing = [l for l in LABELS if l not in found]
    if missing:
        sys.exit("cevrilemeyen kok sertifika: %s" % ", ".join(missing))

    out_dir = os.path.dirname(args.out)
    if out_dir and not os.path.isdir(out_dir):
        os.makedirs(out_dir)
    emit_c(found, args.out, args.cacert)

    print("mod: %s" % mode)
    print("yazildi: %s" % args.out)
    for lbl in LABELS:
        it = found[lbl]
        if it["type"] == "RSA":
            print("  %-24s RSA %d bit, dn %d bayt" % (lbl, len(it["n"]) * 8, len(it["dn"])))
        else:
            print("  %-24s EC  %-10s dn %d bayt" % (lbl, it["curve"], len(it["dn"])))


if __name__ == "__main__":
    main()
