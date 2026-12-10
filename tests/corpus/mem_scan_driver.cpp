// r22 monoton kapi yardimcisi: bir derlem dosyasini tarar ve her vaka icin
// read_secrets finding'i var mi (1/0) yazar. Ayni surucu, ALTIN dosya uretilirken
// eski surumlerin memory_store.cpp kopyalariyla ayri ayri derlenir.
//
// Kullanim: mem_scan_driver <derlem-dosyasi>
// Cikti  : <AD>\t<0|1>            (1 = read_secrets bulgusu var)
#include <cstdio>
#include <string>
#include <vector>

#include "core/memory_store.h"

namespace {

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

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr, "kullanim: mem_scan_driver <derlem-dosyasi>\n");
        return 2;
    }
    FILE *f = std::fopen(argv[1], "rb");
    if (f == NULL) {
        std::fprintf(stderr, "acilamadi: %s\n", argv[1]);
        return 2;
    }
    std::string line;
    int c;
    size_t total = 0;
    for (;;) {
        c = std::fgetc(f);
        if (c == EOF || c == '\n') {
            if (!line.empty() && line[0] != '#') {
                const size_t tab = line.find('\t');
                if (tab != std::string::npos) {
                    const std::string name = line.substr(0, tab);
                    const std::string text = unescape(line.substr(tab + 1));
                    const std::vector<std::string> findings = rasat::scan_memory_threats(text);
                    const int masked = has_finding(findings, expected_finding(name)) ? 1 : 0;
                    std::printf("%s\t%d\n", name.c_str(), masked);
                    ++total;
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
    std::fprintf(stderr, "vaka=%u\n", (unsigned)total);
    return 0;
}
