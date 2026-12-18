#ifndef CLACK_DB_CRYPT_VFS_H
#define CLACK_DB_CRYPT_VFS_H

#include "core/err.h"
#include "db/db.h"

typedef struct CryptVfs CryptVfs;

ErrCode crypt_vfs_create(const DbCipher *cipher, CryptVfs **out_vfs);
const char *crypt_vfs_name(const CryptVfs *vfs);
void crypt_vfs_destroy(CryptVfs **vfs);

#endif
