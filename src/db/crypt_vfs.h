#ifndef CLACK_DB_CRYPT_VFS_H
#define CLACK_DB_CRYPT_VFS_H

#include "core/err.h"
#include "db/db.h"

// An SQLite VFS shim that encrypts every page the client writes to disk
// (Part 10). Internal to db/: only db.c uses it. Design and threat model:
// documentation/sender_keys.md ("Local storage at rest").
//
// What reaches the disk:
//   main database  every 4096-byte page sealed by DbCipher (reserve tail
//                  holds nonce + tag); AAD = 'D' || byte offset.
//   -wal           32-byte WAL header and 24-byte frame headers stay plain
//                  (salts, page numbers, checksums: SQLite needs them for
//                  crash recovery); every frame's page sealed, AAD = 'W' || offset.
//   -journal       journal headers and page numbers stay plain; page images
//                  sealed, AAD = 'J' || offset.
//   temp files     never touch the disk: served from heap memory.
//
// The page size is fixed at DB_CIPHER_PAGE_BYTES and the database must
// reserve DB_CIPHER_RESERVE_BYTES per page (db.c configures both before the
// first write; page 1 is re-checked on every read).

typedef struct CryptVfs CryptVfs;

// Registers a new VFS with a unique name. `cipher` is copied; cipher->ctx
// must outlive the returned VFS.
ErrCode crypt_vfs_create(const DbCipher *cipher, CryptVfs **out_vfs);
// The name to pass to sqlite3_open_v2 or a `file:...?vfs=` URI.
const char *crypt_vfs_name(const CryptVfs *vfs);
// Unregisters and frees. Every connection using it must be closed first.
void crypt_vfs_destroy(CryptVfs **vfs);

#endif
