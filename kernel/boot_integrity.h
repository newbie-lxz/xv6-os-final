#ifndef XV6_BOOT_INTEGRITY_H
#define XV6_BOOT_INTEGRITY_H

// 文件系统初始化后调用。成功返回 0，失败清理后打印原因并返回 -1。
int boot_integrity_check(void);

#endif
