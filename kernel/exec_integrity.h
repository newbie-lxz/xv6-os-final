#ifndef XV6_EXEC_INTEGRITY_H
#define XV6_EXEC_INTEGRITY_H

#include "integrity.h"

// Inside a transaction. On success the caller owns the locked inode even
// when verification failed. Only INTEGRITY_NO_ENTRY permits an unlisted ELF.
struct inode *exec_lookup_locked(char *path, int execute, enum integrity_result *result);

#endif
