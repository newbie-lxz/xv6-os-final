// DEC 21143, QEMU virt 00:01.0. The kernel direct map is identity mapped.
// Descriptors and their fixed DMA slots live for the device's lifetime.
#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "defs.h"

enum { NR = 16, SLOT = 1536 };
#define OWN (1U<<31)
#define END_RING (1U<<25)
#define RX_INT (1U<<6)
#define RX_EMPTY (1U<<7)
#define NORMAL (1U<<16)
#define ABNORMAL (1U<<15)
#define CSR(n) (*(volatile uint32 *)(TULIP_MMIO + 8L*(n)))

struct desc {
  volatile uint32 status;
  uint32 ctl, addr, unused;
};
_Static_assert(sizeof(struct desc)==16, "Tulip descriptor layout");
static struct desc rx[NR] __attribute__((aligned(16)));
static struct desc tx[NR] __attribute__((aligned(16)));
static uchar in[NR][SLOT] __attribute__((aligned(16)));
static uchar out[NR][SLOT] __attribute__((aligned(16)));
static int ri, ti, online;
static struct spinlock txlock;

static inline void
dma_fence(void)
{
  asm volatile("fence iorw, iorw" ::: "memory");
}

void
tulip_init(void)
{
  volatile uint32 *cfg = (volatile uint32 *)TULIP_ECAM;
  initlock(&txlock, "tulip tx");
  if(cfg[0] != 0x00191011U){
    printf("tulip: absent at 00:01.0 (id %x)\n", cfg[0]);
    return;
  }
  cfg[1] = 0;
  cfg[5] = TULIP_MMIO;   // BAR0 is port I/O, BAR1 is memory
  cfg[1] = 6;            // memory decoding and bus master
  dma_fence();
  if((cfg[5] & ~15U) != TULIP_MMIO || (cfg[1]&6) != 6)
    panic("tulip PCI setup");
  CSR(0) = 1;
  dma_fence();
  CSR(0) = 0;
  CSR(7) = 0;
  for(int i=0; i<NR; i++){
    rx[i].ctl = SLOT | (i==NR-1 ? END_RING : 0);
    rx[i].addr = (uint64)in[i];
    rx[i].status = OWN;
    tx[i].addr = (uint64)out[i];
    tx[i].status = 0;
  }
  dma_fence();
  CSR(3) = (uint64)rx;
  CSR(4) = (uint64)tx;
  CSR(5) = 0x1ffff;
  online = 1;
  // Receive all at the NIC; net_rx filters destination MAC in software.
  CSR(6) = (1U<<13) | (1U<<6) | (1U<<1);
  CSR(7) = NORMAL | ABNORMAL | RX_INT | RX_EMPTY;
  CSR(2) = 1;
  dma_fence();
  printf("tulip: 21143 ready irq=%d rings=%d\n", TULIP_IRQ, NR);
}

// The caller retains its packet. Never overwrite a DMA-owned slot.
int
tulip_tx(const uchar *frame, int n)
{
  if(!online || n < 14 || n > 1514) return -1;
  acquire(&txlock);
  struct desc *d = &tx[ti];
  if(d->status & OWN){
    release(&txlock);
    return -1;
  }
  dma_fence();
  memmove(out[ti], frame, n);
  if(n < 60){
    memset(out[ti]+n, 0, 60-n);
    n = 60;
  }
  d->ctl = (1U<<29) | (1U<<30) | (ti==NR-1 ? END_RING : 0) | n;
  dma_fence();
  d->status = OWN;
  dma_fence();
  ti = (ti+1)%NR;
  CSR(1) = 1;
  dma_fence();
  release(&txlock);
  return 0;
}

// Only hart 0 services this interrupt. No TX lock is held while ARP replies
// are generated. Acknowledge before draining so a racing arrival reasserts.
void
tulip_intr(void)
{
  if(!online) return;
  CSR(5) = RX_INT | RX_EMPTY | NORMAL | ABNORMAL;
  dma_fence();
  for(int count=0; count<NR; count++){
    struct desc *d = &rx[ri];
    uint32 status = d->status;
    if(status & OWN) break;
    dma_fence();
    int n = ((status>>16)&0x3fff) - 4; // reported length includes FCS
    if((status & 0x8300) == 0x0300 && n >= 14 && n <= 1514)
      net_rx(in[ri], n);
    dma_fence();
    d->status = OWN;
    ri = (ri+1)%NR;
  }
  dma_fence();
  CSR(2) = 1;
  dma_fence();
}
