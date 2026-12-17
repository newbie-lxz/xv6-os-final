#include "types.h"
#include "riscv.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "stat.h"
#include "defs.h"
#include "integrity.h"
#include "manifest.h"

enum integrity_result
integrity_check_locked(struct inode *ip, const struct manifest_entry *expected)
{
  if(ip == 0 || !holdingsleep(&ip->lock) || !ip->valid)
    return INTEGRITY_INVALID_INODE;
  if(expected == 0)
    return INTEGRITY_NO_ENTRY;
  if(ip->type != T_FILE)
    return INTEGRITY_NOT_FILE;
  if(ip->size != expected->size)
    return INTEGRITY_SIZE_MISMATCH;

  struct sha256_ctx ctx;
  uint8 buf[512], digest[SHA256_DIGEST_SIZE];
  uint size = ip->size;

  sha256_init(&ctx);
  for(uint off = 0; off < size; ){
    // 先减后截断，保证 off + n 不超过锁保护下的文件长度。
    uint remaining = size - off;
    int n = remaining < sizeof(buf) ? remaining : sizeof(buf);
    if(readi(ip, 0, (uint64)buf, off, n) != n)
      return INTEGRITY_READ_FAILED;
    sha256_update(&ctx, buf, n);
    off += n;
  }
  sha256_final(&ctx, digest);
  if(memcmp(digest, expected->digest, sizeof(digest)) != 0)
    return INTEGRITY_DIGEST_MISMATCH;
  return INTEGRITY_OK;
}
