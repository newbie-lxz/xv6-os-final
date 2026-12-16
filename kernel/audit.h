#ifndef XV6_AUDIT_H
#define XV6_AUDIT_H

#define AUDIT_CAPACITY 128
#define AUDIT_DENIED (-2)
#define AUDIT_NAME_LEN 16
enum audit_reason {
  AUDIT_NONE, AUDIT_SANDBOX, AUDIT_EXEC_INTEGRITY, AUDIT_FILE_ACCESS, AUDIT_PROCESS_ACCESS,
  AUDIT_REASON_COUNT
};

// Audit query ABI. Events contain no user pointers, file contents or arguments.
struct audit_event {
  uint64 seq;
  uint tick;
  int cpu;
  int pid;
  uint32 uid;
  int syscall;
  int result;
  uint32 reason;
  char name[AUDIT_NAME_LEN];
  uint32 reserved;  // Explicit zero in place of RV64 trailing padding.
};

struct audit_entry {
  struct audit_event event;
  char syscall_name[AUDIT_NAME_LEN];
};

struct audit_stats {
  uint64 total;
  uint64 kept;
  uint64 overwritten;
  uint64 sandbox_total;
  uint64 exec_total;
  uint64 sandbox_kept;
  uint64 exec_kept;
  uint64 file_total;
  uint64 process_total;
  uint64 file_kept;
  uint64 process_kept;
};

void audit_init(void);
void audit_mark(enum audit_reason reason);
void audit_publish(int syscall, int result);
int audit_snapshot(uint64 seq, struct audit_event *out);
void audit_summary(void);

#endif
