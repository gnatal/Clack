#ifndef CLACK_SERVER_EXPORT_ZIP_H
#define CLACK_SERVER_EXPORT_ZIP_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "core/err.h"
#include "core/str.h"

#define ZIP_MAX_ENTRIES     65000u
#define ZIP_MAX_NAME_BYTES  255u
#define ZIP_MAX_ARCHIVE     0xFFFF0000ull

typedef struct ZipWriter ZipWriter;

ErrCode zip_writer_create(FILE *out, ZipWriter **out_writer);
void zip_writer_destroy(ZipWriter **writer);

ErrCode zip_writer_add(ZipWriter *writer, StrSlice name, ByteSlice data);
ErrCode zip_writer_finish(ZipWriter *writer, uint64_t *out_bytes);

bool zip_name_is_safe(StrSlice name);

typedef bool (*ZipEntryVisitor)(StrSlice name, ByteSlice data, void *userdata);

ErrCode zip_check(FILE *in, uint64_t max_entry_bytes, ZipEntryVisitor visit, void *userdata,
                  uint32_t *out_entries);

#endif
