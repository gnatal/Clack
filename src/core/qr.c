#include "core/qr.h"

#include <string.h>

// Error correction level M, versions 1..10 (ISO/IEC 18004 table 9).
typedef struct {
    uint8_t ec_per_block;
    uint8_t group1_blocks;
    uint8_t group1_data;  // Data codewords per block in group 1 (group 2 has one more).
    uint8_t group2_blocks;
    uint8_t align_count;
    uint8_t align[3];     // Alignment pattern centres (besides 6, which is always first).
} QrVersionInfo;

static const QrVersionInfo QR_VERSIONS[QR_MAX_VERSION + 1u] = {
    {0, 0, 0, 0, 0, {0, 0, 0}},
    {10, 1, 16, 0, 0, {0, 0, 0}},
    {16, 1, 28, 0, 1, {18, 0, 0}},
    {26, 1, 44, 0, 1, {22, 0, 0}},
    {18, 2, 32, 0, 1, {26, 0, 0}},
    {24, 2, 43, 0, 1, {30, 0, 0}},
    {16, 4, 27, 0, 1, {34, 0, 0}},
    {18, 4, 31, 0, 2, {22, 38, 0}},
    {22, 2, 38, 2, 2, {24, 42, 0}},
    {22, 3, 36, 2, 2, {26, 46, 0}},
    {26, 4, 43, 1, 2, {28, 50, 0}},
};

#define QR_MAX_CODEWORDS 346u
#define QR_MAX_EC        26u

typedef struct {
    uint8_t is_function[QR_MAX_SIZE * QR_MAX_SIZE];
} QrScratch;

static uint32_t qr_data_codewords(uint32_t v) {
    const QrVersionInfo *vi = &QR_VERSIONS[v];
    return (uint32_t)vi->group1_blocks * vi->group1_data + (uint32_t)vi->group2_blocks * (vi->group1_data + 1u);
}

static uint32_t qr_block_count(uint32_t v) {
    return (uint32_t)QR_VERSIONS[v].group1_blocks + QR_VERSIONS[v].group2_blocks;
}

static uint32_t qr_capacity_bytes(uint32_t v) {
    uint32_t count_bits = (v < 10u) ? 8u : 16u;
    return (qr_data_codewords(v) * 8u - 4u - count_bits) / 8u;
}

// ===========================================================================
// Reed-Solomon over GF(256), polynomial x^8 + x^4 + x^3 + x^2 + 1
// ===========================================================================

static uint8_t qr_gf_mul(uint8_t a, uint8_t b) {
    uint32_t product = 0;
    for (int bit = 7; bit >= 0; bit--) {
        product = (product << 1) ^ ((product >> 7) * 0x11Du);
        product ^= ((uint32_t)(b >> bit) & 1u) * a;
    }
    return (uint8_t)product;
}

static void qr_rs_generator(uint32_t degree, uint8_t out[QR_MAX_EC]) {
    memset(out, 0, QR_MAX_EC);
    out[degree - 1u] = 1;
    uint8_t root = 1;
    for (uint32_t i = 0; i < degree; i++) {
        for (uint32_t j = 0; j < degree; j++) {
            out[j] = qr_gf_mul(out[j], root);
            if (j + 1u < degree) {
                out[j] ^= out[j + 1u];
            }
        }
        root = qr_gf_mul(root, 0x02);
    }
}

static void qr_rs_remainder(const uint8_t *data, uint32_t len, const uint8_t *gen, uint32_t degree,
                            uint8_t out[QR_MAX_EC]) {
    memset(out, 0, QR_MAX_EC);
    for (uint32_t i = 0; i < len; i++) {
        uint8_t factor = data[i] ^ out[0];
        memmove(out, out + 1, degree - 1u);
        out[degree - 1u] = 0;
        for (uint32_t j = 0; j < degree; j++) {
            out[j] ^= qr_gf_mul(gen[j], factor);
        }
    }
}

// ===========================================================================
// Codewords
// ===========================================================================

typedef struct {
    uint8_t *buf;
    uint32_t bit_len;
} QrBits;

static void qr_put_bits(QrBits *b, uint32_t value, uint32_t count) {
    for (int i = (int)count - 1; i >= 0; i--) {
        uint32_t bit = (value >> i) & 1u;
        b->buf[b->bit_len >> 3] |= (uint8_t)(bit << (7u - (b->bit_len & 7u)));
        b->bit_len++;
    }
}

static void qr_data_bits(ByteSlice data, uint32_t v, uint8_t *out) {
    uint32_t capacity = qr_data_codewords(v);
    memset(out, 0, capacity);
    QrBits bits = {.buf = out, .bit_len = 0};
    qr_put_bits(&bits, 0x4u, 4);  // Byte mode.
    qr_put_bits(&bits, (uint32_t)data.len, (v < 10u) ? 8u : 16u);
    for (size_t i = 0; i < data.len; i++) {
        qr_put_bits(&bits, data.ptr[i], 8);
    }
    uint32_t room = capacity * 8u - bits.bit_len;
    qr_put_bits(&bits, 0, (room < 4u) ? room : 4u);  // Terminator.
    bits.bit_len = (bits.bit_len + 7u) & ~7u;
    bool is_first_pad = true;
    while (bits.bit_len < capacity * 8u) {
        qr_put_bits(&bits, is_first_pad ? 0xECu : 0x11u, 8);
        is_first_pad = !is_first_pad;
    }
}

// Splits into blocks, appends each block's EC, and interleaves.
static uint32_t qr_codewords(ByteSlice data, uint32_t v, uint8_t out[QR_MAX_CODEWORDS]) {
    const QrVersionInfo *vi = &QR_VERSIONS[v];
    uint8_t raw[QR_MAX_CODEWORDS];
    qr_data_bits(data, v, raw);
    uint8_t gen[QR_MAX_EC];
    qr_rs_generator(vi->ec_per_block, gen);
    uint32_t blocks = qr_block_count(v);
    uint8_t ec[8][QR_MAX_EC];
    uint32_t offsets[8];
    uint32_t lens[8];
    uint32_t pos = 0;
    for (uint32_t b = 0; b < blocks; b++) {
        lens[b] = vi->group1_data + ((b >= vi->group1_blocks) ? 1u : 0u);
        offsets[b] = pos;
        qr_rs_remainder(raw + pos, lens[b], gen, vi->ec_per_block, ec[b]);
        pos += lens[b];
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i <= vi->group1_data; i++) {
        for (uint32_t b = 0; b < blocks; b++) {
            if (i < lens[b]) {
                out[n++] = raw[offsets[b] + i];
            }
        }
    }
    for (uint32_t i = 0; i < vi->ec_per_block; i++) {
        for (uint32_t b = 0; b < blocks; b++) {
            out[n++] = ec[b][i];
        }
    }
    return n;
}

// ===========================================================================
// Function patterns
// ===========================================================================

static void qr_set(QrCode *qr, QrScratch *s, int32_t x, int32_t y, bool is_dark) {
    if (x < 0 || y < 0 || (uint32_t)x >= qr->size || (uint32_t)y >= qr->size) {
        return;
    }
    size_t at = (size_t)y * qr->size + (size_t)x;
    qr->modules[at] = is_dark ? 1u : 0u;
    s->is_function[at] = 1u;
}

static int32_t qr_abs(int32_t v) {
    return (v < 0) ? -v : v;
}

static int32_t qr_max(int32_t a, int32_t b) {
    return (a > b) ? a : b;
}

static void qr_finder(QrCode *qr, QrScratch *s, int32_t cx, int32_t cy) {
    for (int32_t dy = -4; dy <= 4; dy++) {
        for (int32_t dx = -4; dx <= 4; dx++) {
            int32_t dist = qr_max(qr_abs(dx), qr_abs(dy));  // Chebyshev distance.
            qr_set(qr, s, cx + dx, cy + dy, dist != 2 && dist != 4);
        }
    }
}

static void qr_alignment(QrCode *qr, QrScratch *s, int32_t cx, int32_t cy) {
    for (int32_t dy = -2; dy <= 2; dy++) {
        for (int32_t dx = -2; dx <= 2; dx++) {
            qr_set(qr, s, cx + dx, cy + dy, qr_max(qr_abs(dx), qr_abs(dy)) != 1);
        }
    }
}

static uint32_t qr_bch(uint32_t data, uint32_t poly, uint32_t poly_degree) {
    uint32_t rem = data;
    for (uint32_t i = 0; i < poly_degree; i++) {
        rem = (rem << 1) ^ ((rem >> (poly_degree - 1u)) * poly);
    }
    return (data << poly_degree) | (rem & ((1u << poly_degree) - 1u));
}

static void qr_format_bits(QrCode *qr, QrScratch *s, uint32_t mask) {
    uint32_t bits = qr_bch(mask, 0x537u, 10) ^ 0x5412u;  // Level M = 00.
    int32_t size = (int32_t)qr->size;
    for (int32_t i = 0; i <= 5; i++) {
        qr_set(qr, s, 8, i, ((bits >> i) & 1u) != 0);
    }
    qr_set(qr, s, 8, 7, ((bits >> 6) & 1u) != 0);
    qr_set(qr, s, 8, 8, ((bits >> 7) & 1u) != 0);
    qr_set(qr, s, 7, 8, ((bits >> 8) & 1u) != 0);
    for (int32_t i = 9; i < 15; i++) {
        qr_set(qr, s, 14 - i, 8, ((bits >> i) & 1u) != 0);
    }
    for (int32_t i = 0; i < 8; i++) {
        qr_set(qr, s, size - 1 - i, 8, ((bits >> i) & 1u) != 0);
    }
    for (int32_t i = 8; i < 15; i++) {
        qr_set(qr, s, 8, size - 15 + i, ((bits >> i) & 1u) != 0);
    }
    qr_set(qr, s, 8, size - 8, true);  // The dark module.
}

static void qr_version_bits(QrCode *qr, QrScratch *s) {
    if (qr->version < 7u) {
        return;
    }
    uint32_t bits = qr_bch(qr->version, 0x1F25u, 12);
    for (int32_t i = 0; i < 18; i++) {
        bool is_dark = ((bits >> i) & 1u) != 0;
        int32_t a = (int32_t)qr->size - 11 + i % 3;
        int32_t b = i / 3;
        qr_set(qr, s, a, b, is_dark);
        qr_set(qr, s, b, a, is_dark);
    }
}

static void qr_function_patterns(QrCode *qr, QrScratch *s) {
    int32_t size = (int32_t)qr->size;
    for (int32_t i = 0; i < size; i++) {
        qr_set(qr, s, 6, i, i % 2 == 0);
        qr_set(qr, s, i, 6, i % 2 == 0);
    }
    qr_finder(qr, s, 3, 3);
    qr_finder(qr, s, size - 4, 3);
    qr_finder(qr, s, 3, size - 4);
    const QrVersionInfo *vi = &QR_VERSIONS[qr->version];
    int32_t centres[4] = {6, 0, 0, 0};
    uint32_t count = vi->align_count + 1u;
    for (uint32_t i = 0; i < vi->align_count; i++) {
        centres[i + 1u] = vi->align[i];
    }
    for (uint32_t i = 0; vi->align_count > 0 && i < count; i++) {
        for (uint32_t j = 0; j < count; j++) {
            bool is_corner = (i == 0 && j == 0) || (i == 0 && j == count - 1u) || (i == count - 1u && j == 0);
            if (!is_corner) {
                qr_alignment(qr, s, centres[i], centres[j]);
            }
        }
    }
    qr_format_bits(qr, s, 0);  // Reserves the area; rewritten with the real mask.
    qr_version_bits(qr, s);
}

// ===========================================================================
// Data placement and masking
// ===========================================================================

static void qr_place(QrCode *qr, const QrScratch *s, const uint8_t *codewords, uint32_t count) {
    uint32_t bit = 0;
    int32_t size = (int32_t)qr->size;
    for (int32_t right = size - 1; right >= 1; right -= 2) {
        if (right == 6) {
            right = 5;  // Skip the vertical timing column.
        }
        for (int32_t vert = 0; vert < size; vert++) {
            for (int32_t j = 0; j < 2; j++) {
                int32_t x = right - j;
                bool is_upward = ((right + 1) & 2) == 0;
                int32_t y = is_upward ? size - 1 - vert : vert;
                size_t at = (size_t)y * qr->size + (size_t)x;
                if (s->is_function[at] || bit >= count * 8u) {
                    continue;
                }
                unsigned int shift = 7u - (unsigned int)(bit & 7u);
                qr->modules[at] = (uint8_t)(((unsigned int)codewords[bit >> 3] >> shift) & 1u);
                bit++;
            }
        }
    }
}

static bool qr_mask_bit(uint32_t mask, int32_t x, int32_t y) {
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

static void qr_apply_mask(QrCode *qr, const QrScratch *s, uint32_t mask) {
    for (uint32_t y = 0; y < qr->size; y++) {
        for (uint32_t x = 0; x < qr->size; x++) {
            size_t at = (size_t)y * qr->size + x;
            if (!s->is_function[at] && qr_mask_bit(mask, (int32_t)x, (int32_t)y)) {
                qr->modules[at] ^= 1u;
            }
        }
    }
}

// Penalty rules N1 (runs), N2 (2x2 blocks), N3 (finder-like) and N4 (balance).
static uint32_t qr_line_penalty(const QrCode *qr, bool is_row, uint32_t line) {
    uint32_t penalty = 0;
    uint32_t run = 0;
    uint8_t last = 2;
    uint32_t window = 0;  // Last 11 modules as bits.
    for (uint32_t i = 0; i < qr->size; i++) {
        uint8_t m = is_row ? qr->modules[line * qr->size + i] : qr->modules[i * qr->size + line];
        run = (m == last) ? run + 1u : 1u;
        last = m;
        if (run == 5u) {
            penalty += 3u;
        } else if (run > 5u) {
            penalty += 1u;
        }
        window = ((window << 1) | m) & 0x7FFu;
        if (i >= 10u && (window == 0x5Du || window == 0x5D0u)) {  // 1011101 with 4 light on a side.
            penalty += 40u;
        }
    }
    return penalty;
}

static uint32_t qr_penalty(const QrCode *qr) {
    uint32_t penalty = 0;
    uint32_t dark = 0;
    for (uint32_t i = 0; i < qr->size; i++) {
        penalty += qr_line_penalty(qr, true, i) + qr_line_penalty(qr, false, i);
    }
    for (uint32_t y = 0; y < qr->size; y++) {
        for (uint32_t x = 0; x < qr->size; x++) {
            uint8_t m = qr->modules[y * qr->size + x];
            dark += m;
            if (x + 1u < qr->size && y + 1u < qr->size && m == qr->modules[y * qr->size + x + 1u] &&
                m == qr->modules[(y + 1u) * qr->size + x] && m == qr->modules[(y + 1u) * qr->size + x + 1u]) {
                penalty += 3u;
            }
        }
    }
    uint32_t total = qr->size * qr->size;
    uint32_t percent = dark * 100u / total;
    uint32_t deviation = (percent > 50u) ? percent - 50u : 50u - percent;
    return penalty + (deviation / 5u) * 10u;
}

ErrCode qr_encode_bytes(ByteSlice data, QrCode *out) {
    if (out == NULL || (data.len > 0 && data.ptr == NULL)) {
        return ERR_INVALID_ARG;
    }
    uint32_t version = 1;
    while (version <= QR_MAX_VERSION && data.len > qr_capacity_bytes(version)) {
        version++;
    }
    if (version > QR_MAX_VERSION) {
        return ERR_FRAME_TOO_LARGE;
    }
    QrScratch scratch = {0};
    memset(out, 0, sizeof(*out));
    out->version = version;
    out->size = 17u + 4u * version;
    qr_function_patterns(out, &scratch);
    uint8_t codewords[QR_MAX_CODEWORDS];
    uint32_t count = qr_codewords(data, version, codewords);
    qr_place(out, &scratch, codewords, count);
    uint32_t best_mask = 0;
    uint32_t best_penalty = UINT32_MAX;
    for (uint32_t mask = 0; mask < 8u; mask++) {
        qr_apply_mask(out, &scratch, mask);
        qr_format_bits(out, &scratch, mask);
        uint32_t penalty = qr_penalty(out);
        if (penalty < best_penalty) {
            best_penalty = penalty;
            best_mask = mask;
        }
        qr_apply_mask(out, &scratch, mask);  // XOR again: undo.
    }
    qr_apply_mask(out, &scratch, best_mask);
    qr_format_bits(out, &scratch, best_mask);
    out->mask = best_mask;
    return ERR_OK;
}

bool qr_is_dark(const QrCode *qr, uint32_t x, uint32_t y) {
    return qr != NULL && x < qr->size && y < qr->size && qr->modules[y * qr->size + x] != 0;
}
