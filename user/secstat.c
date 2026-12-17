#include "kernel/types.h"
#include "kernel/audit.h"
#include "user/user.h"

int
main(void)
{
  struct audit_stats stats;
  int status = auditstat(&stats);
  if(status == AUDIT_DENIED){
    fprintf(2, "secstat: administrator required (UID 0)\n");
    exit(1);
  }
  if(status < 0){
    fprintf(2, "secstat: cannot query audit statistics\n");
    exit(1);
  }
  printf("audit totals: total=%lu kept=%lu overwritten=%lu\n",
         stats.total, stats.kept, stats.overwritten);
  printf("cumulative denials: sandbox=%lu exec-integrity=%lu\n",
         stats.sandbox_total, stats.exec_total);
  printf("retained denials: sandbox=%lu exec-integrity=%lu\n",
         stats.sandbox_kept, stats.exec_kept);
  printf("access totals: file=%lu process=%lu\n", stats.file_total, stats.process_total);
  printf("access retained: file=%lu process=%lu\n", stats.file_kept, stats.process_kept);
  exit(0);
}
