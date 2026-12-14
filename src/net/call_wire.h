#ifndef CLACK_NET_CALL_WIRE_H
#define CLACK_NET_CALL_WIRE_H

#include <stdint.h>

#include "net/protocol.h"

// UDP datagram framing for Part 6 voice & video calls.
//
// Two outer UDP message types travel between client and hub:
//   1. Relay envelope (magic 0xC8):
//        [u8 0xC8][u8 relay_token[16]][opaque encrypted MediaCrypto datagram...]
//      A 17-byte packet (no payload) registers/refreshes the sender's NAT
//      address with the hub relay. Any larger packet is forwarded verbatim
//      to the peer leg with the peer's relay_token swapped in. The hub NEVER
//      holds call keys and NEVER sees plaintext media.
//   2. STUN-lite reflexive address probe (magic 0xC9):
//        Client -> Hub: [u8 0xC9][u8 txn_id[12]]
//        Hub -> Client: [u8 0xCA][u8 txn_id[12]][u32 observed_ip_be][u16 observed_port_be]
//
// Direct P2P datagrams carry the MediaCrypto packet directly (magic 0xC6,
// defined in crypto/media_crypto.h), with no relay envelope.
//
// Inside the decrypted MediaCrypto payload:
//   Common header (5 bytes):
//     [u8 kind][u32 timestamp_ms (BE)]
//   Followed by kind-specific body:
//     CALL_MEDIA_AUDIO (1):
//       [u32 audio_seq (BE)][opus_bytes...]
//     CALL_MEDIA_VIDEO_FRAG (2):
//       [u32 frame_id][u16 frag_idx][u16 frag_count][u16 width][u16 height][u8 is_keyframe][bytes...]
//     CALL_MEDIA_PING (3):
//       [u64 sent_ms (BE)][u16 rx_loss_permille][u16 rx_jitter_ms]
//     CALL_MEDIA_PONG (4):
//       [u64 echo_ms (BE)][u16 rx_loss_permille][u16 rx_jitter_ms]
//     CALL_MEDIA_KEYFRAME_REQ (5):
//       (no extra body)

#define CALL_UDP_RELAY_MAGIC      0xC8u
#define CALL_UDP_RELAY_HDR_BYTES  (1u + PROTO_RELAY_TOKEN_BYTES)
#define CALL_UDP_STUN_REQ_MAGIC   0xC9u
#define CALL_UDP_STUN_RESP_MAGIC  0xCAu
#define CALL_UDP_STUN_TXN_BYTES   12u
#define CALL_UDP_STUN_REQ_BYTES   (1u + CALL_UDP_STUN_TXN_BYTES)
#define CALL_UDP_STUN_RESP_BYTES  (1u + CALL_UDP_STUN_TXN_BYTES + 4u + 2u)

#define CALL_UDP_MAX_DATAGRAM     1450u

// Inner (encrypted) media payload kinds.
typedef enum {
    CALL_MEDIA_AUDIO        = 1,
    CALL_MEDIA_VIDEO_FRAG   = 2,
    CALL_MEDIA_PING         = 3,
    CALL_MEDIA_PONG         = 4,
    CALL_MEDIA_KEYFRAME_REQ = 5,
    CALL_MEDIA_ANNOTATE     = 6,  // Part 19: ephemeral screen-share annotation vector.
} CallMediaKind;

// Part 19 alias matching roadmap terminology.
#define CALL_WIRE_ANNOTATE CALL_MEDIA_ANNOTATE

#define CALL_MEDIA_HDR_BYTES       5u   // kind(1) + timestamp_ms(4)
#define CALL_MEDIA_AUDIO_HDR_BYTES (CALL_MEDIA_HDR_BYTES + 4u)  // + audio_seq(4)
#define CALL_MEDIA_VIDEO_HDR_BYTES (CALL_MEDIA_HDR_BYTES + 13u) // + frame_id(4)+idx(2)+cnt(2)+w(2)+h(2)+kf(1)
#define CALL_MEDIA_PING_BYTES      (CALL_MEDIA_HDR_BYTES + 12u) // + sent_ms(8)+loss(2)+jitter(2)
#define CALL_VIDEO_FRAG_MAX_BYTES  1100u
#define CALL_VIDEO_MAX_FRAGS       64u  // Max ~70 KB per video frame.

#endif
