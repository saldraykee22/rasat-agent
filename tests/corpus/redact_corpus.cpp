// r23: uretilmis + mekanik PoC derlemi uzerinden monoton gerileme kapisi.
// <fstream> bilerek yok (XP/MSVCRT import sozlesmesi). Altin uretiminde ayni
// dosya RASAT_REDACT_CORPUS_GOLDEN ile bagimsiz bir dump programi olur.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "cJSON.h"
#include "core/redact.h"

namespace {

const char *const kCasesPath = "tests/corpus/redact_cases.txt";
const char *const kPocCasesPath = "tests/corpus/redact_poc_cases.txt";
const char *const kGoldenPath = "tests/corpus/redact_golden.txt";
const unsigned kIdSpace = 1000000;

struct CorpusCase {
    unsigned id;
    char mode; // R=duz metin, J=mesaj JSON, V=duz redaksiyon + ham JSON denetimi
    char kind; // S=sir, K=korunan alt-dize, F=byte-ayni duz metin, N=kapsam/JSON
    std::string label;
    std::string needle;
    std::string input;
};

int hex_value(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool decode_hex(const std::string &hex, std::string &out) {
    if ((hex.size() & 1u) != 0)
        return false;
    out.clear();
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int hi = hex_value(hex[i]);
        const int lo = hex_value(hex[i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out.push_back((char)((hi << 4) | lo));
    }
    return true;
}

void trim_line_end(std::string &s) {
    while (!s.empty() && (s[s.size() - 1] == '\n' || s[s.size() - 1] == '\r'))
        s.erase(s.size() - 1);
}

bool parse_id(const std::string &line, unsigned &id) {
    if (line.size() < 8 || line[6] != '|')
        return false;
    id = 0;
    for (size_t i = 0; i < 6; ++i) {
        if (line[i] < '0' || line[i] > '9')
            return false;
        id = id * 10u + (unsigned)(line[i] - '0');
    }
    return id < kIdSpace;
}

std::string secret_for(unsigned id) {
    char digits[7];
    std::snprintf(digits, sizeof(digits), "%06u", id);
    return std::string("SeKrEt") + digits;
}

bool read_case_file(const char *path, bool poc, std::vector<CorpusCase> &cases,
                    std::vector<unsigned char> &seen_ids, size_t &source_count) {
    FILE *f = std::fopen(path, "rb");
    if (f == 0)
        return false;
    char buf[65536];
    bool ok = true;
    source_count = 0;
    while (std::fgets(buf, (int)sizeof(buf), f) != 0) {
        std::string line(buf);
        if (line.empty() || line[0] == '#')
            continue;
        if (line.size() + 1 >= sizeof(buf) && line[line.size() - 1] != '\n') {
            ok = false;
            break;
        }
        trim_line_end(line);
        CorpusCase c;
        c.id = 0;
        if (!parse_id(line, c.id) || seen_ids[c.id] != 0) {
            ok = false;
            break;
        }
        const size_t p1 = 6;
        const size_t p2 = line.find('|', p1 + 1);
        const size_t p3 = p2 == std::string::npos ? p2 : line.find('|', p2 + 1);
        if (p2 != p1 + 2 || p3 != p2 + 2) {
            ok = false;
            break;
        }
        c.mode = line[p1 + 1];
        c.kind = line[p2 + 1];
        if ((c.mode != 'R' && c.mode != 'J' && c.mode != 'V') ||
            (poc && c.kind != 'S' && c.kind != 'K' && c.kind != 'F' && c.kind != 'N') ||
            (!poc && c.kind != 'S' && c.kind != 'F')) {
            ok = false;
            break;
        }
        if (!poc) {
            c.label = "generated";
            c.needle = secret_for(c.id);
            if (!decode_hex(line.substr(p3 + 1), c.input)) {
                ok = false;
                break;
            }
        } else {
            const size_t p4 = line.find('|', p3 + 1);
            const size_t p5 = p4 == std::string::npos ? p4 : line.find('|', p4 + 1);
            if (p4 == std::string::npos || p5 == std::string::npos || p4 == p3 + 1) {
                ok = false;
                break;
            }
            c.label = line.substr(p3 + 1, p4 - (p3 + 1));
            std::string needle;
            if (!decode_hex(line.substr(p4 + 1, p5 - (p4 + 1)), needle) ||
                !decode_hex(line.substr(p5 + 1), c.input)) {
                ok = false;
                break;
            }
            c.needle = needle;
            if ((c.kind == 'S' || c.kind == 'K') && c.needle.empty()) {
                ok = false;
                break;
            }
        }
        seen_ids[c.id] = 1;
        cases.push_back(c);
        ++source_count;
    }
    if (std::ferror(f) != 0)
        ok = false;
    std::fclose(f);
    return ok && source_count != 0;
}

bool read_all_cases(std::vector<CorpusCase> &cases, size_t &generated, size_t &poc) {
    std::vector<unsigned char> seen_ids(kIdSpace, 0);
    return read_case_file(kCasesPath, false, cases, seen_ids, generated) &&
           read_case_file(kPocCasesPath, true, cases, seen_ids, poc);
}

std::string apply_redaction(const CorpusCase &c) {
    if (c.mode == 'J')
        return rasat::redact_message_json(c.input, std::string());
    return rasat::redact_secrets(c.input, std::string());
}

bool valid_json_container(const std::string &s) {
    cJSON *root = cJSON_ParseWithLengthOpts(s.c_str(), s.size() + 1, 0, 1);
    if (root == 0)
        return false;
    const bool ok = cJSON_IsObject(root) != 0 || cJSON_IsArray(root) != 0;
    cJSON_Delete(root);
    return ok;
}

bool read_golden(const std::vector<CorpusCase> &cases, std::vector<char> &expectations,
                 int &masked, int &protected_plain) {
    unsigned max_id = 0;
    for (size_t i = 0; i < cases.size(); ++i)
        if (cases[i].id > max_id)
            max_id = cases[i].id;
    std::vector<unsigned char> known(max_id + 1, 0);
    std::vector<unsigned char> seen(max_id + 1, 0);
    for (size_t i = 0; i < cases.size(); ++i)
        known[cases[i].id] = 1;

    FILE *f = std::fopen(kGoldenPath, "rb");
    if (f == 0)
        return false;
    expectations.assign(max_id + 1, 'U');
    masked = 0;
    protected_plain = 0;
    unsigned id = 0;
    char expectation = 0;
    char line[128];
    bool ok = true;
    size_t rows = 0;
    while (std::fgets(line, (int)sizeof(line), f) != 0) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
            continue;
        if (std::sscanf(line, "%u %c", &id, &expectation) != 2 || id > max_id ||
            known[id] == 0 || seen[id] != 0 ||
            (expectation != 'M' && expectation != 'P' && expectation != 'U')) {
            ok = false;
            break;
        }
        expectations[id] = expectation;
        seen[id] = 1;
        ++rows;
        if (expectation == 'M')
            ++masked;
        else if (expectation == 'P')
            ++protected_plain;
    }
    if (std::ferror(f) != 0 || rows != cases.size())
        ok = false;
    if (ok) {
        // Eski surucu eksik satiri U sayiyordu. Artik tek eksik/yabanci/yinelenen
        // kimlik bile kapinin tamamini FAIL yapar.
        for (size_t i = 0; i < cases.size(); ++i) {
            if (seen[cases[i].id] == 0) {
                ok = false;
                break;
            }
        }
    }
    std::fclose(f);
    return ok;
}

} // namespace

// test_redact.cpp'nin sayaclarina dogrudan baglanir; her M/P ve J/V vakasi ayri
// denetimdir. U vakalarinda yeni maskeleme serbesttir, JSON bozulmasi serbest degildir.
void redact_corpus_monotonic_check(int &checks, int &fail) {
    std::vector<CorpusCase> cases;
    size_t generated = 0;
    size_t poc = 0;
    ++checks;
    if (!read_all_cases(cases, generated, poc)) {
        ++fail;
        std::printf("FAIL corpus: derlem dosyalari okunamadi, bozuk veya kimlikler yineleniyor\n");
        return;
    }
    std::vector<char> expectations;
    int masked = 0;
    int protected_plain = 0;
    ++checks;
    if (!read_golden(cases, expectations, masked, protected_plain)) {
        ++fail;
        std::printf("FAIL corpus: %s eksik/bozuk; her vaka icin tam olarak bir satir zorunlu\n",
                    kGoldenPath);
        return;
    }

    int local_fail = 0;
    int constrained = 0;
    int unconstrained = 0;
    int json_checks = 0;
    for (size_t i = 0; i < cases.size(); ++i) {
        const CorpusCase &c = cases[i];
        const char expectation = expectations[c.id];
        const std::string out = apply_redaction(c);
        if (c.mode == 'J' || c.mode == 'V') {
            ++checks;
            ++json_checks;
            if (!valid_json_container(out)) {
                ++fail;
                ++local_fail;
                if (local_fail <= 30)
                    std::printf("FAIL corpus %06u %s JSON_BOZUK\n", c.id, c.label.c_str());
            }
        }
        if (expectation == 'U') {
            ++unconstrained;
            continue;
        }
        ++constrained;
        ++checks;
        bool ok = false;
        const char *reason = "ALTIN_TURU_BOZUK";
        if (expectation == 'M') {
            ok = !c.needle.empty() && out.find(c.needle) == std::string::npos;
            reason = "GERILEME eski-surumde-maskeli-vaka-sizdi";
        } else if (c.kind == 'F') {
            // Korunan duz metinde yalniz SeKrEt'in kalmasi yetmez: URL/alan/
            // komsu metin bozulmasi da FP'dir (r23 monoton kapi denetimi).
            ok = out == c.input;
            reason = "FP korunan-duz-metin-byte-ayni-degil";
        } else if (c.kind == 'K') {
            ok = !c.needle.empty() && out.find(c.needle) != std::string::npos;
            reason = "FP korunan-alt-dize-kayboldu";
        }
        if (!ok) {
            ++fail;
            ++local_fail;
            if (local_fail <= 30)
                std::printf("FAIL corpus %06u %s %s\n", c.id, c.label.c_str(), reason);
        }
    }
    std::printf(
        "  r23 corpus monoton: cases=%u generated=%u poc=%u constrained=%d masked=%d "
        "protected_plain=%d unconstrained=%d json_checks=%d FAIL=%d\n",
        (unsigned)cases.size(), (unsigned)generated, (unsigned)poc, constrained, masked,
        protected_plain, unconstrained, json_checks, local_fail);
}

#ifdef RASAT_REDACT_CORPUS_GOLDEN
// Eski redact.cpp surumleriyle baglanir; Python altin ureteci bu ciktilari
// birlestirir. Ucuncu alan J/V JSON gecerliligidir (altin birlesiminde kullanilmaz).
int main() {
    std::vector<CorpusCase> cases;
    size_t generated = 0;
    size_t poc = 0;
    if (!read_all_cases(cases, generated, poc)) {
        std::fprintf(stderr, "corpus okunamadi veya bozuk\n");
        return 2;
    }
    for (size_t i = 0; i < cases.size(); ++i) {
        const CorpusCase &c = cases[i];
        const std::string out = apply_redaction(c);
        bool masked = false;
        if ((c.kind == 'S' || c.kind == 'K') && !c.needle.empty())
            masked = out.find(c.needle) == std::string::npos;
        else if (c.kind == 'F')
            masked = out != c.input;
        const bool json_ok = c.mode == 'R' || valid_json_container(out);
        std::printf("%06u %d %d\n", c.id, masked ? 1 : 0, json_ok ? 1 : 0);
    }
    return 0;
}
#endif
