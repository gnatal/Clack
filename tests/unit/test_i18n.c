// Part 22: message catalogs are files on disk, so they are hostile input.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/i18n.h"
#include "test_util.h"

static ErrCode parse(const char *json, I18nCatalog **out) {
    return i18n_catalog_parse(str_from_cstr(json), out);
}

static void test_parse_and_lookup(void) {
    I18nCatalog *cat = NULL;
    CHECK(parse("{\"_meta\":{\"language\":\"pt-BR\",\"name\":\"Portugu\\u00eas\",\"direction\":\"ltr\"},"
                "\"messages\":{\"Save\":\"Salvar\",\"%u members\":\"%u membros\",\"Cancel\":\"Cancelar\"}}",
                &cat) == ERR_OK);
    CHECK(i18n_catalog_count(cat) == 3);
    CHECK(strcmp(i18n_catalog_lookup(cat, "Save"), "Salvar") == 0);
    CHECK(strcmp(i18n_catalog_lookup(cat, "%u members"), "%u membros") == 0);
    CHECK(i18n_catalog_lookup(cat, "Missing") == NULL);
    CHECK(strcmp(i18n_catalog_language(cat), "pt-BR") == 0);
    CHECK(strcmp(i18n_catalog_name(cat), "Portugu\xc3\xaas") == 0);
    CHECK(!i18n_catalog_is_rtl(cat));

    i18n_set_active(cat);  // Takes ownership.
    CHECK(strcmp(i18n_tr("Cancel"), "Cancelar") == 0);
    CHECK(strcmp(i18n_tr("Untranslated"), "Untranslated") == 0);
    CHECK(strcmp(i18n_active_language(), "pt-BR") == 0);
    i18n_set_active(NULL);
    CHECK(strcmp(i18n_tr("Cancel"), "Cancel") == 0);
    CHECK(strcmp(i18n_active_language(), "en") == 0);
}

static void test_rtl(void) {
    I18nCatalog *cat = NULL;
    CHECK(parse("{\"_meta\":{\"language\":\"ar\",\"direction\":\"rtl\"},\"messages\":{}}", &cat) == ERR_OK);
    i18n_set_active(cat);
    CHECK(i18n_active_is_rtl());
    i18n_set_active(NULL);
    CHECK(!i18n_active_is_rtl());
}

static void expect_refused(const char *json) {
    I18nCatalog *cat = NULL;
    CHECK(parse(json, &cat) != ERR_OK);
    CHECK(cat == NULL);
}

static void test_hostile_catalogs_refused(void) {
    // A translation that changes printf conversions would reach snprintf.
    expect_refused("{\"_meta\":{\"language\":\"de\"},\"messages\":{\"%u members\":\"%s Mitglieder\"}}");
    expect_refused("{\"_meta\":{\"language\":\"de\"},\"messages\":{\"Save\":\"%n\"}}");
    expect_refused("{\"_meta\":{\"language\":\"de\"},\"messages\":{\"%s and %u\":\"%u und %s\"}}");
    // Language tags become file names.
    expect_refused("{\"_meta\":{\"language\":\"../etc\"},\"messages\":{}}");
    expect_refused("{\"_meta\":{\"language\":\"EN\"},\"messages\":{}}");
    expect_refused("{\"_meta\":{\"language\":\"de\",\"direction\":\"up\"},\"messages\":{}}");
    // Control characters, non-strings, duplicates, missing sections.
    expect_refused("{\"_meta\":{\"language\":\"de\"},\"messages\":{\"Save\":\"Spei\\u0007chern\"}}");
    expect_refused("{\"_meta\":{\"language\":\"de\"},\"messages\":{\"Save\":1}}");
    expect_refused("{\"_meta\":{\"language\":\"de\"},\"messages\":{\"Save\":\"a\",\"Save\":\"b\"}}");
    expect_refused("{\"_meta\":{\"language\":\"de\"},\"messages\":{\"Save\":\"\"}}");
    expect_refused("{\"messages\":{}}");
    expect_refused("{\"_meta\":{\"language\":\"de\"}}");
    expect_refused("[]");
    expect_refused("{\"_meta\":{\"language\":\"de\"},\"messages\":{\"Save\":\"\\ud800\"}}");
    I18nCatalog *cat = NULL;
    CHECK(i18n_catalog_parse(str_make("{}", I18N_MAX_FILE_BYTES + 1u), &cat) == ERR_TOO_LARGE);
}

static void test_formats_and_tags(void) {
    CHECK(i18n_formats_match("Message %.*s", "Mensagem para %.*s"));
    CHECK(i18n_formats_match("100%% done", "100 %% fertig"));
    CHECK(!i18n_formats_match("100%% done", "%d done"));
    CHECK(!i18n_formats_match("%llu", "%lu"));
    CHECK(!i18n_formats_match("a %s", "a"));
    CHECK(i18n_lang_is_valid(str_from_cstr("en")));
    CHECK(i18n_lang_is_valid(str_from_cstr("pt-BR")));
    CHECK(i18n_lang_is_valid(str_from_cstr("zh-Hant")));
    CHECK(!i18n_lang_is_valid(str_from_cstr("e")));
    CHECK(!i18n_lang_is_valid(str_from_cstr("pt_BR")));
    CHECK(!i18n_lang_is_valid(str_from_cstr("pt-")));
    CHECK(!i18n_lang_is_valid(str_from_cstr("en/../x")));
}

static I18nCatalog *load_locale(const char *tag) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.json", CLACK_LOCALES_DIR, tag);
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    if (f == NULL) {
        return NULL;
    }
    static char buf[I18N_MAX_FILE_BYTES];
    size_t len = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    I18nCatalog *cat = NULL;
    CHECK(i18n_catalog_parse(str_make(buf, len), &cat) == ERR_OK);
    return cat;
}

// Every shipped catalog parses, and covers exactly en.json's msgids.
static void test_shipped_locales(void) {
    static const char *const TAGS[] = {"pt-BR", "es", "de", "ar"};
    I18nCatalog *en = load_locale("en");
    CHECK(en != NULL && i18n_catalog_count(en) > 50u);
    for (size_t i = 0; i < sizeof(TAGS) / sizeof(TAGS[0]); i++) {
        I18nCatalog *cat = load_locale(TAGS[i]);
        CHECK(cat != NULL);
        CHECK(strcmp(i18n_catalog_language(cat), TAGS[i]) == 0);
        CHECK(i18n_catalog_count(cat) == i18n_catalog_count(en));
        CHECK(i18n_catalog_lookup(cat, "Preferences") != NULL);
        CHECK(i18n_catalog_is_rtl(cat) == (strcmp(TAGS[i], "ar") == 0));
        i18n_catalog_destroy(&cat);
    }
    i18n_catalog_destroy(&en);
}

int main(void) {
    RUN_TEST(test_parse_and_lookup);
    RUN_TEST(test_rtl);
    RUN_TEST(test_hostile_catalogs_refused);
    RUN_TEST(test_formats_and_tags);
    RUN_TEST(test_shipped_locales);
    return test_finish("i18n");
}
