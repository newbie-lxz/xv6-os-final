#ifndef XV6_MANIFEST_H
#define XV6_MANIFEST_H

#include "sha256.h"

struct manifest_entry {
  const char *path;
  uint64 size;
  uint8 digest[SHA256_DIGEST_SIZE];
  int boot;   // 1 表示启动及加载时检查，0 表示仅加载时检查。
};

// 返回的记录由内核持有，调用者只能读取。
uint manifest_count(void);
const struct manifest_entry *manifest_at(uint index);
// path 须是规范化的绝对路径。查表不解析路径，也不验证文件身份。
const struct manifest_entry *manifest_find(const char *path);

#endif
