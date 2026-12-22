# `server/features/docs/` Notes

Shared documents.

## `docs_api.h`
- `#define HUB_MAX_DOCS_PER_CHANNEL   64u` — Part 16 (protocol v15). Documents per channel, ops per document (key shares count against their own pseudo-document 0) and ops per DOC_SYNC page. Directory entries are streamed like the bootstrap.
- `ErrCode hub_handle_doc_op(Hub *hub, HubConn *conn, const Packet *packet);` — --- Documents & sidebar (hub_docs.c, Part 16) ---
- `void hub_boot_sidebar(Hub *hub, HubConn *conn);` — Bootstrap: the user's own encrypted sidebar layout (with the bookmarks phase).
- `ErrCode hub_load_docs(Hub *hub);` — Startup: per-channel document counts and revisions.

## `hub_docs.c`
- **File overview:** Part 16 (protocol v15): the per-channel document log (canvases, lists, the bookmarks bar and their key shares) and the personal sidebar layout.
- **File overview:** Security model: Document ops are opaque E2EE ciphertext. The hub sees only who wrote to which document of which channel, and orders the ops: each channel has one log whose seq goes 1, 2, 3, ... without gaps, so a client that sees a gap knows to DOC_SYNC. Only members write or read a channel's log. A key share (KEYS, doc 0) must name a current member; every member sees which shares exist so any of them can fill a gap, but only the recipient can open one. An archived channel takes key shares only (people who still read it need keys); nothing new is written to its documents. Caps: HUB_MAX_DOCS_PER_CHANNEL documents, HUB_MAX_OPS_PER_DOC ops per document, and every op counts against the author's storage quota. The sidebar layout is an opaque blob sealed by the client for itself (like Part 14B bookmarks): last writer wins by version.
- `#define HUB_DOC_OP_OVERHEAD_BYTES 64u` — Bookkeeping bytes counted per stored op on top of its ciphertext.
- `static void hub_load_docs_row(uint64_t channel_id, uint32_t doc_count, uint64_t max_seq, void...` — Startup
- `static bool hub_doc_op_target_ok(Hub *hub, HubConn *conn, int32_t ch, const Packet *p) {` — DOC_OP
- `static bool hub_doc_op_target_ok(Hub *hub, HubConn *conn, int32_t ch, const Packet *p) {` — Whether the op may be stored; on false the reason was sent (or, for a key share to someone no longer a member, quietly dropped).
- `int32_t recipient = hub_find_user_by_id(hub, p->data.doc_op.recipient_id);` — The sender's member list may lag by one event (as Sender Keys).
- `if (p->data.doc_op.doc_kind == PROTO_DOC_BOOKMARKS && p->data.doc_op.doc_id != 1u) {` — One bookmarks bar per channel: always document 1.
- `static ErrCode hub_doc_op_fits(Hub *hub, HubConn *conn, int32_t ch, const Packet *p, bool *ou...` — Checks the document's kind and caps. *out_is_new: the first op creates it.
- `hub_send_error(conn, PROTO_ERR_FORBIDDEN, channel_id);` — A canvas never becomes a list.
- `return err;` — Storage failure: drop the connection, keep serving others.
- `Packet relay = hub_doc_op_packet(&op);` — Every member (the author included: the echo carries its nonce and the assigned seq). Others see the author's nonce too; it is not secret.
- `typedef struct {` — DOC_SYNC
- `p.data.doc_op.client_nonce = 0;` — Only a live echo carries it.
- `ErrCode err = sdb_visit_doc_ops_after(hub->db, channel_id, p->data.doc_sync.after_seq,` — One extra row tells us whether more remain after a full page.
- `static Packet hub_sidebar_packet(uint64_t version, int64_t updated_at_ms, ByteSlice blob) {` — SIDEBAR_SYNC
- `void hub_boot_sidebar(Hub *hub, HubConn *conn) {` — Small (at most 16 kB), so it rides in the bookmarks bootstrap step.
- `Packet reply = hub_sidebar_packet(stored_version, stored_at, bytes_make(hub->scratch_blob_buf...` — Stale: the newer layout goes back to the writer only.
- `hub_send_to_user(hub, conn->user_index, &relay);` — Every device of this account.
