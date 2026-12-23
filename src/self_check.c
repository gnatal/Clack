#include "self_check.h"

#include <stdio.h>

#include "crypto/crypto.h"
#include "media/ff_lazy.h"
#include "ui/app/app_polish.h"

static bool self_check_report(const char *name, bool is_ok) {
    printf("%s: %s\n", name, is_ok ? "ok" : "FAILED");
    return is_ok;
}

bool self_check_run(void) {
    printf("clack %s\n", CLACK_VERSION_STRING);
    bool has_crypto = self_check_report("crypto", crypto_init() == ERR_OK);
    bool has_locales = self_check_report("locales", app_polish_has_installed_locales());
    bool has_ffmpeg = self_check_report("ffmpeg", ff_lazy_load());
    fflush(stdout);
    return has_crypto && has_locales && has_ffmpeg;
}
