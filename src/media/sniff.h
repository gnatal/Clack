#ifndef CLACK_MEDIA_SNIFF_H
#define CLACK_MEDIA_SNIFF_H

#include "core/attachment.h"
#include "core/str.h"

// Decides how an attachment is presented from its first bytes ("magic
// numbers"), never from the file name or from what the sender claims. Pure
// function, unit tested.
//
// Only formats the decoders are allowed to open (see media/decode.c) are
// recognised; everything else is ATTACH_KIND_FILE and is never decoded.

#define MEDIA_SNIFF_BYTES 16u  // Bytes worth passing in (more are ignored).

AttachKind media_sniff(ByteSlice head);

#endif
