// Rasat Agent — Win32 GUI iş parçacığı köprüsü (v0.0.3).
// İşçi (AgentSession::run_turn) ile UI penceresi arasındaki mesaj taşıma ve
// onay kapısı (ApprovalGate). std::mutex/std::condition_variable kullanılmaz.
#ifndef RASAT_GUI_UI_BRIDGE_H
#define RASAT_GUI_UI_BRIDGE_H

#include <windows.h>

#include <string>

#include "core/agent_loop.h"

namespace rasat {

enum GuiMessage : UINT {
    WM_APP_TEXT = WM_APP + 1,
    WM_APP_TOOL_START = WM_APP + 2,
    WM_APP_TOOL_END = WM_APP + 3,
    WM_APP_APPROVAL = WM_APP + 4,
    WM_APP_NOTICE = WM_APP + 5,
    WM_APP_TURN_DONE = WM_APP + 6,
};

struct UiTextPayload {
    std::string text;
};

struct UiToolStartPayload {
    std::string name;
    std::string args_json;
};

struct UiToolEndPayload {
    std::string name;
    std::string result_json;
};

struct UiApprovalPayload {
    unsigned long generation;
    std::string tool;
    std::string summary;
    std::string reason;
};

struct UiNoticePayload {
    std::string text;
};

struct UiTurnDonePayload {
    TurnResult result;
};

// PostMessageW başarısız olursa (pencere kapanmışsa) yükü çağıranda siler.
template <typename T>
inline bool post_ui_payload(HWND hwnd, UINT msg, T *payload) {
    if (hwnd == NULL || !PostMessageW(hwnd, msg, 0, reinterpret_cast<LPARAM>(payload))) {
        delete payload;
        return false;
    }
    return true;
}

// İşçi ile UI arasında tek kullanımlık/nesil-güvenli onay kapısı.
// İşçi wait() içinde 100 ms dilimlerle bekler; iptal bayrağı veya close()
// fail-closed olarak ApprovalAnswer::No döndürür.
class ApprovalGate {
public:
    ApprovalGate();
    ~ApprovalGate();
    ApprovalGate(const ApprovalGate &) = delete;
    ApprovalGate &operator=(const ApprovalGate &) = delete;

    // İşçi: PostMessageW öncesi yeni bekleyiş nesli başlatır (kapalıysa 0).
    unsigned long arm();
    // İşçi: PostMessageW başarısız olursa açılan nesli geri alır.
    void disarm(unsigned long gen);

    // İşçi: UI cevabı, cancel_flag != 0 veya close() olana kadar bekler.
    ApprovalAnswer wait(volatile long *cancel_flag);

    // UI: aktif bekleyişi çözer (aktif bekleyiş yoksa yok sayılır).
    void answer(ApprovalAnswer ans);
    // UI: yalnız belirtilen nesil aktifse çözer (eski/geç cevabı reddeder).
    bool answer_generation(unsigned long gen, ApprovalAnswer ans);

    // UI: kapıyı kalıcı olarak kapatır; mevcut ve sonraki wait() çağrıları No döner.
    void close();

    bool is_closed() const;

private:
    mutable CRITICAL_SECTION cs_;
    HANDLE event_;
    bool closed_;
    bool armed_;
    bool answered_;
    ApprovalAnswer answer_;
    unsigned long generation_;
};

// Tekil '\n' ve '\r' sonlarını Win32 EDIT için "\r\n" yapar ("\r\n" korunur).
std::string normalize_crlf(const std::string &s);

// Onay paneli için tek satırlık görünür metin: "\r\n", "\n", "\r" ve "\t"
// ASCII " \n ", " \r ", " \t " olur (XP fontunda kare çıkmaz).
std::string single_line_display(const std::string &s);

// Pencerenin kuyruğundaki WM_APP_TEXT..WM_APP_TURN_DONE mesajlarını çıkarıp
// işler (yükler handler'da silinir). hwnd NULL ise 0. Dönen: işlenen mesaj sayısı.
// Yalnız işçi bittikten sonra çağrılmalı (TURN_DONE handler işçiyi bekler).
size_t drain_ui_messages(HWND hwnd);

} // namespace rasat

#endif
