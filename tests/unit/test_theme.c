#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/str.h"
#include "test_util.h"
#include "ui/model/settings/prefs.h"
#include "ui/theme/theme.h"
#include "ui/theme/theme_json.h"

static bool color_eq(Clay_Color a, float r, float g, float b, float alpha) {
    return a.r == r && a.g == g && a.b == b && a.a == alpha;
}

static void test_presets_and_switching(void) {
    size_t count = ui_theme_preset_count();
    CHECK(count >= 12u);
    CHECK(strcmp(ui_theme_active()->id, "dark-plus") == 0);
    CHECK(!ui_theme_active()->is_light);

    for (size_t i = 0; i < count; i++) {
        const UiTheme *t = ui_theme_preset_at(i);
        CHECK(t != NULL);
        CHECK(t->id[0] != '\0');
        CHECK(t->name[0] != '\0');
        CHECK(!t->is_custom);
        if (t->is_light) {
            CHECK(ui_theme_luminance(t->bg) > 140.0f);
        } else {
            CHECK(ui_theme_luminance(t->bg) <= 140.0f);
        }
        for (size_t j = i + 1; j < count; j++) {
            CHECK(strcmp(t->id, ui_theme_preset_at(j)->id) != 0);
        }
    }

    CHECK(ui_theme_select_preset(str_from_cstr("light-plus")));
    CHECK(ui_theme_active()->is_light);
    CHECK(strcmp(ui_theme_active()->id, "light-plus") == 0);

    CHECK(ui_theme_select_preset(str_from_cstr("dracula")));
    CHECK(!ui_theme_active()->is_light);
    CHECK(strcmp(ui_theme_active()->id, "dracula") == 0);

    CHECK(!ui_theme_select_preset(str_from_cstr("no-such-theme")));
    CHECK(strcmp(ui_theme_active()->id, "dracula") == 0);

    Clay_Color on_white = ui_theme_contrast_text((Clay_Color){255, 255, 255, 255});
    Clay_Color on_black = ui_theme_contrast_text((Clay_Color){0, 0, 0, 255});
    CHECK(ui_theme_luminance(on_white) < 60.0f);
    CHECK(ui_theme_luminance(on_black) > 200.0f);

    ui_theme_select_preset(str_from_cstr("dark-plus"));
}

static void test_hex_color_parsing(void) {
    Clay_Color c = {0};
    CHECK(theme_json_parse_hex_color(str_from_cstr("#f0a"), &c));
    CHECK(color_eq(c, 255, 0, 170, 255));

    CHECK(theme_json_parse_hex_color(str_from_cstr("#0F84"), &c));
    CHECK(color_eq(c, 0, 255, 136, 68));

    CHECK(theme_json_parse_hex_color(str_from_cstr("#1E1E1E"), &c));
    CHECK(color_eq(c, 30, 30, 30, 255));

    CHECK(theme_json_parse_hex_color(str_from_cstr("#264F78AA"), &c));
    CHECK(color_eq(c, 38, 79, 120, 170));

    CHECK(!theme_json_parse_hex_color(str_from_cstr(""), &c));
    CHECK(!theme_json_parse_hex_color(str_from_cstr("1E1E1E"), &c));
    CHECK(!theme_json_parse_hex_color(str_from_cstr("#12"), &c));
    CHECK(!theme_json_parse_hex_color(str_from_cstr("#12345"), &c));
    CHECK(!theme_json_parse_hex_color(str_from_cstr("#1234567"), &c));
    CHECK(!theme_json_parse_hex_color(str_from_cstr("#GGGGGG"), &c));
}

static void test_jsonc_valid_vscode_theme(void) {
    const char *doc =
        "\xEF\xBB\xBF"
        "// Custom VS Code Theme\n"
        "{\n"
        "  \"name\": \"Nordic Night\",\n"
        "  \"colors\": {\n"
        "    /* Workbench surfaces */\n"
        "    \"editor.background\": \"#2E3440\",\n"
        "    \"sideBar.background\": \"#272C36\",\n"
        "    \"button.background\": \"#88C0D0\",\n"
        "    \"textLink.foreground\": \"#81A1C1\",\n"
        "    \"editor.foreground\": \"#ECEFF4\",\n"
        "  },\n"
        "  \"tokenColors\": [\n"
        "    {\n"
        "      \"scope\": \"comment, punctuation.definition.comment\",\n"
        "      \"settings\": { \"foreground\": \"#616E88\" }\n"
        "    },\n"
        "    {\n"
        "      \"scope\": [\"keyword.control\", \"storage.type\"],\n"
        "      \"settings\": { \"foreground\": \"#81A1C1\" }\n"
        "    },\n"
        "    {\n"
        "      \"scope\": \"string.quoted\",\n"
        "      \"settings\": { \"foreground\": \"#A3BE8C\" }\n"
        "    },\n"
        "    {\n"
        "      \"scope\": \"entity.name.function\",\n"
        "      \"settings\": { \"foreground\": \"#88C0D0\" }\n"
        "    },\n"
        "  ],\n"
        "  \"type\": \"dark\",\n"
        "}\n";

    UiTheme theme = {0};
    ErrCode err = theme_json_parse(str_from_cstr(doc), str_from_cstr("Nordic Night.theme"), &theme);
    CHECK(err == ERR_OK);
    CHECK(theme.is_custom);
    CHECK(!theme.is_light);
    CHECK(strcmp(theme.id, "nordic-night-theme") == 0);
    CHECK(strcmp(theme.name, "Nordic Night") == 0);
    CHECK(color_eq(theme.bg, 0x2E, 0x34, 0x40, 255));
    CHECK(color_eq(theme.sidebar, 0x27, 0x2C, 0x36, 255));
    CHECK(color_eq(theme.button, 0x88, 0xC0, 0xD0, 255));
    CHECK(ui_theme_luminance(theme.text_on_accent) < 60.0f);
    CHECK(color_eq(theme.syntax.comment, 0x61, 0x6E, 0x88, 255));
    CHECK(color_eq(theme.syntax.keyword, 0x81, 0xA1, 0xC1, 255));
    CHECK(color_eq(theme.syntax.string, 0xA3, 0xBE, 0x8C, 255));
    CHECK(color_eq(theme.syntax.function, 0x88, 0xC0, 0xD0, 255));
}

static void test_jsonc_minimal_light_fallback(void) {
    const char *doc = "{ \"colors\": { \"editor.background\": \"#FAFAFA\" } }";
    UiTheme theme = {0};
    CHECK(theme_json_parse(str_from_cstr(doc), str_from_cstr("paper"), &theme) == ERR_OK);
    CHECK(theme.is_light);
    CHECK(strcmp(theme.name, "paper") == 0);
    CHECK(ui_theme_luminance(theme.text) < 90.0f);
    CHECK(theme.sidebar.r < theme.bg.r);
}

static void test_jsonc_rejects_bad_inputs(void) {
    UiTheme theme = {0};
    CHECK(theme_json_parse(str_make("", 0), str_from_cstr("x"), &theme) != ERR_OK);
    CHECK(theme_json_parse(str_from_cstr("[]"), str_from_cstr("x"), &theme) == ERR_MALFORMED_PACKET);
    CHECK(theme_json_parse(str_from_cstr("{ \"name\": \"no colors\" }"), str_from_cstr("x"), &theme) ==
          ERR_MALFORMED_PACKET);
    CHECK(theme_json_parse(str_from_cstr("{ \"colors\": {} } trailing"), str_from_cstr("x"), &theme) ==
          ERR_MALFORMED_PACKET);
    CHECK(theme_json_parse(str_make("{\"colors\":{\"\xFF\":\"#000\"}}", 23), str_from_cstr("x"), &theme) ==
          ERR_INVALID_UTF8);

    char deep[256];
    size_t pos = 0;
    memcpy(deep + pos, "{\"colors\":{},\"extra\":", 21);
    pos += 21;
    for (int i = 0; i < 40; i++) {
        deep[pos++] = '[';
    }
    for (int i = 0; i < 40; i++) {
        deep[pos++] = ']';
    }
    deep[pos++] = '}';
    deep[pos] = '\0';
    CHECK(theme_json_parse(str_make(deep, pos), str_from_cstr("deep"), &theme) == ERR_MALFORMED_PACKET);

    size_t huge_len = THEME_JSON_MAX_BYTES + 16u;
    char *huge = malloc(huge_len);
    CHECK(huge != NULL);
    memset(huge, ' ', huge_len);
    huge[0] = '{';
    huge[huge_len - 1] = '}';
    CHECK(theme_json_parse(str_make(huge, huge_len), str_from_cstr("huge"), &theme) == ERR_FRAME_TOO_LARGE);
    free(huge);
}

static void test_id_sanitization(void) {
    char id[UI_THEME_ID_MAX];
    CHECK(theme_json_sanitize_id(str_from_cstr("../../etc/passwd"), id) == ERR_OK);
    CHECK(strchr(id, '/') == NULL && strchr(id, '.') == NULL);

    CHECK(theme_json_sanitize_id(str_from_cstr("  My Cool Theme!! "), id) == ERR_OK);
    CHECK(strcmp(id, "my-cool-theme") == 0);

    CHECK(theme_json_sanitize_id(str_from_cstr("///..."), id) == ERR_OK);
    CHECK(strcmp(id, "custom-theme") == 0);
}

static void test_prefs_round_trip(void) {
    UiPrefs p;
    ui_prefs_defaults(&p);
    CHECK(strcmp(p.theme_id, "dark-plus") == 0);
    CHECK(p.zoom_pct == 100u);
    CHECK(p.density == UI_DENSITY_COMFORTABLE);
    CHECK(!p.reduced_motion);

    snprintf(p.theme_id, sizeof(p.theme_id), "%s", "custom:nordic-night");
    p.zoom_pct = 120u;
    p.density = UI_DENSITY_COMPACT;
    p.reduced_motion = true;
    p.call_live_captions = true;
    snprintf(p.captions_model_path, sizeof(p.captions_model_path), "%s", "/models/ggml-base.en.bin");

    char buf[PREFS_MAX_BYTES];
    size_t len = 0;
    CHECK(ui_prefs_format(&p, buf, sizeof(buf), &len) == ERR_OK);

    UiPrefs parsed = {0};
    CHECK(ui_prefs_parse(str_make(buf, len), &parsed));
    CHECK(strcmp(parsed.theme_id, "custom:nordic-night") == 0);
    CHECK(parsed.zoom_pct == 120u);
    CHECK(parsed.density == UI_DENSITY_COMPACT);
    CHECK(parsed.reduced_motion);
    CHECK(parsed.call_live_captions);
    CHECK(strcmp(parsed.captions_model_path, "/models/ggml-base.en.bin") == 0);

    CHECK(ui_prefs_parse(str_from_cstr("{\"theme\":\"monokai\",\"zoom_pct\":999}"), &parsed));
    CHECK(strcmp(parsed.theme_id, "monokai") == 0);
    CHECK(parsed.zoom_pct == UI_ZOOM_MAX_PCT);
    CHECK(ui_prefs_parse(str_from_cstr("{\"zoom_pct\":10}"), &parsed));
    CHECK(parsed.zoom_pct == UI_ZOOM_MIN_PCT);

    const char *tmp = "/tmp/clack_test_prefs.json";
    SDL_RemovePath(tmp);
    CHECK(ui_prefs_save(tmp, &p) == ERR_OK);
    UiPrefs loaded = {0};
    CHECK(ui_prefs_load(tmp, &loaded) == ERR_OK);
    CHECK(strcmp(loaded.theme_id, p.theme_id) == 0);
    CHECK(loaded.zoom_pct == p.zoom_pct);
    CHECK(loaded.density == p.density);
    CHECK(loaded.reduced_motion == p.reduced_motion);
    SDL_RemovePath(tmp);
}

static double wcag_linear(float channel) {
    double s = (double)channel / 255.0;
    return (s <= 0.03928) ? (s / 12.92) : pow((s + 0.055) / 1.055, 2.4);
}

static double wcag_luminance(Clay_Color c) {
    return 0.2126 * wcag_linear(c.r) + 0.7152 * wcag_linear(c.g) + 0.0722 * wcag_linear(c.b);
}

static double wcag_ratio(Clay_Color a, Clay_Color b) {
    double l1 = wcag_luminance(a);
    double l2 = wcag_luminance(b);
    if (l1 < l2) {
        double tmp = l1;
        l1 = l2;
        l2 = tmp;
    }
    return (l1 + 0.05) / (l2 + 0.05);
}

static void check_theme_contrast(const char *id, double min_ratio) {
    const UiTheme *t = ui_theme_find_preset(str_from_cstr(id));
    CHECK(t != NULL);
    if (t == NULL) {
        return;
    }
    CHECK(wcag_ratio(t->text, t->bg) >= min_ratio);
    CHECK(wcag_ratio(t->text, t->sidebar) >= min_ratio);
    CHECK(wcag_ratio(t->text, t->modal) >= min_ratio);
    CHECK(wcag_ratio(t->text, t->input_bg) >= min_ratio);
    CHECK(wcag_ratio(t->text, t->code_bg) >= min_ratio);
    CHECK(wcag_ratio(t->text_dim, t->bg) >= min_ratio);
    CHECK(wcag_ratio(t->text_dim, t->sidebar) >= min_ratio);
    CHECK(wcag_ratio(t->text_dim, t->modal) >= min_ratio);
    CHECK(wcag_ratio(t->text_dim, t->input_bg) >= min_ratio);
    CHECK(wcag_ratio(t->row_active_text, t->row_active) >= min_ratio);
    CHECK(wcag_ratio(t->text_on_accent, t->button) >= min_ratio);
    CHECK(wcag_ratio(t->text_on_accent, t->button_hover) >= min_ratio);
    CHECK(wcag_ratio(t->text_on_accent, t->badge) >= min_ratio);
    CHECK(wcag_ratio(t->link, t->bg) >= min_ratio);
    CHECK(wcag_ratio(t->link_hover, t->bg) >= min_ratio);
    CHECK(wcag_ratio(t->accent_self, t->bg) >= min_ratio);
    CHECK(wcag_ratio(t->accent_peer, t->bg) >= min_ratio);
    CHECK(wcag_ratio(t->status_ok, t->bg) >= 4.5);
    CHECK(wcag_ratio(t->status_wait, t->bg) >= 4.5);
    CHECK(wcag_ratio(t->status_error, t->bg) >= 4.5);
}

static void test_wcag_contrast(void) {
    check_theme_contrast("dark-plus", 4.5);
    check_theme_contrast("light-plus", 4.5);
    check_theme_contrast("hc-dark", 7.0);
    check_theme_contrast("hc-light", 7.0);
}

int main(void) {
    RUN_TEST(test_presets_and_switching);
    RUN_TEST(test_hex_color_parsing);
    RUN_TEST(test_jsonc_valid_vscode_theme);
    RUN_TEST(test_jsonc_minimal_light_fallback);
    RUN_TEST(test_jsonc_rejects_bad_inputs);
    RUN_TEST(test_id_sanitization);
    RUN_TEST(test_prefs_round_trip);
    RUN_TEST(test_wcag_contrast);
    return test_finish("theme");
}
