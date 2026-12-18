#ifndef CLACK_CORE_I18N_H
#define CLACK_CORE_I18N_H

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
const char *i18n_catalog_lookup(const I18nCatalog *catalog, const char *msgid);
size_t i18n_catalog_count(const I18nCatalog *catalog);
const char *i18n_catalog_language(const I18nCatalog *catalog);
const char *i18n_catalog_name(const I18nCatalog *catalog);
bool i18n_catalog_is_rtl(const I18nCatalog *catalog);

bool i18n_lang_is_valid(StrSlice tag);
bool i18n_formats_match(const char *a, const char *b);

void i18n_set_active(I18nCatalog *catalog);
#if defined(__GNUC__) || defined(__clang__)
#define I18N_FORMAT_ARG __attribute__((format_arg(1)))
#else
#define I18N_FORMAT_ARG
#endif
const char *i18n_tr(const char *msgid) I18N_FORMAT_ARG;
bool i18n_active_is_rtl(void);
const char *i18n_active_language(void);

#define TR(msgid) i18n_tr(msgid)

#endif
