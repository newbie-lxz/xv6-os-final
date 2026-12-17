#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "boot_integrity.h"
#include "integrity.h"
#include "manifest.h"

static const char *
entry_failure(const struct manifest_entry *entry)
{
  begin_op();
  // namei 只读路径字符串，其接口参数没有 const。
  struct inode *ip = namei((char *)entry->path);
  if(ip == 0){
    end_op();
    return "missing-file";
  }

  ilock(ip);
  enum integrity_result result = integrity_check_locked(ip, entry);
  iunlockput(ip);
  end_op();

  return result == INTEGRITY_OK ? 0 : integrity_status(result);
}

int
boot_integrity_check(void)
{
  static const char *const required[] = { "/init", "/sh" };

  // 先验证必需项的清单配置，再读取任何文件。
  for(uint i = 0; i < NELEM(required); i++){
    const struct manifest_entry *entry = manifest_find(required[i]);
    if(entry == 0 || !entry->boot){
      printf("boot integrity: %s failed (%s)\n", required[i],
             entry == 0 ? "config-missing-record" : "config-not-boot");
      return -1;
    }
  }

  uint passed = 0;
  for(uint i = 0; i < manifest_count(); i++){
    const struct manifest_entry *entry = manifest_at(i);
    if(!entry->boot)
      continue;
    const char *reason = entry_failure(entry);
    // 此时 inode 引用、锁和文件系统事务均已释放。
    if(reason){
      printf("boot integrity: %s failed (%s)\n", entry->path, reason);
      return -1;
    }
    printf("boot integrity: %s ok\n", entry->path);
    passed++;
  }
  printf("boot integrity: passed %u\n", passed);
  return 0;
}
