#include <stdlib.h>

#include "platform/plat_idle.h"
#include "platform/plat_idle_wayland.h"
#include "platform/plat_proc.h"
#include "test_util.h"

#define SKIPPED         77
#define THRESHOLD_MS    500u
#define POLL_US         20000L
#define WAIT_MS         5000
#define DESKTOP_WAIT_MS 15000
#define DESKTOP_IDLE_MS 10000

static int64_t now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

static bool wait_idle_between(const PlatIdleWayland *monitor, int64_t low, int64_t high) {
    int64_t deadline = now_ms() + WAIT_MS;
    while (now_ms() < deadline) {
        int64_t idle = plat_idle_wayland_ms(monitor);
        if (idle >= low && idle <= high) {
            return true;
        }
        test_sleep_us(POLL_US);
    }
    return false;
}

static void run_helper(const char *const argv[]) {
    PlatChild child = {0};
    CHECK(plat_spawn(argv, &child) == ERR_OK);
    CHECK(plat_child_wait(&child) == 0);
}

static void press_key(void) {
    const char *argv[] = {"wtype", "x", NULL};
    run_helper(argv);
}

static void test_bad_arguments(void) {
    PlatIdleWayland *monitor = NULL;
    CHECK(plat_idle_wayland_start(0, &monitor) == ERR_INVALID_ARG);
    CHECK(plat_idle_wayland_start(THRESHOLD_MS, NULL) == ERR_INVALID_ARG);
    CHECK(plat_idle_wayland_ms(NULL) == -1);
    plat_idle_wayland_stop(&monitor);
    plat_idle_wayland_stop(NULL);
}

static void test_idle_grows_and_input_resets_it(void) {
    PlatIdleWayland *monitor = NULL;
    CHECK(plat_idle_wayland_start(THRESHOLD_MS, &monitor) == ERR_OK);
    CHECK(wait_idle_between(monitor, 0, 0));
    CHECK(wait_idle_between(monitor, THRESHOLD_MS, THRESHOLD_MS + 200));
    int64_t idle_before = plat_idle_wayland_ms(monitor);
    int64_t clock_before = now_ms();
    test_sleep_us(1000000L);
    int64_t drift = (plat_idle_wayland_ms(monitor) - idle_before) - (now_ms() - clock_before);
    CHECK(drift >= -50 && drift <= 50);
    press_key();
    CHECK(wait_idle_between(monitor, 0, 0));
    CHECK(wait_idle_between(monitor, THRESHOLD_MS, THRESHOLD_MS + 200));
    plat_idle_wayland_stop(&monitor);
    CHECK(monitor == NULL);
}

static void test_stop_right_after_start(void) {
    for (int i = 0; i < 20; i++) {
        PlatIdleWayland *monitor = NULL;
        CHECK(plat_idle_wayland_start(THRESHOLD_MS, &monitor) == ERR_OK);
        plat_idle_wayland_stop(&monitor);
    }
}

static void test_desktop_idle_time(void) {
    plat_idle_start();
    plat_idle_start();
    int64_t deadline = now_ms() + DESKTOP_WAIT_MS;
    while (plat_idle_ms() < DESKTOP_IDLE_MS && now_ms() < deadline) {
        test_sleep_us(POLL_US);
    }
    CHECK(plat_idle_ms() >= DESKTOP_IDLE_MS);
    plat_idle_stop();
    plat_idle_stop();
    CHECK(plat_idle_ms() == -1);
}

static void test_compositor_exit(void) {
    PlatIdleWayland *monitor = NULL;
    CHECK(plat_idle_wayland_start(THRESHOLD_MS, &monitor) == ERR_OK);
    CHECK(wait_idle_between(monitor, THRESHOLD_MS, INT64_MAX));
    PlatChild child = {0};
    const char *argv[] = {"swaymsg", "exit", NULL};
    CHECK(plat_spawn(argv, &child) == ERR_OK);
    (void)plat_child_wait(&child);
    CHECK(wait_idle_between(monitor, -1, -1));
    plat_idle_wayland_stop(&monitor);
}

int main(void) {
    if (getenv("WAYLAND_DISPLAY") == NULL || getenv("SWAYSOCK") == NULL) {
        fprintf(stderr, "test_idle_wayland: skipped (run tools/ci/idle_wayland.sh)\n");
        return SKIPPED;
    }
    RUN_TEST(test_bad_arguments);
    RUN_TEST(test_idle_grows_and_input_resets_it);
    RUN_TEST(test_stop_right_after_start);
    RUN_TEST(test_desktop_idle_time);
    RUN_TEST(test_compositor_exit);
    return test_finish("test_idle_wayland");
}
