#ifndef XV6_INTEGRITY_H
#define XV6_INTEGRITY_H

struct inode;
struct manifest_entry;

enum integrity_result {
  INTEGRITY_OK,
  INTEGRITY_NO_ENTRY,
  INTEGRITY_INVALID_INODE,
  INTEGRITY_NOT_FILE,
  INTEGRITY_SIZE_MISMATCH,
  INTEGRITY_READ_FAILED,
  INTEGRITY_DIGEST_MISMATCH,
  INTEGRITY_MISSING,
  INTEGRITY_CONFLICT,
  INTEGRITY_ACCESS_DENIED,
};

static inline const char *
integrity_status(int result)
{
  switch(result){
  case INTEGRITY_OK:              return "ok";
  case INTEGRITY_NO_ENTRY:        return "unlisted";
  case INTEGRITY_INVALID_INODE:   return "invalid-inode";
  case INTEGRITY_NOT_FILE:        return "not-regular-file";
  case INTEGRITY_SIZE_MISMATCH:   return "size-mismatch";
  case INTEGRITY_READ_FAILED:     return "read-failed";
  case INTEGRITY_DIGEST_MISMATCH: return "digest-mismatch";
  case INTEGRITY_MISSING:         return "missing-file";
  case INTEGRITY_CONFLICT:        return "conflicting-records";
  case INTEGRITY_ACCESS_DENIED:   return "permission-denied";
  default:                        return "error";
  }
}

// 调用者负责文件系统事务，并持有 inode 引用和睡眠锁。
// 函数可能睡眠，返回时不改变事务、锁或引用的归属。
// 空、未锁定或未加载的 inode 优先返回 INVALID_INODE。
// 对有效且已锁定的 inode，expected 为空时返回 NO_ENTRY。
enum integrity_result integrity_check_locked(struct inode *ip,
                                             const struct manifest_entry *expected);

#endif
