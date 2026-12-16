#include "kernel/param.h"
#include "kernel/fcntl.h"
#include "kernel/types.h"
#include "kernel/riscv.h"
#include "user/user.h"
#include "kernel/vm.h"


void print_pgtbl();
void print_kpgtbl();
void ugetpid_test();
void test_access(void);

int
main(int argc, char *argv[])
{
  print_pgtbl();
  ugetpid_test();
  print_kpgtbl();
  test_access();
  printf("pgtbltest: all tests succeeded\n");
  exit(0);
}

char *testname = "???";

void
err(char *why)
{
  printf("pgtbltest: %s failed: %s, pid=%d\n", testname, why, getpid());
  exit(1);
}

void
print_pte(uint64 va)
{
    pte_t pte = (pte_t) pgpte((void *) va);
    printf("va 0x%lx pte 0x%lx pa 0x%lx perm 0x%lx\n", va, pte, PTE2PA(pte), PTE_FLAGS(pte));
}

void
print_pgtbl()
{
  printf("print_pgtbl starting\n");
  for (uint64 i = 0; i < 10; i++) {
    print_pte(i * PGSIZE);
  }
  uint64 top = MAXVA/PGSIZE;
  for (uint64 i = top-10; i < top; i++) {
    print_pte(i * PGSIZE);
  }
  printf("print_pgtbl: OK\n");
}

void
ugetpid_test()
{
  int i;

  printf("ugetpid_test starting\n");
  testname = "ugetpid_test";

  if(getpid() != ugetpid())
    err("mismatched PID #1");

  for (i = 0; i < 64; i++) {
    int ret = fork();
    if(ret < 0)
      err("fork");
    if(ret != 0){
      int status;
      if(wait(&status) != ret || status != 0)
        exit(1);
      continue;
    }
    if (getpid() != ugetpid())
      err("mismatched PID #2");
    exit(0);
  }
  printf("ugetpid_test: OK\n");
}

void
print_kpgtbl()
{
  printf("print_kpgtbl starting\n");
  if(kpgtbl(KPT_USER) < 0)
    err("user page table");
#if KERNEL_SUPERPAGES
  // Avoid dumping tens of thousands of 4 KiB mappings in small-page mode.
  if(vmprint() < 0)
    err("kernel page table");
#endif
  int large = kpgtbl(KPT_COUNT);
  printf("kernel 2 MiB mappings: %d\n", large);
#if KERNEL_SUPERPAGES
  if(large <= 0)
    err("missing kernel superpages");
#else
  if(large != 0)
    err("kernel superpages are disabled");
#endif
  printf("print_kpgtbl: OK\n");
}

void
test_access(void)
{
  testname = "pgaccess";
  char *heap = sbrk(11 * PGSIZE);
  if(heap == SBRK_ERROR)
    err("sbrk");
  volatile char *pages = (void*)PGROUNDUP((uint64)heap);
  // The third byte is a sentinel. Ten pages require exactly two bytes.
  unsigned char mask[3] = {0xff, 0xff, 0xa5};
  if(pgaccess((void*)pages, 10, mask) || mask[0] || mask[1] || mask[2] != 0xa5)
    err("initial access bits");
  pages[0] = 10;
  pages[3 * PGSIZE] = 20;
  pages[8 * PGSIZE] = 30;
  if(pgaccess((void*)pages, 10, mask) || mask[0] != 9 || mask[1] != 1 || mask[2] != 0xa5)
    err("access bits");
  if(pgaccess((void*)pages, 10, mask) || mask[0] || mask[1] || mask[2] != 0xa5)
    err("clear access bits");
  if(pgaccess((void*)MAXVA, 1, mask) != -1 || pgaccess((void*)pages, 0, mask) != -1)
    err("invalid range");
  if(sbrk(-11 * PGSIZE) == SBRK_ERROR)
    err("shrink");
  printf("pgaccess_test: OK\n");
}
