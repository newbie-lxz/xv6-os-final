#include "kernel/types.h"
#include "kernel/audit.h"
#include "kernel/fcntl.h"
#include "kernel/syscall.h"
#include "user/user.h"

static void
check(int ok, const char *message)
{
  if(!ok){
    fprintf(2, "auditcheck: FAIL %s\n", message);
    exit(1);
  }
}

static void
denied_open(void)
{
  check(open("README", O_RDONLY) == -1, "masked open");
}

static void
flood(void)
{
  for(int i = 0; i < 2; i++){
    int pid = fork();
    check(pid >= 0, "fork audit writer");
    if(pid == 0){
      check(interpose(1UL << SYS_open, "-") == 0, "mask open");
      for(int j = 0; j < 64; j++)
        denied_open();
      exit(0);
    }
  }

  // A sequence read can race an overwrite after the summary is copied.
  for(int i = 0; i < AUDIT_CAPACITY; i++){
    struct audit_stats stats;
    struct audit_entry entry;
    check(auditstat(&stats) == 0 && stats.total == stats.kept + stats.overwritten &&
          stats.total == stats.sandbox_total + stats.exec_total + stats.file_total + stats.process_total &&
          stats.kept == stats.sandbox_kept + stats.exec_kept + stats.file_kept + stats.process_kept, "coherent summary");
    uint64 seq = stats.overwritten + 1;
    int status = auditread(seq, &entry);
    check(status == -1 || (status == 0 && entry.event.seq == seq), "racing sequence read");
  }
  for(int i = 0; i < 2; i++){
    int status;
    check(wait(&status) > 0 && status == 0, "wait for audit writer");
  }
}

int
main(int argc, char **argv)
{
  check(argc == 2, "test case required");
  char *test = argv[1];
  struct audit_entry entry;
  struct audit_stats stats;
  if(strcmp(test, "empty") == 0){
    check(auditstat(&stats) == 0 && stats.total == 0 && stats.kept == 0 &&
          stats.overwritten == 0, "empty summary");
    check(auditread(0, &entry) == -1 && auditread(1, &entry) == -1 &&
          auditread((uint64)-1, &entry) == -1, "empty and out-of-range reads");
  } else if(strcmp(test, "open") == 0){
    denied_open();
    printf("audit probe pid=%d\n", getpid());
  } else if(strcmp(test, "file") == 0){
    check(open("absent-f4", O_RDONLY) == -1, "missing file");
    check(open("README", O_RDONLY | O_TRUNC) == -1, "invalid flags");
    check(kill(-1) == -1, "invalid pid");
    check(open("README", O_RDONLY) == -1, "file permission");
    printf("audit probe pid=%d\n", getpid());
  } else if(strcmp(test, "exec") == 0){
    char *args[] = {"cat", 0};
    check(exec(args[0], args) == -1, "modified image must not execute");
    printf("audit probe pid=%d\n", getpid());
  } else if(strcmp(test, "unprivileged") == 0){
    check(auditread(1, &entry) == AUDIT_DENIED && auditstat(&stats) == AUDIT_DENIED,
          "query authorization");
  } else if(strcmp(test, "masked") == 0){
    check(auditread(1, &entry) == -1 && auditstat(&stats) == -1, "query interpose mask");
  } else if(strcmp(test, "pointers") == 0){
    check(auditread(1, &entry) == 0 && entry.event.seq == 1 &&
          entry.event.reserved == 0, "valid event");
    check(auditread(1, (struct audit_entry *)-1) == -1 &&
          auditstat((struct audit_stats *)-1) == -1, "invalid output pointers");
    check(auditread(0, &entry) == -1 && auditread(3, &entry) == -1, "invalid sequence numbers");
  } else if(strcmp(test, "flood") == 0){
    flood();
  } else if(strcmp(test, "wrapped") == 0){
    check(auditstat(&stats) == 0 && stats.total == 131 && stats.kept == AUDIT_CAPACITY &&
          stats.overwritten == 3 && stats.sandbox_total == 129 && stats.exec_total == 2 &&
          stats.sandbox_kept == 127 && stats.exec_kept == 1, "wrapped statistics");
    check(auditread(1, &entry) == -1 && auditread(3, &entry) == -1 &&
          auditread(132, &entry) == -1, "overwritten and future sequences");
    check(auditread(4, &entry) == 0 && entry.event.seq == 4, "oldest retained sequence");
    check(auditread(131, &entry) == 0 && entry.event.seq == 131 &&
          entry.event.reason == AUDIT_EXEC_INTEGRITY, "newest retained sequence");
  } else {
    check(0, "unknown test case");
  }
  printf("AUDIT CASE PASSED %s\n", test);
  exit(0);
}
