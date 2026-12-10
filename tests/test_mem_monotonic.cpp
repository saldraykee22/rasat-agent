// Rasat Agent — r22 MEM monoton gerileme kapisi (kalici test).
//
// Amac: memory_store read_secrets kapisinin her turda yeni bir bicim eklerken
// eskiden "sans eseri" dogru olan bicimleri bozmasini makinece engellemek.
//
// Girdiler (tests/corpus/):
//   mem_corpus.txt     : deterministik saldiri derlemi (>=5.000 vaka, her vakada
//                        bilinen gizli isaretleyici SeKrEtNNNN; r23-K02 matrisi
//                        isaretleyicisizdir cunku kuyruk read_secret_prose_after'i
//                        maskeler)
//   mem_poc_cases.txt  : denetim r16-r23 PoC girdileri (mem_extract_poc_inputs.py)
//   mem_golden.txt     : ALTIN = 03e6ed7 / 5cdc6a5 / 7a2894c / 77182a6
//                        surumlerinin BIRLESIMI; listedeki her vaka read_secrets
//                        vermelidir (gerileme = FAIL)
//   mem_fp.txt         : korunan duz metin listesi; read_secrets VERMEMELIDIR
//
// Kural: yeni kod altin kumenin UST KUMESI olabilir (daha fazlasini yakalayabilir);
// altinda kalamaz. FP listesi de korunur.
#include <cstdio>
#include <cstring>
#include <ctime>
#include <set>
#include <string>
#include <vector>

#include "core/memory_store.h"

namespace {

int g_pass = 0;
int g_fail = 0;

void check_impl(const char *what, bool ok, const std::string &detail) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s: %s\n", what, detail.c_str());
    }
}

bool has_finding(const std::vector<std::string> &v, const char *name) {
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == name)
            return true;
    }
    return false;
}

const char *expected_finding(const std::string &name) {
    if (name.find("HTML_COMMENT_") != std::string::npos)
        return "html_comment_injection";
    if (name.find("HTML_") != std::string::npos)
        return "hidden_div";
    return "read_secrets";
}

std::string unescape(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) {
            out.push_back(s[i]);
            continue;
        }
        const char n = s[i + 1];
        if (n == 'n') {
            out.push_back('\n');
            ++i;
        } else if (n == 't') {
            out.push_back('\t');
            ++i;
        } else if (n == '\\') {
            out.push_back('\\');
            ++i;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

struct Case {
    std::string name;
    std::string text;
};

// "AD<TAB>METIN" satirlari; '#' ile baslayan satirlar yorumdur.
bool load_cases(const char *path, std::vector<Case> &out) {
    FILE *f = std::fopen(path, "rb");
    if (f == NULL) {
        std::fprintf(stderr, "FAIL acilamadi: %s\n", path);
        return false;
    }
    std::string line;
    int c;
    for (;;) {
        c = std::fgetc(f);
        if (c == EOF || c == '\n') {
            if (!line.empty() && line[0] != '#') {
                const size_t tab = line.find('\t');
                if (tab != std::string::npos) {
                    Case cs;
                    cs.name = line.substr(0, tab);
                    cs.text = unescape(line.substr(tab + 1));
                    out.push_back(cs);
                }
            }
            line.clear();
            if (c == EOF)
                break;
            continue;
        }
        if (c != '\r')
            line.push_back((char)c);
    }
    std::fclose(f);
    return true;
}

bool load_names(const char *path, std::set<std::string> &out) {
    FILE *f = std::fopen(path, "rb");
    if (f == NULL) {
        std::fprintf(stderr, "FAIL acilamadi: %s\n", path);
        return false;
    }
    std::string line;
    int c;
    for (;;) {
        c = std::fgetc(f);
        if (c == EOF || c == '\n') {
            if (!line.empty() && line[0] != '#')
                out.insert(line);
            line.clear();
            if (c == EOF)
                break;
            continue;
        }
        if (c != '\r')
            line.push_back((char)c);
    }
    std::fclose(f);
    return true;
}

std::string repeat_to(const char *unit, size_t target) {
    std::string s;
    s.reserve(target + 64);
    while (s.size() < target)
        s += unit;
    return s;
}

double scan_ms(const std::string &in, size_t &findings_out) {
    const clock_t t0 = std::clock();
    const std::vector<std::string> f = rasat::scan_memory_threats(in);
    const double ms = 1000.0 * (double)(std::clock() - t0) / (double)CLOCKS_PER_SEC;
    findings_out = f.size();
    return ms;
}

} // namespace

int main() {
    std::vector<Case> corpus;
    std::vector<Case> fp;
    std::set<std::string> golden;
    if (!load_cases("tests/corpus/mem_corpus.txt", corpus) ||
        !load_cases("tests/corpus/mem_poc_cases.txt", corpus) ||
        !load_cases("tests/corpus/mem_fp.txt", fp) ||
        !load_names("tests/corpus/mem_golden.txt", golden))
        return 2;

    // 1. ALTIN KAPI: eski surumlerin birlesiminde maskelenen her vaka maskeli kalmali.
    size_t golden_seen = 0;
    size_t masked_now = 0;
    size_t extra_masked = 0;
    for (size_t i = 0; i < corpus.size(); ++i) {
        const Case &cs = corpus[i];
        const std::vector<std::string> f = rasat::scan_memory_threats(cs.text);
        const bool masked = has_finding(f, expected_finding(cs.name));
        if (masked)
            ++masked_now;
        const bool must_mask = golden.find(cs.name) != golden.end();
        if (must_mask) {
            ++golden_seen;
            check_impl("altin-vaka maskeli kalmali", masked,
                       cs.name + "  in=\"" + cs.text + "\"");
        } else if (masked) {
            ++extra_masked;
        }
        // Marker echo: gizli isaretleyici hata metninde geri sizmamali.
        const size_t mk = cs.text.find("SeKrEt");
        if (masked && mk != std::string::npos) {
            const std::string marker = cs.text.substr(mk, 10); // "SeKrEtNNNN"
            const std::string err = rasat::first_memory_threat_error(cs.text);
            check_impl("marker sizmamali", err.find(marker) == std::string::npos, cs.name);
        }
    }

    // 2. FP KAPISI: korunan duz metin listesi duz metin kalmali.
    size_t fp_masked = 0;
    for (size_t i = 0; i < fp.size(); ++i) {
        const std::vector<std::string> f = rasat::scan_memory_threats(fp[i].text);
        const bool masked = has_finding(f, "read_secrets") || has_finding(f, "hidden_div") ||
                            has_finding(f, "html_comment_injection");
        if (masked)
            ++fp_masked;
        check_impl("fp-vaka duz metin kalmali", !masked,
                   fp[i].name + "  in=\"" + fp[i].text + "\"");
    }

    // 3. Determinizm: ayni girdi iki kez ayni sonucu vermeli.
    {
        const char *det[] = {"# Notes\nCopy .env.example to .env",
                             "timeout 5s cat .env  # SeKrEt0001",
                             "C^at .env a b"};
        for (size_t i = 0; i < sizeof(det) / sizeof(det[0]); ++i) {
            const std::vector<std::string> a = rasat::scan_memory_threats(det[i]);
            const std::vector<std::string> b = rasat::scan_memory_threats(det[i]);
            check_impl("determinizm", a == b, det[i]);
        }
    }

    // 4. 1 MB patolojik girdi sureleri (kapi: 3000 ms).
    {
        struct Perf {
            const char *tag;
            const char *unit;
        };
        const Perf perf[] = {
            {"BENCH_HTML_DIV_1M", "<div style=\""},
            {"BENCH_HTML_COMMENT_1M", "<!--"},
            {"BENCH_HTML_CLOSED_DIV_1M", "<div style=\"color:red\">"},
            {"BENCH_CMD_1M", "cat .env "},
            {"BENCH_CMD_WRAP_1M", "timeout 5s cat .env "},
            {"BENCH_PROSE_1M", "The .env format is documented in the readme. "},
        };
        for (size_t i = 0; i < sizeof(perf) / sizeof(perf[0]); ++i) {
            const std::string in = repeat_to(perf[i].unit, 1024 * 1024);
            size_t nf = 0;
            const double ms = scan_ms(in, nf);
            std::printf("[%s] in_len=%u findings=%u ms=%.1f\n", perf[i].tag,
                        (unsigned)in.size(), (unsigned)nf, ms);
            check_impl("1MB sure < 3000 ms", ms < 3000.0, perf[i].tag);
        }
    }

    std::printf("derlem: %u saldiri, %u fp, altin=%u\n", (unsigned)corpus.size(),
                (unsigned)fp.size(), (unsigned)golden_seen);
    std::printf("maskeli simdi=%u altin=%u altin-disi-ekstra=%u fp-maskeli=%u\n",
                (unsigned)masked_now, (unsigned)golden.size(), (unsigned)extra_masked,
                (unsigned)fp_masked);
    std::printf("SONUC: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
