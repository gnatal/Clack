#include <stddef.h>
#include <stdint.h>

#include "core/card.h"
#include "features/apps/slack_payload.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    StrSlice input = str_make((const char *)data, size);
    static char body[8193];
    size_t len = 0;
    Card card;
    if (card_parse(input, &card) == ERR_OK && card_validate(&card) != ERR_OK) {
        __builtin_trap();
    }
    (void)card_normalize_body(input, body, sizeof(body), &len);
    if (slack_payload_to_body(input, body, sizeof(body), &len) != ERR_OK) {
        return 0;
    }
    if (len == 0 || len >= sizeof(body) || !utf8_is_valid(body, len) || str_has_control_chars(str_make(body, len), true)) {
        __builtin_trap();
    }
    return 0;
}
