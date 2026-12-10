// Per-hart freelists own the free pages. Live pages have atomic COW refs.
#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

extern char end[];

struct run {
  struct run *next;
};

static struct {
  struct spinlock lock;
  struct run *head;
  uint count;
} kmem[NCPU];

static uint refs[(PHYSTOP - KERNBASE) / PGSIZE];

static uint *
refptr(uint64 pa)
{
  if(pa % PGSIZE || pa < (uint64)end || pa >= PHYSTOP)
    panic("page ref");
  return &refs[(pa - KERNBASE) / PGSIZE];
}

void
kinit(void)
{
  for(int i = 0; i < NCPU; i++)
    initlock(&kmem[i].lock, "kmem");

  // CPU 0 owns initial pages. Other CPUs take batches on demand.
  for(uint64 pa = PGROUNDUP((uint64)end); pa < PHYSTOP; pa += PGSIZE){
    *refptr(pa) = 1;
    kfree((void*)pa);
  }
}

void
kref(uint64 pa)
{
  if(__atomic_fetch_add(refptr(pa), 1, __ATOMIC_RELAXED) == 0)
    panic("kref");
}

uint
krefs(uint64 pa)
{
  return __atomic_load_n(refptr(pa), __ATOMIC_ACQUIRE);
}

void
kfree(void *pa)
{
  uint previous = __atomic_fetch_sub(refptr((uint64)pa), 1, __ATOMIC_ACQ_REL);
  if(previous == 0)
    panic("kfree refs");
  if(previous != 1)
    return;

  memset(pa, 1, PGSIZE);
  struct run *r = pa;
  push_off();
  int cpu = cpuid();
  acquire(&kmem[cpu].lock);
  r->next = kmem[cpu].head;
  kmem[cpu].head = r;
  __atomic_store_n(&kmem[cpu].count, kmem[cpu].count + 1, __ATOMIC_RELAXED);
  release(&kmem[cpu].lock);
  pop_off();
}

void *
kalloc(void)
{
  struct run *r = 0;
  push_off();
  int cpu = cpuid();
  acquire(&kmem[cpu].lock);
  r = kmem[cpu].head;
  if(r){
    kmem[cpu].head = r->next;
    __atomic_store_n(&kmem[cpu].count, kmem[cpu].count - 1, __ATOMIC_RELAXED);
  }
  release(&kmem[cpu].lock);

  uint checked = 1U << cpu;
  while(!r){
    // Prefer a larger list so we do not empty another active hart's
    // local cache when a different hart has many pages available.
    int other = -1;
    uint best = 0;
    for(int offset = 1; offset < NCPU; offset++){
      int candidate = (cpu + offset) % NCPU;
      uint count = __atomic_load_n(&kmem[candidate].count, __ATOMIC_RELAXED);
      if(!(checked & (1U << candidate)) && (other < 0 || count > best)){
        other = candidate;
        best = count;
      }
    }
    if(other < 0)
      break;
    checked |= 1U << other;
    acquire(&kmem[other].lock);
    r = kmem[other].head;
    if(!r){
      release(&kmem[other].lock);
      continue;
    }
    uint count = kmem[other].count / 2;
    if(count == 0)
      count = 1;
    if(count > 16)
      count = 16;
    struct run *tail = r;
    for(uint i = 1; i < count; i++)
      tail = tail->next;
    kmem[other].head = tail->next;
    __atomic_store_n(&kmem[other].count, kmem[other].count - count, __ATOMIC_RELAXED);
    release(&kmem[other].lock);

    // Never hold two freelist locks. The detached chain is private.
    if(count > 1){
      acquire(&kmem[cpu].lock);
      tail->next = kmem[cpu].head;
      kmem[cpu].head = r->next;
      __atomic_store_n(&kmem[cpu].count, kmem[cpu].count + count - 1, __ATOMIC_RELAXED);
      release(&kmem[cpu].lock);
    }
  }
  pop_off();

  if(r){
    __atomic_store_n(refptr((uint64)r), 1, __ATOMIC_RELAXED);
    memset(r, 5, PGSIZE);
  }
  return r;
}

uint64
kfreemem(void)
{
  uint64 pages = 0;
  for(int i = 0; i < NCPU; i++){
    acquire(&kmem[i].lock);
    pages += kmem[i].count;
    release(&kmem[i].lock);
  }
  return pages * PGSIZE;
}

uint
kalloccontention(void)
{
  uint total = 0;
  for(int i = 0; i < NCPU; i++)
    total += __atomic_load_n(&kmem[i].lock.failed, __ATOMIC_RELAXED);
  return total;
}
