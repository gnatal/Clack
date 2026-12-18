#ifndef CLACK_MEDIA_SNIFF_H
#define CLACK_MEDIA_SNIFF_H

#include "core/attachment.h"
#include "core/str.h"

#define MEDIA_SNIFF_BYTES 16u

AttachKind media_sniff(ByteSlice head);

#endif
