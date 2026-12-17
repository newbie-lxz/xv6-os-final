#include "kernel/types.h"
#include "kernel/audit.h"
#include "user/user.h"

static const char *
reason_name(uint32 reason)
{
  switch(reason){
  case AUDIT_SANDBOX: return "sandbox";
  case AUDIT_EXEC_INTEGRITY: return "exec-integrity";
  case AUDIT_FILE_ACCESS: return "file-access";
  case AUDIT_PROCESS_ACCESS: return "process-access";
  default: return "unknown";
  }
}

int
main(void)
{
  struct audit_stats stats;
  int status = auditstat(&stats);
  if(status == AUDIT_DENIED){
    fprintf(2, "auditlog: administrator required (UID 0)\n");
    exit(1);
  }
  if(status < 0){
    fprintf(2, "auditlog: cannot query audit window\n");
    exit(1);
  }
  if(stats.kept == 0){
    printf("auditlog: no events\n");
    exit(0);
  }

  for(uint64 i = 0; i < stats.kept; i++){
    uint64 seq = stats.overwritten + 1 + i;
    struct audit_entry entry;
    if(auditread(seq, &entry) != 0){
      fprintf(2, "auditlog: sequence %lu unavailable\n", seq);
      exit(1);
    }
    struct audit_event *event = &entry.event;
    for(char *c = event->name; *c; c++){
      if(*c < ' ' || *c > '~')
        *c = '?';
    }
    printf("seq=%lu tick=%u pid=%d uid=%u name=%s syscall=%s(%d) reason=%s\n",
           event->seq, event->tick, event->pid, event->uid, event->name,
           entry.syscall_name, event->syscall,
           reason_name(event->reason));
  }
  exit(0);
}
