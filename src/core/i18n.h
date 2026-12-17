#ifndef CLACK_CORE_I18N_H
#define CLACK_CORE_I18N_H

// Part 22: message catalogs for UI translation.
//
// Catalogs are locales/<tag>.json, gettext-style: the English source string
// is the key, so an untranslated string simply shows in English.
//
//   {
//     "_meta": {"language": "pt-BR", "name": "Português (Brasil)", "direction": "ltr"},
//     "messages": {"Settings": "Configurações", "%u members": "%u membros"}
//   }
//
// A catalog is a file on disk, so it is parsed as untrusted input: size and
// entry caps, strict JSON (core/json.h), UTF-8, no control characters, and
// a translation must keep the source's printf conversions in the same order
// (a "%s" swapped for "%n" would otherwise reach snprintf).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define I18N_MAX_FILE_BYTES   (256u * 1024u)
#define I18N_MAX_ENTRIES      2048u
#define I18N_MAX_STRING_BYTES 512u
#define I18N_LANG_MAX         16u
#define I18N_NAME_MAX         48u

typedef struct I18nCatalog I18nCatalog;

ErrCode i18n_catalog_parse(StrSlice json, I18nCatalog **out_catalog);
void i18n_catalog_destroy(I18nCatalog **catalog);
// NULL when the catalog has no entry for msgid.
const char *i18n_catalog_lookup(const I18nCatalog *catalog, const char *msgid);
size_t i18n_catalog_count(const I18nCatalog *catalog);
const char *i18n_catalog_language(const I18nCatalog *catalog);
const char *i18n_catalog_name(const I18nCatalog *catalog);
bool i18n_catalog_is_rtl(const I18nCatalog *catalog);

// "en", "pt-BR", "zh-Hant"-style tags only: they become file names.
bool i18n_lang_is_valid(StrSlice tag);
// True when the printf conversions of `a` and `b` match in order.
bool i18n_formats_match(const char *a, const char *b);

// The process-wide active catalog. Main thread only (the UI reads it while
// laying out a frame). Takes ownership; NULL returns to English.
void i18n_set_active(I18nCatalog *catalog);
// format_arg lets -Wformat check TR("%u members") against its English
// literal; i18n_catalog_parse refuses translations whose conversions differ.
#if defined(__GNUC__) || defined(__clang__)
#define I18N_FORMAT_ARG __attribute__((format_arg(1)))
#else
#define I18N_FORMAT_ARG
#endif
const char *i18n_tr(const char *msgid) I18N_FORMAT_ARG;
bool i18n_active_is_rtl(void);
const char *i18n_active_language(void);  // "en" when none.

#define TR(msgid) i18n_tr(msgid)

#endif
