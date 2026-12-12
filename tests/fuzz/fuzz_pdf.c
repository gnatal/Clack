#include <stddef.h>
#include <stdint.h>

#include "media/pdf.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    ByteSlice slice = bytes_make(data, size);
    PdfInfo info = {0};
    if (pdf_probe(slice, &info) == ERR_OK) {
        PdfPreview preview = {0};
        if (pdf_render_preview(slice, 0u, 128u, 128u, &preview) == ERR_OK) {
            pdf_preview_free(&preview);
        }
    }
    return 0;
}
