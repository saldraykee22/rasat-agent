// Rasat Agent — ui_bridge birim testleri (v0.0.3).
// Kapsam: ApprovalGate çok iş parçacıklı cevap, <=300 ms iptal, close(),
// wait öncesi eski/geç cevabın reddi (nesil sayacı), 1000 tur stres,
// normalize_crlf ve post_ui_payload bellek güvenliği.
#include <windows.h>

#include <cstdio>
#include <string>

#include "gui/ui_bridge.h"

static int g_pass = 0;
static int g_fail = 0;

static void check_impl(const char *file, int line, const char *expr, bool ok) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
    }
}

#define CHECK(cond) check_impl(__FILE__, __LINE__, #cond, (cond))

struct WaitJob {
    rasat::ApprovalGate *gate;
    volatile long *cancel;
    rasat::ApprovalAnswer result;
    DWORD elapsed_ms;
    HANDLE started_event;
};

static DWORD WINAPI wait_worker(LPVOID raw) {
    WaitJob *job = static_cast<WaitJob *>(raw);
    if (job->started_event != NULL)
        SetEvent(job->started_event);
    DWORD t0 = GetTickCount();
    job->result = job->gate->wait(job->cancel);
    job->elapsed_ms = GetTickCount() - t0;
    return 0;
}

static void test_cross_thread_answers() {
    rasat::ApprovalAnswer cases[3] = {
        rasat::ApprovalAnswer::Yes,
        rasat::ApprovalAnswer::Session,
        rasat::ApprovalAnswer::No,
    };
    for (int i = 0; i < 3; ++i) {
        rasat::ApprovalGate gate;
        volatile long cancel = 0;
        HANDLE started = CreateEventW(NULL, TRUE, FALSE, NULL);
        WaitJob job = {&gate, &cancel, rasat::ApprovalAnswer::No, 0, started};
        HANDLE th = CreateThread(NULL, 0, wait_worker, &job, 0, NULL);
        CHECK(th != NULL);
        if (th != NULL) {
            WaitForSingleObject(started, 2000);
            Sleep(25);
            gate.answer(cases[i]);
            DWORD wr = WaitForSingleObject(th, 2000);
            CHECK(wr == WAIT_OBJECT_0);
            CHECK(job.result == cases[i]);
            CloseHandle(th);
        }
        CloseHandle(started);
    }
}

static void test_cancel_under_300ms() {
    rasat::ApprovalGate gate;
    volatile long cancel = 0;
    HANDLE started = CreateEventW(NULL, TRUE, FALSE, NULL);
    WaitJob job = {&gate, &cancel, rasat::ApprovalAnswer::Yes, 0, started};
    HANDLE th = CreateThread(NULL, 0, wait_worker, &job, 0, NULL);
    CHECK(th != NULL);
    if (th != NULL) {
        WaitForSingleObject(started, 2000);
        Sleep(20);
        DWORD t_cancel = GetTickCount();
        InterlockedExchange(&cancel, 1);
        DWORD wr = WaitForSingleObject(th, 2000);
        DWORD cancel_to_exit = GetTickCount() - t_cancel;
        CHECK(wr == WAIT_OBJECT_0);
        CHECK(job.result == rasat::ApprovalAnswer::No);
        CHECK(cancel_to_exit <= 300);
        CloseHandle(th);
    }
    CloseHandle(started);

    // Önceden kurulu iptal bayrağı anında No döner.
    volatile long preset_cancel = 1;
    DWORD t0 = GetTickCount();
    rasat::ApprovalAnswer r = gate.wait(&preset_cancel);
    CHECK(r == rasat::ApprovalAnswer::No);
    CHECK((GetTickCount() - t0) <= 100);
}

static void test_close_resolves_no() {
    rasat::ApprovalGate gate;
    volatile long cancel = 0;
    HANDLE started = CreateEventW(NULL, TRUE, FALSE, NULL);
    WaitJob job = {&gate, &cancel, rasat::ApprovalAnswer::Yes, 0, started};
    HANDLE th = CreateThread(NULL, 0, wait_worker, &job, 0, NULL);
    CHECK(th != NULL);
    if (th != NULL) {
        WaitForSingleObject(started, 2000);
        Sleep(25);
        gate.close();
        DWORD wr = WaitForSingleObject(th, 2000);
        CHECK(wr == WAIT_OBJECT_0);
        CHECK(job.result == rasat::ApprovalAnswer::No);
        CloseHandle(th);
    }
    CloseHandle(started);

    CHECK(gate.is_closed());
    CHECK(gate.arm() == 0);
    CHECK(gate.wait(&cancel) == rasat::ApprovalAnswer::No);
}

static void test_stale_answers_ignored() {
    // (1) wait() öncesi verilen eski cevap yeni wait()'i çözmez.
    {
        rasat::ApprovalGate gate;
        volatile long cancel = 0;
        gate.answer(rasat::ApprovalAnswer::Yes);

        HANDLE started = CreateEventW(NULL, TRUE, FALSE, NULL);
        WaitJob job = {&gate, &cancel, rasat::ApprovalAnswer::Yes, 0, started};
        HANDLE th = CreateThread(NULL, 0, wait_worker, &job, 0, NULL);
        CHECK(th != NULL);
        if (th != NULL) {
            WaitForSingleObject(started, 2000);
            // Eski cevap yok sayıldığı için 60 ms sonra hala bekliyor olmalı.
            CHECK(WaitForSingleObject(th, 60) == WAIT_TIMEOUT);
            gate.answer(rasat::ApprovalAnswer::No);
            CHECK(WaitForSingleObject(th, 2000) == WAIT_OBJECT_0);
            CHECK(job.result == rasat::ApprovalAnswer::No);
            CloseHandle(th);
        }
        CloseHandle(started);
    }

    // (2) İptal edilmiş bekleyişten gelen geç answer() sonraki bekleyişi çözmez.
    {
        rasat::ApprovalGate gate;
        volatile long cancel = 1;
        CHECK(gate.wait(&cancel) == rasat::ApprovalAnswer::No);

        gate.answer(rasat::ApprovalAnswer::Yes); // geç/eski cevap
        InterlockedExchange(&cancel, 0);

        HANDLE started = CreateEventW(NULL, TRUE, FALSE, NULL);
        WaitJob job = {&gate, &cancel, rasat::ApprovalAnswer::No, 0, started};
        HANDLE th = CreateThread(NULL, 0, wait_worker, &job, 0, NULL);
        CHECK(th != NULL);
        if (th != NULL) {
            WaitForSingleObject(started, 2000);
            CHECK(WaitForSingleObject(th, 60) == WAIT_TIMEOUT);
            gate.answer(rasat::ApprovalAnswer::Session);
            CHECK(WaitForSingleObject(th, 2000) == WAIT_OBJECT_0);
            CHECK(job.result == rasat::ApprovalAnswer::Session);
            CloseHandle(th);
        }
        CloseHandle(started);
    }

    // (3) Nesil sayacı: eski nesle verilen answer_generation yeni nesli çözmez.
    {
        rasat::ApprovalGate gate;
        volatile long cancel = 1;
        unsigned long gen1 = gate.arm();
        CHECK(gen1 != 0);
        CHECK(gate.wait(&cancel) == rasat::ApprovalAnswer::No);

        InterlockedExchange(&cancel, 0);
        unsigned long gen2 = gate.arm();
        CHECK(gen2 != 0 && gen2 != gen1);
        CHECK(!gate.answer_generation(gen1, rasat::ApprovalAnswer::Yes));

        HANDLE started = CreateEventW(NULL, TRUE, FALSE, NULL);
        WaitJob job = {&gate, &cancel, rasat::ApprovalAnswer::No, 0, started};
        HANDLE th = CreateThread(NULL, 0, wait_worker, &job, 0, NULL);
        CHECK(th != NULL);
        if (th != NULL) {
            WaitForSingleObject(started, 2000);
            CHECK(WaitForSingleObject(th, 60) == WAIT_TIMEOUT);
            CHECK(gate.answer_generation(gen2, rasat::ApprovalAnswer::Session));
            CHECK(WaitForSingleObject(th, 2000) == WAIT_OBJECT_0);
            CHECK(job.result == rasat::ApprovalAnswer::Session);
            CloseHandle(th);
        }
        CloseHandle(started);
    }
}

struct SyncStressCtx {
    rasat::ApprovalGate gate;
    volatile long cancel;
    volatile long current_gen;
    HANDLE next_event;
    HANDLE req_event;
    HANDLE done_event;
    int rounds;
    int mismatch;
};

static DWORD WINAPI sync_stress_worker(LPVOID raw) {
    SyncStressCtx *ctx = static_cast<SyncStressCtx *>(raw);
    for (int i = 0; i < ctx->rounds; ++i) {
        if (WaitForSingleObject(ctx->next_event, 5000) != WAIT_OBJECT_0) {
            ++ctx->mismatch;
            break;
        }
        int mode = i % 4;
        unsigned long gen = ctx->gate.arm();
        InterlockedExchange(&ctx->current_gen, static_cast<long>(gen));
        SetEvent(ctx->req_event);

        rasat::ApprovalAnswer got = ctx->gate.wait(&ctx->cancel);
        rasat::ApprovalAnswer want = rasat::ApprovalAnswer::No;
        if (mode == 0)
            want = rasat::ApprovalAnswer::Yes;
        else if (mode == 1)
            want = rasat::ApprovalAnswer::Session;
        else if (mode == 2)
            want = rasat::ApprovalAnswer::No;
        else
            want = rasat::ApprovalAnswer::No;

        if (got != want)
            ++ctx->mismatch;
        SetEvent(ctx->done_event);
    }
    return 0;
}

static void test_deterministic_stress_1000_rounds() {
    SyncStressCtx ctx;
    ctx.cancel = 0;
    ctx.current_gen = 0;
    ctx.next_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    ctx.req_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    ctx.done_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    ctx.rounds = 1000;
    ctx.mismatch = 0;

    HANDLE th = CreateThread(NULL, 0, sync_stress_worker, &ctx, 0, NULL);
    CHECK(th != NULL);
    if (th != NULL) {
        unsigned long prev_gen = 0;
        for (int i = 0; i < ctx.rounds; ++i) {
            InterlockedExchange(&ctx.cancel, 0);
            SetEvent(ctx.next_event);

            DWORD wr = WaitForSingleObject(ctx.req_event, 5000);
            if (wr != WAIT_OBJECT_0) {
                CHECK(wr == WAIT_OBJECT_0);
                break;
            }
            unsigned long gen =
                static_cast<unsigned long>(InterlockedCompareExchange(&ctx.current_gen, 0, 0));

            if (prev_gen != 0)
                CHECK(!ctx.gate.answer_generation(prev_gen, rasat::ApprovalAnswer::Yes));

            int mode = i % 4;
            if (mode == 0)
                CHECK(ctx.gate.answer_generation(gen, rasat::ApprovalAnswer::Yes));
            else if (mode == 1)
                CHECK(ctx.gate.answer_generation(gen, rasat::ApprovalAnswer::Session));
            else if (mode == 2)
                CHECK(ctx.gate.answer_generation(gen, rasat::ApprovalAnswer::No));
            else
                InterlockedExchange(&ctx.cancel, 1);

            DWORD dw = WaitForSingleObject(ctx.done_event, 5000);
            if (dw != WAIT_OBJECT_0) {
                CHECK(dw == WAIT_OBJECT_0);
                break;
            }
            prev_gen = gen;
        }
        CHECK(WaitForSingleObject(th, 5000) == WAIT_OBJECT_0);
        CloseHandle(th);
    }
    CloseHandle(ctx.next_event);
    CloseHandle(ctx.req_event);
    CloseHandle(ctx.done_event);
    CHECK(ctx.mismatch == 0);
}

struct TrackedPayload {
    int *destroyed;
    ~TrackedPayload() {
        if (destroyed != nullptr)
            ++(*destroyed);
    }
};

static void test_helpers() {
    CHECK(rasat::normalize_crlf("a\nb\r\nc\rd") == "a\r\nb\r\nc\r\nd");
    CHECK(rasat::normalize_crlf("") == "");

    int destroyed = 0;
    TrackedPayload *p = new TrackedPayload{&destroyed};
    bool ok = rasat::post_ui_payload(NULL, rasat::WM_APP_TEXT, p);
    CHECK(!ok);
    CHECK(destroyed == 1);
}

static void test_wait_null_cancel_and_disarm() {
    // R7-U5: wait(nullptr) iptal bayragi olmadan bekler; cevap yine kabul edilir.
    {
        rasat::ApprovalGate gate;
        HANDLE started = CreateEventW(NULL, TRUE, FALSE, NULL);
        WaitJob job = {&gate, NULL, rasat::ApprovalAnswer::No, 0, started};
        HANDLE th = CreateThread(NULL, 0, wait_worker, &job, 0, NULL);
        CHECK(th != NULL);
        if (th != NULL) {
            WaitForSingleObject(started, 2000);
            CHECK(WaitForSingleObject(th, 60) == WAIT_TIMEOUT);
            gate.answer(rasat::ApprovalAnswer::Session);
            CHECK(WaitForSingleObject(th, 2000) == WAIT_OBJECT_0);
            CHECK(job.result == rasat::ApprovalAnswer::Session);
            CloseHandle(th);
        }
        CloseHandle(started);
    }
    // Kapali kapida wait(nullptr) hemen No doner.
    {
        rasat::ApprovalGate gate;
        gate.close();
        CHECK(gate.wait(NULL) == rasat::ApprovalAnswer::No);
    }
    // disarm: yalniz eslesen nesli iptal eder; eski nesil etkisiz.
    {
        rasat::ApprovalGate gate;
        unsigned long g1 = gate.arm();
        CHECK(g1 != 0);
        gate.disarm(g1);
        CHECK(!gate.answer_generation(g1, rasat::ApprovalAnswer::Yes));
        unsigned long g2 = gate.arm();
        CHECK(g2 != 0 && g2 != g1);
        gate.disarm(g1);
        CHECK(gate.answer_generation(g2, rasat::ApprovalAnswer::Session));
        CHECK(gate.wait(NULL) == rasat::ApprovalAnswer::Session);
    }
}

static void test_single_line_display() {
    CHECK(rasat::single_line_display("ok\ncalc") == "ok \\n calc");
    CHECK(rasat::single_line_display("a\r\nb") == "a \\n b");
    CHECK(rasat::single_line_display("a\rb\tc") == "a \\r b \\t c");
    CHECK(rasat::single_line_display("\xC3\xA7" "al\n" "x") == "\xC3\xA7" "al \\n x");
    CHECK(rasat::single_line_display("duz") == "duz");
    CHECK(rasat::single_line_display("") == "");
}

static LRESULT CALLBACK bridge_test_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg >= rasat::WM_APP_TEXT && msg <= rasat::WM_APP_TURN_DONE) {
        delete reinterpret_cast<TrackedPayload *>(lp);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void test_drain_queued_payloads() {
    // R7-O1: kuyruktaki WM_APP_* yukleri pencere yok edilmeden tuketilir.
    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = bridge_test_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = L"RasatBridgeTestWnd";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, L"RasatBridgeTestWnd", L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                NULL, hinst, NULL);
    CHECK(hwnd != NULL);
    CHECK(rasat::drain_ui_messages(NULL) == 0);
    if (hwnd != NULL) {
        int destroyed = 0;
        CHECK(rasat::post_ui_payload(hwnd, rasat::WM_APP_TEXT, new TrackedPayload{&destroyed}));
        CHECK(rasat::post_ui_payload(hwnd, rasat::WM_APP_TURN_DONE,
                                     new TrackedPayload{&destroyed}));
        CHECK(rasat::drain_ui_messages(hwnd) == 2);
        CHECK(destroyed == 2);
        CHECK(rasat::drain_ui_messages(hwnd) == 0);
        DestroyWindow(hwnd);
    }
    UnregisterClassW(L"RasatBridgeTestWnd", hinst);
}

int main() {
    test_cross_thread_answers();
    test_cancel_under_300ms();
    test_close_resolves_no();
    test_stale_answers_ignored();
    test_deterministic_stress_1000_rounds();
    test_helpers();
    test_wait_null_cancel_and_disarm();
    test_single_line_display();
    test_drain_queued_payloads();

    std::printf("%d/%d PASS\n", g_pass, g_pass + g_fail);
    return g_fail == 0 ? 0 : 1;
}
