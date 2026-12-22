#ifndef CLACK_SERVER_FEATURES_DOCS_DOCS_API_H
#define CLACK_SERVER_FEATURES_DOCS_DOCS_API_H

#include "hub/hub_ctx.h"

#define HUB_MAX_DOCS_PER_CHANNEL   64u
#define HUB_MAX_OPS_PER_DOC        20000u
#define HUB_DOC_SYNC_PAGE_OPS      128u
#define HUB_DOC_SYNC_PAGE_BYTES    (96u * 1024u)

ErrCode hub_handle_doc_op(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_doc_sync(Hub *hub, HubConn *conn, const Packet *packet);
ErrCode hub_handle_sidebar_sync(Hub *hub, HubConn *conn, const Packet *packet);
void hub_boot_sidebar(Hub *hub, HubConn *conn);
ErrCode hub_load_docs(Hub *hub);

#endif
