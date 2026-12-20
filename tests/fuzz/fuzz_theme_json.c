#include <stddef.h>
#include <stdint.h>

#include "core/str.h"
#include "ui/model/settings/prefs.h"
#include "ui/theme/theme.h"
#include "ui/theme/theme_json.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    StrSlice input = str_make((const char *)data, size);
    UiTheme theme = {0};
    (void)theme_json_parse(input, str_from_cstr("fuzz"), &theme);
    UiPrefs prefs = {0};
    (void)ui_prefs_parse(input, &prefs);
    return 0;
}
