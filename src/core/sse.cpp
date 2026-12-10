#include "sse.h"

#include <cstring>

namespace rasat {

namespace {

const char kUtf8Bom[3] = {'\xEF', '\xBB', '\xBF'};

} // namespace

bool SseEvent::is_done() const { return data == "[DONE]"; }

SseParser::SseParser() {}

SseParser::SseParser(Handler handler) : handler_(handler) {}

void SseParser::set_handler(Handler handler) { handler_ = handler; }

void SseParser::reset() {
    line_.clear();
    data_.clear();
    type_.clear();
    id_.clear();
    bom_buf_.clear();
    data_lines_ = 0;
    pending_cr_ = false;
    done_seen_ = false;
    event_count_ = 0;
    bom_done_ = false;
    overflow_ = false;
    aborted_ = false;
}

void SseParser::abort() { aborted_ = true; }

void SseParser::note_overflow() {
    overflow_ = true;
    aborted_ = true;
    // Bellek sinirinda tamponlari hemen bosalt (32-bit XP'de buyumeye devam etmesin).
    std::string().swap(line_);
    std::string().swap(data_);
    std::string().swap(bom_buf_);
    data_lines_ = 0;
    bom_done_ = true;
}

void SseParser::feed(const std::string &bytes) { feed(bytes.data(), bytes.size()); }

void SseParser::feed(const char *bytes, size_t len) {
    // "[DONE]" goruldukten sonra gelen cagrilar yeni olay uretmez (O2/Y-O2):
    // denetim giriste yapilir, aksi halde bayt bayt beslenen akista
    // done_seen_ yalniz process_byte() sonrasi gorulur.
    if (bytes == 0 || aborted_ || done_seen_)
        return;
    for (size_t i = 0; i < len; ++i) {
        const char c = bytes[i];

        // Akis basindaki UTF-8 BOM'u parca siniri ne olursa olsun at.
        if (!bom_done_) {
            bom_buf_ += c;
            const size_t n = bom_buf_.size();
            const bool prefix = n <= sizeof(kUtf8Bom) &&
                                std::memcmp(bom_buf_.data(), kUtf8Bom, n) == 0;
            if (prefix) {
                if (n == sizeof(kUtf8Bom)) {
                    bom_buf_.clear();
                    bom_done_ = true;
                }
                continue;
            }
            // BOM degil: biriken baytlari normal satir isleyicisine ver.
            bom_done_ = true;
            std::string pending;
            pending.swap(bom_buf_);
            for (size_t k = 0; k < pending.size(); ++k) {
                process_byte(pending[k]);
                if (aborted_ || done_seen_)
                    return;
            }
            continue;
        }

        process_byte(c);
        // "[DONE]" sonrasi ayni tamponda gelen veri atilir (O2).
        if (aborted_ || done_seen_)
            return;
    }
}

void SseParser::process_byte(char c) {
    if (pending_cr_) {
        // Onceki parcada yalniz CR geldi; simdiki LF onun devami sayilir.
        pending_cr_ = false;
        if (c == '\n')
            return;
    }
    if (c == '\r') {
        process_line(line_);
        line_.clear();
        pending_cr_ = true;
    } else if (c == '\n') {
        process_line(line_);
        line_.clear();
    } else {
        line_ += c;
        if (line_.size() > kMaxLineBytes)
            note_overflow();
    }
}

void SseParser::process_line(const std::string &line) {
    if (aborted_)
        return;
    if (line.empty()) {
        dispatch_event();
        return;
    }
    if (line[0] == ':')
        return; // yorum satiri

    std::string field;
    std::string value;
    const size_t colon = line.find(':');
    if (colon == std::string::npos) {
        field = line; // "data" gibi iki noktasiz satir: deger bos
    } else {
        field.assign(line, 0, colon);
        size_t vstart = colon + 1;
        if (vstart < line.size() && line[vstart] == ' ')
            ++vstart; // spesifikasyon: en fazla bir bosluk atilir
        value.assign(line, vstart, std::string::npos);
    }

    if (field == "data") {
        const size_t extra = value.size() + (data_lines_ > 0 ? 1 : 0);
        if (data_.size() + extra > kMaxEventBytes) {
            note_overflow();
            return;
        }
        if (data_lines_ > 0)
            data_ += '\n';
        data_ += value;
        ++data_lines_;
    } else if (field == "event") {
        type_ = value;
    } else if (field == "id") {
        id_ = value;
    }
    // "retry" ve bilinmeyen alanlar yok sayilir.
}

void SseParser::dispatch_event() {
    if (aborted_)
        return;
    if (data_lines_ == 0) {
        type_.clear();
        return;
    }

    SseEvent ev;
    ev.type = type_;
    ev.id = id_;
    ev.data = data_;

    data_.clear();
    data_lines_ = 0;
    type_.clear();
    ++event_count_;
    if (ev.is_done())
        done_seen_ = true;

    if (handler_)
        handler_(ev);
}

void SseParser::finish() {
    if (aborted_ || done_seen_)
        return;
    if (!line_.empty()) {
        process_line(line_);
        line_.clear();
    }
    if (aborted_)
        return;
    pending_cr_ = false;
    if (data_lines_ > 0)
        dispatch_event();
}

} // namespace rasat
