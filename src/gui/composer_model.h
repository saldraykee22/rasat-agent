// Rasat Agent — composer "/" komut önerisi (v0.1).
// PLATFORMDAN BAĞIMSIZ: <windows.h> içermez; GUI ve birim testi aynı mantığı kullanır.
// Komut listesi çağırandan gelir (tek kaynak: app/slash.h::slash_commands()).
#ifndef RASAT_GUI_COMPOSER_MODEL_H
#define RASAT_GUI_COMPOSER_MODEL_H

#include <cstddef>
#include <string>
#include <vector>

namespace rasat {

struct SuggestionEntry {
    std::string name;               // "/model"
    std::string description;        // tek satır kısa açıklama
    bool takes_arg = false;         // tamamlamada sonuna boşluk eklenir
    std::vector<std::string> aliases; // "/yardım" gibi eş anlamlılar (süzmede kullanılır)
};

// Canlı DoS'a karşı: kullanıcı metni toplu yapıştırırsa öneri listesi kapanır.
const size_t kComposerSuggestMaxBytes = 160;

inline std::string composer_lower_ascii(const std::string &s) {
    std::string out(s);
    for (size_t i = 0; i < out.size(); ++i) {
        char c = out[i];
        if (c >= 'A' && c <= 'Z')
            out[i] = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

inline bool composer_starts_with(const std::string &s, const std::string &prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

// Composer metni "/" ile başlarken açılan öneri listesinin saf mantığı:
// yazdıkça süzme, Yukarı/Aşağı seçim, Tab/Enter tamamlama, Esc kapatma.
class SlashSuggestModel {
public:
    static const size_t kMaxVisible = 8;

    SlashSuggestModel() : selected_(0), visible_(false) {}

    void set_entries(const std::vector<SuggestionEntry> &entries) { entries_ = entries; }
    const std::vector<SuggestionEntry> &entries() const { return entries_; }

    // input: composer'ın tam metni. Yalnız tek satır, '/' ile başlayan ve henüz
    // boşluk içermeyen komut sözcüğü için liste açılır. Dönüş: görünür mü?
    bool update(const std::string &input) {
        matches_.clear();
        selected_ = 0;
        visible_ = false;
        if (input.empty() || input.size() > kComposerSuggestMaxBytes || input[0] != '/')
            return false;
        for (size_t i = 0; i < input.size(); ++i) {
            const char c = input[i];
            if (c == '\n' || c == '\r' || c == ' ' || c == '\t')
                return false; // argüman/yeni satır: öneri kapalı
        }
        const std::string token = composer_lower_ascii(input);
        for (size_t i = 0; i < entries_.size(); ++i) {
            bool hit = token == "/" || composer_starts_with(composer_lower_ascii(entries_[i].name), token);
            for (size_t k = 0; !hit && k < entries_[i].aliases.size(); ++k) {
                if (composer_starts_with(composer_lower_ascii(entries_[i].aliases[k]), token))
                    hit = true;
            }
            if (hit)
                matches_.push_back(i);
            if (matches_.size() >= kMaxVisible)
                break;
        }
        visible_ = !matches_.empty();
        return visible_;
    }

    bool visible() const { return visible_ && !matches_.empty(); }
    void hide() {
        visible_ = false;
        matches_.clear();
        selected_ = 0;
    }

    const std::vector<size_t> &matches() const { return matches_; }
    size_t selected() const { return selected_; }

    void move(int delta) {
        if (matches_.empty())
            return;
        const int n = static_cast<int>(matches_.size());
        int next = static_cast<int>(selected_) + delta;
        while (next < 0)
            next += n;
        while (next >= n)
            next -= n;
        selected_ = static_cast<size_t>(next);
    }

    bool select(size_t match_pos) {
        if (match_pos >= matches_.size())
            return false;
        selected_ = match_pos;
        return true;
    }

    // Seçili komutun tam metni; argüman alan komutlarda sonunda bir boşluk.
    std::string completion() const {
        if (selected_ >= matches_.size())
            return std::string();
        const SuggestionEntry &e = entries_[matches_[selected_]];
        return e.takes_arg ? (e.name + " ") : e.name;
    }

    size_t match_count() const { return matches_.size(); }

private:
    std::vector<SuggestionEntry> entries_;
    std::vector<size_t> matches_;
    size_t selected_;
    bool visible_;
};

// Enter/Tab, öneri listesi açıkken ne yapar? GUI tuş işleyicisi ve birim testi
// aynı kararı kullanır (tek kaynak).
struct ComposerSuggestKeyAction {
    bool consumed;      // tuş composer tarafından işlendi (satır sonu/sekme eklenmez)
    bool swallow_char;  // TranslateMessage'ın üreteceği WM_CHAR yutulmalı
    std::string text;   // composer'a yazılacak tam metin (argümanlı komutta sonda tek boşluk)
};

// is_enter: VK_RETURN mi (false: VK_TAB); shift: Shift basılı mı.
// Enter/Tab seçili öneriyi tamamlar; Shift+Enter yeni satır olduğu için tüketilmez.
inline ComposerSuggestKeyAction composer_suggest_key(const SlashSuggestModel &m, bool is_enter,
                                                     bool shift) {
    ComposerSuggestKeyAction a;
    a.consumed = false;
    a.swallow_char = false;
    if (!m.visible())
        return a;
    if (is_enter && shift)
        return a; // Shift+Enter: yeni satır
    a.text = m.completion();
    if (a.text.empty())
        return a; // tutarsız durum: tuş normal işlenir
    a.consumed = true;
    a.swallow_char = true;
    return a;
}

// Öneri tamamlandıktan sonra gelen WM_CHAR: satır sonu/sekme composer'a yazılmaz.
inline bool composer_should_swallow_char(unsigned int ch) {
    return ch == '\r' || ch == '\n' || ch == '\t';
}

// Yutulduysa metin değişmez; yutulmadıysa karakter sona eklenir.
inline std::string composer_text_after_char(const std::string &text, bool swallow,
                                            unsigned int ch) {
    if (swallow)
        return text;
    std::string out(text);
    out.push_back(static_cast<char>(ch));
    return out;
}

} // namespace rasat

#endif
