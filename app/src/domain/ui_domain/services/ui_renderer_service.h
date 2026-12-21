#pragma once

#include <atomic>
#include <memory>

#include <lvgl.h>
#include <zephyr/kernel.h>

#include <subsys/threading/thread.h>

#ifdef CONFIG_EERIE_LEAP_UI_FRAME_FLUSH
    #include "frame_flush/frame_batcher.h"
#endif

namespace eerie_leap::domain::ui_domain::services {

using eerie_leap::subsys::threading::IThread;
using eerie_leap::subsys::threading::Thread;

class UiRendererService : public IThread {
private:
    static constexpr int STACK_SIZE = CONFIG_EERIE_LEAP_UI_RENDERER_THREAD_STACK_SIZE;

    std::unique_ptr<Thread> thread_;

    std::atomic<bool> running_ = false;

    // Given whenever LVGL resumes a timer (an invalidation resumes the refresh timer), so the renderer sleeps on it
    // instead of for the period lv_timer_handler() returned. Taken with a timeout of K_FOREVER when no timer is due.
    k_sem wake_{};
    bool resume_registered_ = false;

#ifdef CONFIG_EERIE_LEAP_UI_FRAME_FLUSH
    // Packs a frame's areas into slots and hands the frame to the writer thread (frame_flush/). Installed in
    // Initialize(); when that fails, Zephyr's flush path stays.
    frame_flush::FrameBatcher batcher_;

    void InstallFrameFlush();
    static void BatcherWakeCb(void* data);
#endif

    void ThreadEntry() override;

    void Render();
    static void ResumeCb(void* data);
    static void DisplayInvalidateCb(lv_event_t* e);

public:
    static constexpr int PRIORITY = 8;

    UiRendererService();
    ~UiRendererService() override;
    UiRendererService(const UiRendererService&) = delete;
    UiRendererService& operator=(const UiRendererService&) = delete;
    UiRendererService(UiRendererService&&) = delete;
    UiRendererService& operator=(UiRendererService&&) = delete;

    int Initialize();

    void Start();
    void Stop();
};

} // namespace eerie_leap::domain::ui_domain::services
