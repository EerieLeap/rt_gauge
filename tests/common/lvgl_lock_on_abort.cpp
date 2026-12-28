#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

#include "domain/ui_domain/lvgl_lock.h"

// A test that fails or skips is aborted, so the ScopedLvglLock objects on its stack are never destroyed and the LVGL
// lock stays held: the suite's after function or the next test would wait for it forever. Linked with
// --wrap=ztest_test_fail and --wrap=ztest_test_skip by rt_gauge_test_release_lvgl_lock_on_abort().

namespace {

using eerie_leap::domain::ui_domain::LvglLock;

// The thread ztest runs a test on. A failure on another thread (a suite's setup or after function, on the main
// thread) aborts nothing, and the locks it holds stay in use.
k_tid_t test_thread = nullptr;

void RecordTestThread(const ztest_unit_test*, void*) {
    test_thread = k_current_get();
}

void ReleaseLvglLock() {
    if(k_is_in_isr() || k_current_get() != test_thread)
        return;

    auto& lock = LvglLock::GetInstance();
    while(lock.IsHeldByCurrentThread())
        lock.Unlock();
}

} // namespace

ZTEST_RULE(release_lvgl_lock_on_abort, RecordTestThread, nullptr);

extern "C" {

void __real_ztest_test_fail(void);
void __real_ztest_test_skip(void);

void __wrap_ztest_test_fail(void) {
    ReleaseLvglLock();
    __real_ztest_test_fail();
}

void __wrap_ztest_test_skip(void) {
    ReleaseLvglLock();
    __real_ztest_test_skip();
}
}
