// Ethernet, ARP and a small IPv4/UDP endpoint for the xv6 lab network.
// Unaligned network fields are accessed bytewise. Syscall values are host order.
#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"

enum { PORTS=16, DEPTH=16, PAYLOAD=1472 };
#define LOCAL_IP 0x0a00020fU
static const uchar local[6] = {0x52,0x54,0,0x12,0x34,0x56};
static const uchar broadcast[6] = {255,255,255,255,255,255};
static const uchar gateway[6] = {0x52,0x55,0x0a,0,2,2};

struct packet {
  uint32 ip;
  uint16 port, len;
  uchar data[PAYLOAD];
};
_Static_assert(sizeof(struct packet)<=PGSIZE, "packet page");
struct endpoint {
  int port, owner, head, count;
  uint64 generation, drops;
  struct packet *queue[DEPTH];
};
static struct endpoint table[PORTS];
static struct spinlock guard;
static struct { uint32 ip; uchar mac[6]; } peers[8];

static uint
get16(const uchar *p)
{
  return ((uint)p[0]<<8) | p[1];
}

static uint
get32(const uchar *p)
{
  return (get16(p)<<16) | get16(p+2);
}

static void
put16(uchar *p, uint v)
{
  p[0] = v>>8;
  p[1] = v;
}

static void
put32(uchar *p, uint v)
{
  put16(p, v>>16);
  put16(p+2, v);
}

static uint
sum16(const uchar *p, int n, uint sum)
{
  while(n >= 2){
    sum += get16(p);
    p += 2;
    n -= 2;
  }
  if(n) sum += (uint)*p<<8;
  while(sum>>16) sum = (sum&65535) + (sum>>16);
  return sum;
}

void
netinit(void)
{
  initlock(&guard, "udp ports");
}

// guard protects membership, peer cache and all ring indices.
static struct endpoint *
lookup(int port)
{
  for(int i=0; i<PORTS; i++)
    if(table[i].port == port) return &table[i];
  return 0;
}

static void
detach(struct endpoint *e)
{
  while(e->count){
    kfree(e->queue[e->head]);
    e->queue[e->head] = 0;
    e->head = (e->head+1)%DEPTH;
    e->count--;
  }
  e->port = e->owner = e->head = 0;
  e->generation++;
  wakeup(e);
}

void
net_exit(int pid)
{
  acquire(&guard);
  for(int i=0; i<PORTS; i++)
    if(table[i].owner == pid && table[i].port) detach(&table[i]);
  release(&guard);
}

uint64
sys_bind(void)
{
  int port;
  argint(0, &port);
  if(port<1 || port>65535) return -1;
  acquire(&guard);
  struct endpoint *e = lookup(0);
  if(!e || lookup(port)){
    release(&guard);
    return -1;
  }
  e->port = port;
  e->owner = myproc()->pid;
  e->drops = 0;
  release(&guard);
  return 0;
}

uint64
sys_unbind(void)
{
  int port;
  argint(0, &port);
  acquire(&guard);
  struct endpoint *e = lookup(port);
  if(!e || !port || e->owner != myproc()->pid){
    release(&guard);
    return -1;
  }
  detach(e);
  release(&guard);
  return 0;
}

static void
arp(const uchar *f)
{
  const uchar *a = f+14;
  if(get16(a)!=1 || get16(a+2)!=0x0800 || a[4]!=6 || a[5]!=4 ||
     get16(a+6)!=1 || get32(a+24)!=LOCAL_IP || memcmp(f+6,a+8,6))
    return;
  uchar reply[60] = {0};
  memmove(reply, f+6, 6);
  memmove(reply+6, local, 6);
  put16(reply+12, 0x0806);
  memmove(reply+14, a, 6);
  put16(reply+20, 2);
  memmove(reply+22, local, 6);
  put32(reply+28, LOCAL_IP);
  memmove(reply+32, a+8, 10);
  tulip_tx(reply, sizeof(reply));
}

// Consume one frame synchronously. The DMA buffer is never queued to users.
void
net_rx(const uchar *f, int n)
{
  if(n < 14 || (memcmp(f,local,6) && memcmp(f,broadcast,6))) return;
  if(get16(f+12)==0x0806){
    if(n>=42) arp(f);
    return;
  }
  if(n<42 || get16(f+12)!=0x0800) return;
  const uchar *ip = f+14;
  int ihl = (ip[0]&15)*4;
  int len = get16(ip+2);
  if((ip[0]>>4)!=4 || ihl<20 || len<ihl+8 || len>n-14 ||
     (get16(ip+6)&0x3fff) || ip[9]!=17 || get32(ip+16)!=LOCAL_IP ||
     sum16(ip,ihl,0)!=65535) return;
  const uchar *u = ip+ihl;
  int ul = get16(u+4), dest = get16(u+2);
  if(!dest || ul<8 || ul!=len-ihl || ul-8>PAYLOAD) return;
  if(get16(u+6) && sum16(u,ul,sum16(ip+12,8,17+ul))!=65535) return;
  uint src = get32(ip+12);
  acquire(&guard);
  struct endpoint *e = lookup(dest);
  if(!e){
    release(&guard);
    return;
  }
  struct packet *m = e->count < DEPTH ? kalloc() : 0;
  if(!m){
    e->drops++;
    release(&guard);
    return;
  }
  m->ip = src;
  m->port = get16(u);
  m->len = ul-8;
  memmove(m->data, u+8, m->len);
  peers[src%8].ip = src;
  memmove(peers[src%8].mac, f+6, 6);
  e->queue[(e->head+e->count)%DEPTH] = m;
  e->count++;
  wakeup(e);
  release(&guard);
}

uint64
sys_recv(void)
{
  int port, cap;
  uint64 addr, sport, buf;
  argint(0,&port);
  argaddr(1,&addr);
  argaddr(2,&sport);
  argaddr(3,&buf);
  argint(4,&cap);
  if(port<=0 || port>65535 || cap<0) return -1;
  struct proc *p = myproc();
  acquire(&guard);
  struct endpoint *e = lookup(port);
  if(!e){
    release(&guard);
    return -1;
  }
  uint64 gen = e->generation;
  for(;;){
    if(e->generation!=gen || killed(p)){
      release(&guard);
      return -1;
    }
    if(e->count) break;
    sleep(e,&guard);
  }
  struct packet *m = e->queue[e->head];
  e->queue[e->head] = 0;
  e->head = (e->head+1)%DEPTH;
  e->count--;
  release(&guard);
  // The receiver now owns the packet, even across a COW fault or bad pointer.
  int n = cap < m->len ? cap : m->len;
  if(copyout(p->pagetable,addr,(char*)&m->ip,4)<0 ||
     copyout(p->pagetable,sport,(char*)&m->port,2)<0 ||
     (n && copyout(p->pagetable,buf,(char*)m->data,n)<0))
    n = -1;
  kfree(m);
  return n;
}

uint64
sys_send(void)
{
  int sport, dst, dport, n;
  uint64 userbuf;
  argint(0,&sport);
  argint(1,&dst);
  argint(2,&dport);
  argaddr(3,&userbuf);
  argint(4,&n);
  if(sport<1 || sport>65535 || dport<1 || dport>65535 ||
     n<0 || n>PAYLOAD || !dst) return -1;
  uchar *f = kalloc();
  if(!f) return -1;
  memset(f,0,42);
  if(n && copyin(myproc()->pagetable,(char*)f+42,userbuf,n)<0){
    kfree(f);
    return -1;
  }
  uint target = dst;
  acquire(&guard);
  memmove(f,peers[target%8].ip==target ? peers[target%8].mac : gateway,6);
  release(&guard);
  memmove(f+6,local,6);
  put16(f+12,0x0800);
  uchar *ip = f+14;
  ip[0] = 0x45;
  put16(ip+2,28+n);
  ip[8] = 64;
  ip[9] = 17;
  put32(ip+12,LOCAL_IP);
  put32(ip+16,target);
  put16(ip+10,~sum16(ip,20,0));
  uchar *u = ip+20;
  put16(u,sport);
  put16(u+2,dport);
  put16(u+4,n+8);
  uint check = (~sum16(u,n+8,sum16(ip+12,8,17+n+8)))&65535;
  put16(u+6,check ? check : 65535);
  int rc = tulip_tx(f,42+n);
  kfree(f);
  return rc;
}
