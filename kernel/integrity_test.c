#include "types.h"
#include "riscv.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "defs.h"
#include "integrity.h"
#include "manifest.h"

static enum integrity_result
check_lock(struct inode *ip, const struct manifest_entry *entry)
{
  enum integrity_result result = integrity_check_locked(ip, entry);
  if(!holdingsleep(&ip->lock))
    panic("integrity self test lost inode lock");
  return result;
}

static void
check_entry(const struct manifest_entry *entry)
{
  begin_op();
  struct inode *ip = namei((char *)entry->path);
  if(ip == 0){
    end_op();
    printf("integrity: %s missing\n", entry->path);
    return;
  }
  ilock(ip);

  enum integrity_result result = check_lock(ip, entry);
  if(check_lock(ip, entry) != result)
    panic("integrity self test changed result on repeated read");
  uint size = ip->size;
  struct manifest_entry altered = *entry;
  altered.size ^= 1;
  if(check_lock(ip, &altered) != INTEGRITY_SIZE_MISMATCH)
    panic("integrity self test expected size mismatch");
  if(result == INTEGRITY_OK){
    altered = *entry;
    altered.digest[SHA256_DIGEST_SIZE - 1] ^= 1;
    if(check_lock(ip, &altered) != INTEGRITY_DIGEST_MISMATCH)
      panic("integrity self test expected last-byte digest mismatch");
  }
  if(check_lock(ip, 0) != INTEGRITY_NO_ENTRY)
    panic("integrity self test expected no manifest entry");

  iunlockput(ip);
  end_op();
  if(result == INTEGRITY_OK)
    printf("integrity: %s size=%u result=ok\n", entry->path, size);
  else if(result == INTEGRITY_DIGEST_MISMATCH)
    printf("integrity: %s size=%u result=digest-mismatch\n", entry->path, size);
  else
    printf("integrity: %s size=%u result=unexpected(%d)\n", entry->path, size, result);
}

void
integrity_selftest(void)
{
  printf("Inode Integrity Self Test\n");
  for(uint i = 0; i < manifest_count(); i++)
    check_entry(manifest_at(i));
  printf("[PASS] Locks and repeated checks\n");
  printf("[PASS] Size, last digest byte and missing record\n");

  const struct manifest_entry *entry = manifest_at(0);
  if(integrity_check_locked(0, entry) != INTEGRITY_INVALID_INODE)
    panic("integrity self test expected invalid inode");

  begin_op();
  struct inode *ip = namei("/no-integrity");
  if(ip != 0)
    iput(ip);
  end_op();
  if(ip != 0)
    panic("integrity self test expected missing path");

  begin_op();
  ip = namei("/");
  if(ip == 0){
    end_op();
    panic("integrity self test could not open root directory");
  }
  if(integrity_check_locked(ip, entry) != INTEGRITY_INVALID_INODE)
    panic("integrity self test accepted unlocked inode");
  ilock(ip);
  enum integrity_result result = check_lock(ip, entry);
  iunlockput(ip);
  end_op();
  if(result != INTEGRITY_NOT_FILE)
    panic("integrity self test expected a non-regular file");
  printf("[PASS] Invalid inode, directory and missing path\n");
}
