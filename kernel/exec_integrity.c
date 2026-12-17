#include "types.h"
#include "param.h"
#include "riscv.h"
#include "defs.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "access.h"
#include "stat.h"
#include "manifest.h"
#include "exec_integrity.h"

// Read directory entries in batches, independent of the number of
// protected programs. The caller holds the root directory lock.
static enum integrity_result
classify(struct inode *root, struct inode *ip, const struct manifest_entry **entry)
{
  struct dirent batch[8];
  if(ip->dev != root->dev)
    return INTEGRITY_NO_ENTRY;
  for(uint off = 0; off < root->size; ){
    uint n = root->size - off;
    if(n > sizeof(batch))
      n = sizeof(batch);
    if(n % sizeof(batch[0]) || readi(root, 0, (uint64)batch, off, n) != n)
      return INTEGRITY_READ_FAILED;
    for(uint j = 0; j < n / sizeof(batch[0]); j++){
      if(batch[j].inum != ip->inum)
        continue;
      for(uint i = 0; i < manifest_count(); i++){
        const struct manifest_entry *candidate = manifest_at(i);
        if(namecmp(batch[j].name, candidate->path + 1) == 0){
          if(*entry && *entry != candidate)
            return INTEGRITY_CONFLICT;
          *entry = candidate;
        }
      }
    }
    off += n;
  }
  return *entry ? INTEGRITY_OK : INTEGRITY_NO_ENTRY;
}

// All manifest keys are root directory entries. Compare inode identities
// under one root lock, not user-supplied path strings. Never hold a nested
// directory lock while taking the root lock, or the root lock during hashing.
struct inode *
exec_lookup_locked(char *path, int execute, enum integrity_result *result)
{
  char name[DIRSIZ];
  // A path consisting only of slashes names the root directory.
  char *component = path;
  while(*component == '/')
    component++;
  if(!*component && component != path){
    struct inode *root = namei("/");
    ilock(root);
    *result = INTEGRITY_NOT_FILE;
    return root;
  }
  struct inode *dp = nameiparent(path, name);
  if(dp == 0)
    return 0;
  ilock(dp);
  if(!inode_access(dp, ACC_X)){
    iunlockput(dp);
    *result = INTEGRITY_ACCESS_DENIED;
    return 0;
  }
  struct inode *ip = dirlookup(dp, name, 0);
  if(ip == 0){
    iunlockput(dp);
    return 0;
  }

  // For a final component in /, keep its directory lock from lookup
  // through classification. For other directories, ip pins the target.
  if(dp->dev != ROOTDEV || dp->inum != ROOTINO){
    iunlockput(dp);
    dp = namei("/");
    ilock(dp);
  }
  const struct manifest_entry *entry = 0;
  *result = classify(dp, ip, &entry);
  iunlockput(dp);

  ilock(ip);
  if(ip->type == T_FILE && !inode_access(ip, execute ? ACC_X : ACC_R))
    *result = INTEGRITY_ACCESS_DENIED;
  else if(*result == INTEGRITY_OK)
    *result = integrity_check_locked(ip, entry);
  else if(*result == INTEGRITY_NO_ENTRY && ip->type != T_FILE)
    *result = INTEGRITY_NOT_FILE;
  return ip;
}

uint64
sys_verify(void)
{
  char path[MAXPATH];
  if(argstr(0, path, sizeof(path)) < 0)
    return -1;
  enum integrity_result result = INTEGRITY_MISSING;
  begin_op();
  struct inode *ip = exec_lookup_locked(path, 0, &result);
  if(ip)
    iunlockput(ip);
  end_op();
  return result;
}
