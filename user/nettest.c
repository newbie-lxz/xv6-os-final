#include "kernel/types.h"
#include "kernel/sysinfo.h"
#include "user/user.h"

// The host sends the later port first in each pair. A single global queue
// would return the wrong packet, even if all subsequent packets arrived.
static char buf[1472];
static uint32 peer;
static uint16 source;
static void
check(int ok, char *name)
{
  if(!ok){
    fprintf(2,"nettest: FAIL %s\n",name);
    exit(1);
  }
}

static void
lifetime(void)
{
  check(bind(0)==-1 && bind(3100)==0 && bind(3100)==-1,"duplicate bind");
  int fd[2];
  check(pipe(fd)==0,"pipe");
  int pid=fork();
  check(pid>=0,"fork");
  if(pid==0){
    close(fd[0]);
    write(fd[1],"x",1);
    close(fd[1]);
    int n=recv(3100,&peer,&source,buf,1);
    exit(n==-1 ? 0 : 1);
  }
  close(fd[1]);
  check(read(fd[0],buf,1)==1,"waiter");
  close(fd[0]);
  pause(3);
  check(unbind(3100)==0,"unbind");
  int status = -1;
  check(wait(&status)==pid && status==0,"wake on unbind");
  check(recv(3100,&peer,&source,buf,1)==-1,"unbound recv");
  pid=fork();
  check(pid>=0,"owner fork");
  if(pid==0) exit(bind(3100)!=0);
  check(wait(&status)==pid && status==0,"owner exit");
  check(bind(3100)==0 && unbind(3100)==0,"rebind");
  printf("nettest: lifetime OK\n");
}

static int
readport(int port,int cap)
{
  int n=recv(port,&peer,&source,buf,cap);
  check(n>=0 && peer==0x0a000202U && source==port+1000,"address/port");
  return n;
}

static void
reply(int port,int n)
{
  check(send(port,peer,source,buf,n)==0,"TX");
}

int
main(int argc,char **argv)
{
  if(argc==2 && !strcmp(argv[1],"once")){
    check(bind(2000)==0,"bind");
    printf("nettest: waiting on 2000\n");
    int n=recv(2000,&peer,&source,buf,sizeof(buf));
    check(n>=0,"recv");
    printf("nettest: src=%x port=%d bytes=%d\n",peer,source,n);
    reply(2000,n);
    check(unbind(2000)==0,"close");
    exit(0);
  }
  lifetime();
  check(bind(2000)==0 && bind(2001)==0,"bind ports");
  struct sysinfo before, after;
  check(sysinfo(&before)==0,"memory before");
  printf("nettest: waiting for UDP\n");
  for(int i=0; i<40; i++){
    for(int j=0; j<2; j++){
      int n=readport(2000+j,sizeof(buf));
      check(n==3 && buf[0]=='A'+j && buf[1]==i && buf[2]=='!',"FIFO");
      reply(2000+j,n);
    }
  }
  printf("nettest: 80 echoes OK\n");
  check(readport(2000,3)==3 && !memcmp(buf,"xyz",3),"short buffer");
  reply(2000,3);
  check(readport(2000,1)==0,"empty datagram");
  reply(2000,0);
  // Port 2001 acts as a fence after the host sends 20 packets to port 2000.
  printf("nettest: queue ready\n");
  check(readport(2001,1)==1 && buf[0]=='!',"fence");
  for(int i=0; i<16; i++)
    check(readport(2000,1)==1 && buf[0]==i,"overflow order");
  printf("nettest: queue drained\n");
  check(readport(2000,1)==1 && buf[0]=='Z',"drop newest");
  check(unbind(2000)==0 && unbind(2001)==0,"release");
  check(sysinfo(&after)==0 && after.freemem==before.freemem,"page leak");
  printf("nettest: FIFO overflow cleanup OK\nnettest: PASS\n");
  exit(0);
}
