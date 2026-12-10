#include "gui/ui_bridge.h"

namespace rasat {
namespace {

bool cancel_requested(volatile long *cancel_flag) {
    if (cancel_flag == nullptr)
        return false;
    return InterlockedCompareExchange(const_cast<LONG *>(cancel_flag), 0, 0) != 0;
}

} // namespace

ApprovalGate::ApprovalGate()
    : event_(CreateEventW(NULL, TRUE, FALSE, NULL)),
      closed_(false),
      armed_(false),
      answered_(false),
      answer_(ApprovalAnswer::No),
      generation_(0) {
    InitializeCriticalSection(&cs_);
}

ApprovalGate::~ApprovalGate() {
    if (event_ != NULL) {
        CloseHandle(event_);
        event_ = NULL;
    }
    DeleteCriticalSection(&cs_);
}

unsigned long ApprovalGate::arm() {
    EnterCriticalSection(&cs_);
    if (closed_) {
        LeaveCriticalSection(&cs_);
        return 0;
    }
    ++generation_;
    if (generation_ == 0)
        ++generation_;
    armed_ = true;
    answered_ = false;
    answer_ = ApprovalAnswer::No;
    if (event_ != NULL)
        ResetEvent(event_);
    unsigned long gen = generation_;
    LeaveCriticalSection(&cs_);
    return gen;
}

void ApprovalGate::disarm(unsigned long gen) {
    EnterCriticalSection(&cs_);
    if (armed_ && generation_ == gen) {
        armed_ = false;
        answered_ = false;
        answer_ = ApprovalAnswer::No;
    }
    LeaveCriticalSection(&cs_);
}

ApprovalAnswer ApprovalGate::wait(volatile long *cancel_flag) {
    if (event_ == NULL)
        return ApprovalAnswer::No;

    EnterCriticalSection(&cs_);
    if (closed_) {
        armed_ = false;
        answered_ = false;
        LeaveCriticalSection(&cs_);
        return ApprovalAnswer::No;
    }
    if (!armed_) {
        ++generation_;
        if (generation_ == 0)
            ++generation_;
        armed_ = true;
        answered_ = false;
        answer_ = ApprovalAnswer::No;
        ResetEvent(event_);
    }
    const unsigned long my_gen = generation_;
    if (cancel_requested(cancel_flag)) {
        armed_ = false;
        answered_ = false;
        LeaveCriticalSection(&cs_);
        return ApprovalAnswer::No;
    }
    if (answered_) {
        ApprovalAnswer r = answer_;
        armed_ = false;
        answered_ = false;
        LeaveCriticalSection(&cs_);
        return r;
    }
    LeaveCriticalSection(&cs_);

    for (;;) {
        if (cancel_requested(cancel_flag)) {
            EnterCriticalSection(&cs_);
            if (generation_ == my_gen) {
                armed_ = false;
                answered_ = false;
            }
            LeaveCriticalSection(&cs_);
            return ApprovalAnswer::No;
        }

        DWORD wr = WaitForSingleObject(event_, 100);

        EnterCriticalSection(&cs_);
        if (closed_ || generation_ != my_gen) {
            if (generation_ == my_gen)
                armed_ = false;
            LeaveCriticalSection(&cs_);
            return ApprovalAnswer::No;
        }
        if (cancel_requested(cancel_flag)) {
            armed_ = false;
            answered_ = false;
            LeaveCriticalSection(&cs_);
            return ApprovalAnswer::No;
        }
        if (answered_) {
            ApprovalAnswer r = answer_;
            armed_ = false;
            answered_ = false;
            LeaveCriticalSection(&cs_);
            return r;
        }
        LeaveCriticalSection(&cs_);

        if (wr == WAIT_FAILED) {
            EnterCriticalSection(&cs_);
            if (generation_ == my_gen) {
                armed_ = false;
                answered_ = false;
            }
            LeaveCriticalSection(&cs_);
            return ApprovalAnswer::No;
        }
    }
}

void ApprovalGate::answer(ApprovalAnswer ans) {
    EnterCriticalSection(&cs_);
    if (!closed_ && armed_ && !answered_) {
        answer_ = ans;
        answered_ = true;
        if (event_ != NULL)
            SetEvent(event_);
    }
    LeaveCriticalSection(&cs_);
}

bool ApprovalGate::answer_generation(unsigned long gen, ApprovalAnswer ans) {
    bool accepted = false;
    EnterCriticalSection(&cs_);
    if (!closed_ && armed_ && !answered_ && gen != 0 && generation_ == gen) {
        answer_ = ans;
        answered_ = true;
        if (event_ != NULL)
            SetEvent(event_);
        accepted = true;
    }
    LeaveCriticalSection(&cs_);
    return accepted;
}

void ApprovalGate::close() {
    EnterCriticalSection(&cs_);
    closed_ = true;
    armed_ = false;
    answered_ = false;
    answer_ = ApprovalAnswer::No;
    if (event_ != NULL)
        SetEvent(event_);
    LeaveCriticalSection(&cs_);
}

bool ApprovalGate::is_closed() const {
    EnterCriticalSection(&cs_);
    bool c = closed_;
    LeaveCriticalSection(&cs_);
    return c;
}

std::string single_line_display(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') {
            out += " \\n ";
            ++i;
        } else if (c == '\r') {
            out += " \\r ";
        } else if (c == '\n') {
            out += " \\n ";
        } else if (c == '\t') {
            out += " \\t ";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

size_t drain_ui_messages(HWND hwnd) {
    if (hwnd == NULL)
        return 0;
    size_t handled = 0;
    MSG msg;
    while (PeekMessageW(&msg, hwnd, WM_APP_TEXT, WM_APP_TURN_DONE, PM_REMOVE)) {
        DispatchMessageW(&msg);
        ++handled;
    }
    return handled;
}

std::string normalize_crlf(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n')
                ++i;
            out += "\r\n";
        } else if (c == '\n') {
            out += "\r\n";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace rasat
