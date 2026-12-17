#include "param.h"
#include "types.h"
#include "memlayout.h"
#include "elf.h"
#include "riscv.h"
#include "defs.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"

/*
 * the kernel's page table.
 */
pagetable_t kernel_pagetable;

extern char etext[];  // kernel.ld sets this to end of kernel code.

extern char trampoline[]; // trampoline.S

// Make a direct-map page table for the kernel.
pagetable_t
kvmmake(void)
{
  pagetable_t kpgtbl;

  kpgtbl = (pagetable_t) kalloc();
  memset(kpgtbl, 0, PGSIZE);

  // uart registers
  kvmmap(kpgtbl, UART0, UART0, PGSIZE, PTE_R | PTE_W);

  // virtio mmio disk interface
  kvmmap(kpgtbl, VIRTIO0, VIRTIO0, PGSIZE, PTE_R | PTE_W);

#ifdef LAB_NET
  kvmmap(kpgtbl, TULIP_ECAM, TULIP_ECAM, PGSIZE, PTE_R | PTE_W);
  kvmmap(kpgtbl, TULIP_MMIO, TULIP_MMIO, PGSIZE, PTE_R | PTE_W);
#endif

  // PLIC
  kvmmap(kpgtbl, PLIC, PLIC, 0x4000000, PTE_R | PTE_W);

  // map kernel text executable and read-only.
  kvmmap(kpgtbl, KERNBASE, KERNBASE, (uint64)etext-KERNBASE, PTE_R | PTE_X);

  // map kernel data and the physical RAM we'll make use of.
  kvmmap(kpgtbl, (uint64)etext, (uint64)etext, PHYSTOP-(uint64)etext, PTE_R | PTE_W);

  // map the trampoline for trap entry/exit to
  // the highest virtual address in the kernel.
  kvmmap(kpgtbl, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X);

  // allocate and map a kernel stack for each process.
  proc_mapstacks(kpgtbl);
  
  return kpgtbl;
}

// add a mapping to the kernel page table.
// only used when booting.
// does not flush TLB or enable paging.
void
kvmmap(pagetable_t kpgtbl, uint64 va, uint64 pa, uint64 sz, int perm)
{
  while(sz){
#if KERNEL_SUPERPAGES
    if(sz >= SUPERPGSIZE && (va | pa) % SUPERPGSIZE == 0){
      pte_t *root = &kpgtbl[PX(2, va)];
      if(!(*root & PTE_V)){
        pagetable_t next = uvmcreate();
        if(!next)
          panic("kvmmap: superpage");
        *root = PA2PTE(next) | PTE_V;
      }
      pagetable_t next = (pagetable_t)PTE2PA(*root);
      pte_t *leaf = &next[PX(1, va)];
      if(*leaf & PTE_V)
        panic("kvmmap: superpage remap");
      *leaf = PA2PTE(pa) | perm | PTE_V;
      va += SUPERPGSIZE;
      pa += SUPERPGSIZE;
      sz -= SUPERPGSIZE;
      continue;
    }
#endif
    uint64 part = SUPERPGSIZE - va % SUPERPGSIZE;
    if(part > sz)
      part = sz;
    if(mappages(kpgtbl, va, part, pa, perm) != 0)
      panic("kvmmap");
    va += part;
    pa += part;
    sz -= part;
  }
}

// Initialize the kernel_pagetable, shared by all CPUs.
void
kvminit(void)
{
  kernel_pagetable = kvmmake();
}

// Switch the current CPU's h/w page table register to
// the kernel's page table, and enable paging.
void
kvminithart()
{
  // wait for any previous writes to the page table memory to finish.
  sfence_vma();

  w_satp(MAKE_SATP(kernel_pagetable));

  // flush stale entries from the TLB.
  sfence_vma();
}

// Return the address of the PTE in page table pagetable
// that corresponds to virtual address va.  If alloc!=0,
// create any required page-table pages.
//
// The risc-v Sv39 scheme has three levels of page-table
// pages. A page-table page contains 512 64-bit PTEs.
// A 64-bit virtual address is split into five fields:
//   39..63 -- must be zero.
//   30..38 -- 9 bits of level-2 index.
//   21..29 -- 9 bits of level-1 index.
//   12..20 -- 9 bits of level-0 index.
//    0..11 -- 12 bits of byte offset within the page.
pte_t *
walk(pagetable_t pagetable, uint64 va, int alloc)
{
  if(va >= MAXVA)
    panic("walk");

  for(int level = 2; level > 0; level--) {
    pte_t *pte = &pagetable[PX(level, va)];
    if(*pte & PTE_V) {
      if((*pte & (PTE_R | PTE_W | PTE_X)))
        return alloc ? 0 : pte;
      pagetable = (pagetable_t)PTE2PA(*pte);
    } else {
      if(!alloc || (pagetable = (pde_t*)kalloc()) == 0)
        return 0;
      memset(pagetable, 0, PGSIZE);
      *pte = PA2PTE(pagetable) | PTE_V;
    }
  }
  return &pagetable[PX(0, va)];
}

// Look up a virtual address, return the physical address,
// or 0 if not mapped.
// Can only be used to look up user pages.
uint64
walkaddr(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  uint64 pa;

  if(va >= MAXVA)
    return 0;

  pte = walk(pagetable, va, 0);
  if(pte == 0)
    return 0;
  if((*pte & PTE_V) == 0)
    return 0;
  if((*pte & PTE_U) == 0)
    return 0;
  pa = PTE2PA(*pte);
  return pa;
}

// Create PTEs for virtual addresses starting at va that refer to
// physical addresses starting at pa.
// va and size MUST be page-aligned.
// Returns 0 on success, -1 if walk() couldn't
// allocate a needed page-table page.
int
mappages(pagetable_t pagetable, uint64 va, uint64 size, uint64 pa, int perm)
{
  uint64 a, last;
  pte_t *pte;

  if((va % PGSIZE) != 0)
    panic("mappages: va not aligned");

  if((size % PGSIZE) != 0)
    panic("mappages: size not aligned");

  if(size == 0)
    panic("mappages: size");
  
  a = va;
  last = va + size - PGSIZE;
  for(;;){
    if((pte = walk(pagetable, a, 1)) == 0)
      return -1;
    if(*pte & PTE_V)
      panic("mappages: remap");
    *pte = PA2PTE(pa) | perm | PTE_V;
    if(a == last)
      break;
    a += PGSIZE;
    pa += PGSIZE;
  }
  return 0;
}

// create an empty user page table.
// returns 0 if out of memory.
pagetable_t
uvmcreate()
{
  pagetable_t pagetable;
  pagetable = (pagetable_t) kalloc();
  if(pagetable == 0)
    return 0;
  memset(pagetable, 0, PGSIZE);
  return pagetable;
}

// Remove npages of mappings starting from va. va must be
// page-aligned. It's OK if the mappings don't exist.
// Optionally free the physical memory.
void
uvmunmap(pagetable_t pagetable, uint64 va, uint64 npages, int do_free)
{
  uint64 a;
  pte_t *pte;

  if((va % PGSIZE) != 0)
    panic("uvmunmap: not aligned");

  for(a = va; a < va + npages*PGSIZE; a += PGSIZE){
    if((pte = walk(pagetable, a, 0)) == 0) // leaf page table entry allocated?
      continue;   
    if((*pte & PTE_V) == 0)  // has physical page been allocated?
      continue;
    if(do_free){
      uint64 pa = PTE2PA(*pte);
      kfree((void*)pa);
    }
    *pte = 0;
  }
}

// Allocate PTEs and physical memory to grow a process from oldsz to
// newsz, which need not be page aligned.  Returns new size or 0 on error.
uint64
uvmalloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz, int xperm)
{
  char *mem;
  uint64 a;

  if(newsz < oldsz)
    return oldsz;

  oldsz = PGROUNDUP(oldsz);
  for(a = oldsz; a < newsz; a += PGSIZE){
    mem = kalloc();
    if(mem == 0){
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
    memset(mem, 0, PGSIZE);
    if(mappages(pagetable, a, PGSIZE, (uint64)mem, PTE_R|PTE_U|xperm) != 0){
      kfree(mem);
      uvmdealloc(pagetable, a, oldsz);
      return 0;
    }
  }
  return newsz;
}

// Deallocate user pages to bring the process size from oldsz to
// newsz.  oldsz and newsz need not be page-aligned, nor does newsz
// need to be less than oldsz.  oldsz can be larger than the actual
// process size.  Returns the new process size.
uint64
uvmdealloc(pagetable_t pagetable, uint64 oldsz, uint64 newsz)
{
  if(newsz >= oldsz)
    return oldsz;

  if(PGROUNDUP(newsz) < PGROUNDUP(oldsz)){
    int npages = (PGROUNDUP(oldsz) - PGROUNDUP(newsz)) / PGSIZE;
    uvmunmap(pagetable, PGROUNDUP(newsz), npages, 1);
  }

  return newsz;
}

// Recursively free page-table pages.
// All leaf mappings must already have been removed.
void
freewalk(pagetable_t pagetable)
{
  // there are 2^9 = 512 PTEs in a page table.
  for(int i = 0; i < 512; i++){
    pte_t pte = pagetable[i];
    if((pte & PTE_V) && (pte & (PTE_R|PTE_W|PTE_X)) == 0){
      // this PTE points to a lower-level page table.
      uint64 child = PTE2PA(pte);
      freewalk((pagetable_t)child);
      pagetable[i] = 0;
    } else if(pte & PTE_V){
      panic("freewalk: leaf");
    }
  }
  kfree((void*)pagetable);
}

// Free user memory pages,
// then free page-table pages.
void
uvmfree(pagetable_t pagetable, uint64 sz)
{
  if(sz > 0)
    uvmunmap(pagetable, 0, PGROUNDUP(sz)/PGSIZE, 1);
  freewalk(pagetable);
}

// Share valid pages, including read-only text. Lazy holes stay unmapped.
int
uvmcopy(pagetable_t old, pagetable_t new, uint64 sz)
{
  uint64 va;

  for(va = 0; va < sz; va += PGSIZE){
    pte_t *pte = walk(old, va, 0);
    if(!pte || !(*pte & PTE_V))
      continue;
    uint flags = PTE_FLAGS(*pte);
    if((flags & (PTE_W | PTE_U)) == (PTE_W | PTE_U))
      flags = (flags & ~PTE_W) | PTE_COW;

    uint64 pa = PTE2PA(*pte);
    if(mappages(new, va, PGSIZE, pa, flags) < 0){
      uvmunmap(new, 0, va / PGSIZE, 1);
      return -1;
    }
    kref(pa);
  }

  // Only revoke parent writes once the child has a complete page table.
  for(va = 0; va < sz; va += PGSIZE){
    pte_t *pte = walk(old, va, 0);
    if(pte && (*pte & (PTE_V | PTE_W | PTE_U)) == (PTE_V | PTE_W | PTE_U))
      *pte = (*pte & ~PTE_W) | PTE_COW;
  }
  sfence_vma();
  return 0;
}

// Resolve a COW write from the user trap or a kernel copyout.
static uint64
cowwrite(pte_t *pte)
{
  uint64 pa = PTE2PA(*pte);
  uint flags = (PTE_FLAGS(*pte) & ~PTE_COW) | PTE_W;
  if(krefs(pa) == 1){
    *pte = PA2PTE(pa) | flags;
  } else {
    char *page = kalloc();
    if(!page)
      return 0;
    memmove(page, (void*)pa, PGSIZE);
    *pte = PA2PTE(page) | flags;
    kfree((void*)pa);
    pa = (uint64)page;
  }
  sfence_vma();
  return pa;
}

// mark a PTE invalid for user access.
// used by exec for the user stack guard page.
void
uvmclear(pagetable_t pagetable, uint64 va)
{
  pte_t *pte;
  
  pte = walk(pagetable, va, 0);
  if(pte == 0)
    panic("uvmclear");
  *pte &= ~PTE_U;
}

// Copy from kernel to user.
// Copy len bytes from src to virtual address dstva in a given page table.
// Return 0 on success, -1 on error.
int
copyout(pagetable_t pagetable, uint64 dstva, char *src, uint64 len)
{
  uint64 n, va0, pa0;
  pte_t *pte;

  while(len > 0){
    va0 = PGROUNDDOWN(dstva);
    if(va0 >= USYSCALL)
      return -1;
  
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0) {
      if((pa0 = vmfault(pagetable, va0, 0)) == 0) {
        return -1;
      }
    }

    pte = walk(pagetable, va0, 0);
    if(*pte & PTE_COW){
      if((pa0 = cowwrite(pte)) == 0)
        return -1;
    } else if((*pte & PTE_W) == 0) {
      return -1;
    }
      
    n = PGSIZE - (dstva - va0);
    if(n > len)
      n = len;
    memmove((void *)(pa0 + (dstva - va0)), src, n);
    *pte |= PTE_D;  // Kernel copies bypass the user PTE dirty bit.

    len -= n;
    src += n;
    dstva = va0 + PGSIZE;
  }
  return 0;
}

// Copy from user to kernel.
// Copy len bytes to dst from virtual address srcva in a given page table.
// Return 0 on success, -1 on error.
int
copyin(pagetable_t pagetable, char *dst, uint64 srcva, uint64 len)
{
  uint64 n, va0, pa0;

  while(len > 0){
    va0 = PGROUNDDOWN(srcva);
    // Fixed ABI pages support direct loads, outside syscall buffer ranges.
    if(va0 >= USYSCALL)
      return -1;
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0) {
      if((pa0 = vmfault(pagetable, va0, 1)) == 0) {
        return -1;
      }
    }
    n = PGSIZE - (srcva - va0);
    if(n > len)
      n = len;
    memmove(dst, (void *)(pa0 + (srcva - va0)), n);

    len -= n;
    dst += n;
    srcva = va0 + PGSIZE;
  }
  return 0;
}

// Copy a null-terminated string from user to kernel.
// Copy bytes to dst from virtual address srcva in a given page table,
// until a '\0', or max.
// Return 0 on success, -1 on error.
int
copyinstr(pagetable_t pagetable, char *dst, uint64 srcva, uint64 max)
{
  uint64 n, va0, pa0;
  int got_null = 0;

  while(got_null == 0 && max > 0){
    va0 = PGROUNDDOWN(srcva);
    // Fixed ABI pages support direct loads, outside syscall buffer ranges.
    if(va0 >= USYSCALL)
      return -1;
    pa0 = walkaddr(pagetable, va0);
    if(pa0 == 0)
      return -1;
    n = PGSIZE - (srcva - va0);
    if(n > max)
      n = max;

    char *p = (char *) (pa0 + (srcva - va0));
    while(n > 0){
      if(*p == '\0'){
        *dst = '\0';
        got_null = 1;
        break;
      } else {
        *dst = *p;
      }
      --n;
      --max;
      p++;
      dst++;
    }

    srcva = va0 + PGSIZE;
  }
  if(got_null){
    return 0;
  } else {
    return -1;
  }
}

// allocate and map user memory if process is referencing a page
// that was lazily allocated in sys_sbrk().
// returns 0 if va is invalid or already mapped, or if
// out of physical memory, and physical address if successful.
// Translate mmap PROT_* flags into PTE permission bits.
int
prot2pte(int prot)
{
  int perm = PTE_U;
  if(prot & PROT_READ)
    perm |= PTE_R;
  if(prot & PROT_WRITE)
    perm |= PTE_R | PTE_W;  // RISC-V forbids W without R
  if(prot & PROT_EXEC)
    perm |= PTE_X;
  return perm;
}

// Write back the dirty pages of [va, va+len) (va aligned, len a multiple
// of PGSIZE) to ip, starting at file offset foff. Caller must not hold ip's
// sleeplock. Returns 0 on success, -1 on error.
int
vmwriteback(pagetable_t pagetable, uint64 va, uint64 len, uint64 foff, struct inode *ip)
{
  // Bound each filesystem transaction even for large mappings.
  for(uint64 a = va; a < va + len; a += PGSIZE){
    pte_t *pte = walk(pagetable, a, 0);
    if(!pte || (*pte & (PTE_V | PTE_D)) != (PTE_V | PTE_D))
      continue;
    uint64 off = foff + (a - va);
    begin_op();
    ilock(ip);
    uint n = off >= ip->size ? 0 : ip->size - off;
    if(n > PGSIZE)
      n = PGSIZE;
    int ok = !n || writei(ip, 0, PTE2PA(*pte), off, n) == (int)n;
    iunlock(ip);
    end_op();
    if(!ok)
      return -1;
  }
  return 0;
}

uint64
vmfault(pagetable_t pagetable, uint64 va, int read)
{
  uint64 mem;
  struct proc *p = myproc();

  if(!p || p->pagetable != pagetable)
    return 0;
  va = PGROUNDDOWN(va);

  // File-backed mmap region: lazily load the page from the file on
  // first access. VMAs live in [p->sz, USYSCALL), so an address there
  // is never part of the lazy heap handled below.
  struct vma *v = 0;
  for(int i = 0; i < NVMA; i++){
    if(p->vmas[i].used && va >= p->vmas[i].addr && va < p->vmas[i].addr + p->vmas[i].len){
      v = &p->vmas[i];
      break;
    }
  }
  if(v){
    if(va >= USYSCALL)
      return 0;
    pte_t *pte = walk(pagetable, va, 0);
    if(pte && (*pte & PTE_V)){
      // Write fault on a copy-on-write page (MAP_PRIVATE mapping after fork).
      if(!read && (*pte & (PTE_U | PTE_COW)) == (PTE_U | PTE_COW))
        return cowwrite(pte);
      return 0;
    }
    if(!read && (v->prot & PROT_WRITE) == 0)
      return 0;  // write to a read-only mapping
    mem = (uint64) kalloc();
    if(mem == 0)
      return 0;
    memset((void *) mem, 0, PGSIZE);
    uint off = v->offset + (va - v->addr);
    ilock(v->file->ip);
    int nr = readi(v->file->ip, 0, mem, off, PGSIZE);
    iunlock(v->file->ip);
    if(nr < 0){
      kfree((void *)mem);
      return 0;
    }
    if(mappages(pagetable, va, PGSIZE, mem, prot2pte(v->prot)) != 0){
      kfree((void *) mem);
      return 0;
    }
    return mem;
  }

  if(va >= p->sz || va >= USYSCALL)
    return 0;
  pte_t *pte = walk(pagetable, va, 0);
  if(pte && (*pte & PTE_V)){
    if(!read && (*pte & (PTE_U | PTE_COW)) == (PTE_U | PTE_COW))
      return cowwrite(pte);
    return 0;
  }
  mem = (uint64) kalloc();
  if(mem == 0)
    return 0;
  memset((void *) mem, 0, PGSIZE);
  if (mappages(pagetable, va, PGSIZE, mem, PTE_W|PTE_U|PTE_R) != 0) {
    kfree((void *)mem);
    return 0;
  }
  return mem;
}

int
ismapped(pagetable_t pagetable, uint64 va)
{
  pte_t *pte = walk(pagetable, va, 0);
  if (pte == 0) {
    return 0;
  }
  if (*pte & PTE_V){
    return 1;
  }
  return 0;
}

static int
print_pt(pagetable_t table, uint64 prefix, int level, int verbose)
{
  int large = 0;
  for(int i = 0; i < 512; i++){
    pte_t pte = table[i];
    if(!(pte & PTE_V))
      continue;
    uint64 va = prefix | ((uint64)i << PXSHIFT(level));
    if(verbose){
      for(int j = level; j < 3; j++)
        printf(" ..");
      printf("%p: pte %p pa %p flags 0x%lx\n",
             (void*)va, (void*)pte, (void*)PTE2PA(pte), PTE_FLAGS(pte));
    }
    if((pte & (PTE_R | PTE_W | PTE_X)))
      large += level == 1;
    else if(level > 0)
      large += print_pt((pagetable_t)PTE2PA(pte), va, level - 1, verbose);
  }
  return large;
}

int
vmprint(pagetable_t table)
{
  printf("page table %p\n", table);
  return print_pt(table, 0, 2, 1);
}

uint64
sys_pgpte(void)
{
  uint64 va;
  argaddr(0, &va);
  if(va >= MAXVA)
    return 0;
  pte_t *pte = walk(myproc()->pagetable, va, 0);
  return pte ? *pte : 0;
}

uint64
sys_vmprint(void)
{
  vmprint(myproc()->pagetable);
  return 0;
}

uint64
sys_kpgtbl(void)
{
  int verbose;
  argint(0, &verbose);
  if(verbose)
    return vmprint(kernel_pagetable);
  return print_pt(kernel_pagetable, 0, 2, 0);
}

uint64
sys_pgaccess(void)
{
  struct proc *p = myproc();
  uint64 va, dst, mask = 0;
  int count;
  argaddr(0, &va);
  argint(1, &count);
  argaddr(2, &dst);
  if(count <= 0 || count > 64 || va >= USYSCALL ||
     PGROUNDDOWN(va) + (uint64)count*PGSIZE > USYSCALL)
    return -1;
  for(int i = 0; i < count; i++){
    pte_t *pte = walk(p->pagetable, va + i*PGSIZE, 0);
    if(pte && (*pte & (PTE_V | PTE_U | PTE_A)) == (PTE_V | PTE_U | PTE_A))
      mask |= 1UL << i;
  }
  if(copyout(p->pagetable, dst, (char*)&mask, (count+7)/8) < 0)
    return -1;
  for(int i = 0; i < count; i++)
    if(mask & (1UL << i))
      *walk(p->pagetable, va + i*PGSIZE, 0) &= ~PTE_A;
  sfence_vma();
  return 0;
}
