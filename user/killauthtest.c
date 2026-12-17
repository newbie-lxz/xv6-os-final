#include "kernel/types.h"
#include "user/user.h"
#if SECURITY
#include "kernel/identity.h"
#include "kernel/sandbox.h"
#endif

static void
check(int ok, const char *message)
{
  if(!ok){
    fprintf(2, "killauthtest: FAIL %s\n", message);
    exit(1);
  }
}

#if SECURITY

// One kill-authorization scenario. The victim drops to vuid/vgid, signals
// readiness over a pipe, then blocks until killed or released. The attacker
// drops to auid/agid, waits for readiness, and attempts kill(victim). The
// coordinator checks that kill() returned `expect` and that the victim is
// dead (expect == 0) or still alive (expect == -1, released via the pipe and
// exiting 42).
static void
run_scenario(int vuid, int vgid, int auid, int agid, int expect)
{
  int ready[2], release[2];
  check(pipe(ready) == 0, "scenario ready pipe");
  check(pipe(release) == 0, "scenario release pipe");

  int vpid = fork();
  check(vpid >= 0, "scenario victim fork");
  if(vpid == 0){
    close(ready[0]);
    close(release[1]);
    if(vuid != 0)
      check(dropidentity(vuid, vgid) == 0, "scenario victim dropidentity");
    char c = 'R';
    check(write(ready[1], &c, 1) == 1, "scenario victim ready");
    close(ready[1]);
    if(read(release[0], &c, 1) == 1)
      exit(42);   // released while still alive
    exit(0);      // killed
  }

  int apid = fork();
  check(apid >= 0, "scenario attacker fork");
  if(apid == 0){
    close(ready[1]);
    close(release[0]);
    close(release[1]);
    if(auid != 0)
      check(dropidentity(auid, agid) == 0, "scenario attacker dropidentity");
    char c;
    check(read(ready[0], &c, 1) == 1, "scenario attacker wait ready");
    int r = kill(vpid);
    exit(r == expect ? 0 : 1);
  }

  close(ready[0]);
  close(ready[1]);
  close(release[0]);

  // wait() may reap either child first after a successful kill.
  int first_status, second_status;
  int first = wait(&first_status);
  if(expect == 0){
    check(first == vpid || first == apid, "scenario first wait");
    // If kill unexpectedly failed, release the blocked child before waiting.
    close(release[1]);
    int second = wait(&second_status);
    if(first == vpid)
      check(first_status == -1 && second == apid && second_status == 0,
            "scenario victim exited first");
    else
      check(first_status == 0 && second == vpid && second_status == -1,
            "scenario caller exited first");
  } else {
    check(first == apid && first_status == 0, "scenario attacker result");
    char c = 'X';
    check(write(release[1], &c, 1) == 1, "scenario release victim");
    close(release[1]);
    check(wait(&second_status) == vpid && second_status == 42,
          "scenario victim survived denial");
  }
  printf("caller uid=%d target uid=%d kill=%d target exit=%d\n",
         auid, vuid, expect, expect == 0 ? -1 : 42);
}

// A process killing itself is a same-UID operation and must not deadlock on
// re-acquiring its own lock.
static void
selfkill_test(void)
{
  int pid = fork();
  check(pid >= 0, "selfkill fork");
  if(pid == 0){
    check(dropidentity(1001, 100) == 0, "selfkill dropidentity");
    if(kill(getpid()) != 0)
      exit(1);   // authorization wrongly denied a same-UID (self) kill
    exit(0);     // unreachable: usertrap exits -1 after the killed flag is set
  }
  int status;
  check(wait(&status) == pid && status == -1, "selfkill allowed");
}

// The restricted policy must deny kill even when the UID rules would permit
// it (here an otherwise-privileged UID-0 attacker), and the target survives.
static void
restricted_scenario(void)
{
  int ready[2], release[2];
  check(pipe(ready) == 0, "restricted ready pipe");
  check(pipe(release) == 0, "restricted release pipe");

  int vpid = fork();
  check(vpid >= 0, "restricted victim fork");
  if(vpid == 0){
    close(ready[0]);
    close(release[1]);
    char c = 'R';
    check(write(ready[1], &c, 1) == 1, "restricted victim ready");
    close(ready[1]);
    if(read(release[0], &c, 1) == 1)
      exit(42);
    exit(0);
  }

  int apid = fork();
  check(apid >= 0, "restricted attacker fork");
  if(apid == 0){
    close(ready[1]);
    close(release[0]);
    close(release[1]);
    check(setsandbox(SANDBOX_RESTRICTED) == 0, "restricted install");
    char c;
    check(read(ready[0], &c, 1) == 1, "restricted attacker wait ready");
    int r = kill(vpid);
    exit(r == -1 ? 0 : 1);
  }

  close(ready[0]);
  close(ready[1]);
  close(release[0]);

  int ast, vst;
  check(wait(&ast) == apid && ast == 0, "restricted kill denied");
  char c = 'X';
  check(write(release[1], &c, 1) == 1, "restricted release victim");
  close(release[1]);
  check(wait(&vst) == vpid && vst == 42, "restricted victim survived");
}

static void
auth_matrix(void)
{
  struct identity id;
  check(getidentity(&id) == 0 && id.uid == 0, "root");

  // Invalid PIDs never match a live process and must not crash or authorize.
  check(kill(-1) == -1 && kill(0) == -1 && kill(999999) == -1, "invalid pid");

  run_scenario(1001, 100, 0, 0, 0);        // admin -> ordinary: allowed
  run_scenario(0, 0, 0, 0, 0);             // admin -> admin: allowed
  run_scenario(1001, 100, 1001, 200, 0);   // same UID: allowed
  run_scenario(1002, 100, 1001, 100, -1);  // different UID: denied
  run_scenario(0, 0, 1001, 100, -1);       // ordinary -> admin: denied

  selfkill_test();
  restricted_scenario();
  printf("PASS invalid PID, self kill, restricted denial and survival\n");
}

#else

static void
basic_kill(void)
{
  // Legacy xv6 does not exclude PID 0 (unused slots). Leave it untouched.
  check(kill(-1) == -1 && kill(999999) == -1, "invalid pid");

  int pid = fork();
  check(pid >= 0, "basic kill fork");
  if(pid == 0){
    for(;;) pause(1000000);   // block until killed
  }
  check(kill(pid) == 0, "basic kill allowed");
  int status;
  check(wait(&status) == pid && status == -1, "basic kill victim died");
}

#endif

int
main(void)
{
#if SECURITY
  auth_matrix();
  printf("ALL KILL AUTH TESTS PASSED\n");
#else
  basic_kill();
  printf("ALL KILL COMPAT TESTS PASSED\n");
#endif
  exit(0);
}
