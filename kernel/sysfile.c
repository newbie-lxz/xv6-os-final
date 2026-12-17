//
// File-system system calls.
// Mostly argument checking, since we don't trust
// user code, and calls into file.c and fs.c.
//

#include "types.h"
#include "syscall.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "stat.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "access.h"
#include "fcntl.h"
#if SECURITY
#include "audit.h"

static uint64
deny_sandbox(void)
{
  audit_mark(AUDIT_SANDBOX);
  return -1;
}
#endif

// Fetch the nth word-sized system call argument as a file descriptor
// and return both the descriptor and the corresponding struct file.
static int
argfd(int n, int *pfd, struct file **pf)
{
  int fd;
  struct file *f;

  argint(n, &fd);
  if(fd < 0 || fd >= NOFILE || (f=myproc()->ofile[fd]) == 0)
    return -1;
  if(pfd)
    *pfd = fd;
  if(pf)
    *pf = f;
  return 0;
}

// Allocate a file descriptor for the given file.
// Takes over file reference from caller on success.
static int
fdalloc(struct file *f)
{
  int fd;
  struct proc *p = myproc();

  for(fd = 0; fd < NOFILE; fd++){
    if(p->ofile[fd] == 0){
      p->ofile[fd] = f;
      return fd;
    }
  }
  return -1;
}

uint64
sys_dup(void)
{
  struct file *f;
  int fd;

  if(argfd(0, 0, &f) < 0)
    return -1;
  if((fd=fdalloc(f)) < 0)
    return -1;
  filedup(f);
  return fd;
}

uint64
sys_read(void)
{
  struct file *f;
  int n;
  uint64 p;

  argaddr(1, &p);
  argint(2, &n);
  if(argfd(0, 0, &f) < 0)
    return -1;
  return fileread(f, p, n);
}

uint64
sys_write(void)
{
  struct file *f;
  int n;
  uint64 p;
  
  argaddr(1, &p);
  argint(2, &n);
  if(argfd(0, 0, &f) < 0)
    return -1;

#if SECURITY
  if(myproc()->sandbox_readonly && f->type != FD_PIPE &&
     !(f->type == FD_DEVICE && f->major == CONSOLE))
    return deny_sandbox();
#endif
  return filewrite(f, p, n);
}

uint64
sys_close(void)
{
  int fd;
  struct file *f;

  if(argfd(0, &fd, &f) < 0)
    return -1;
  myproc()->ofile[fd] = 0;
  fileclose(f);
  return 0;
}

uint64
sys_fstat(void)
{
  struct file *f;
  uint64 st; // user pointer to struct stat

  argaddr(1, &st);
  if(argfd(0, 0, &f) < 0)
    return -1;
  return filestat(f, st);
}

#if SECURITY
// Metadata operations resolve the final directory entry itself, including symlinks.
uint64
sys_pathstat(void)
{
  char path[MAXPATH];
  uint64 dst;
  struct stat st;

  if(argstr(0, path, sizeof(path)) <= 0)
    return -1;
  argaddr(1, &dst);
  begin_op();
  struct inode *ip = namei(path);
  if(ip == 0){
    end_op();
    return -1;
  }
  ilock(ip);
  stati(ip, &st);
  iunlockput(ip);
  end_op();
  return copyout(myproc()->pagetable, dst, (char *)&st, sizeof(st));
}

uint64
sys_chmod(void)
{
  char path[MAXPATH];
  int mode;
  uint uid = myproc()->uid;

  argint(1, &mode);
  if(mode < 0 || mode > 0777 || argstr(0, path, sizeof(path)) <= 0)
    return -1;
  begin_op();
  struct inode *ip = namei(path);
  if(ip == 0){
    end_op();
    return -1;
  }
  ilock(ip);
  int allowed = uid == 0 || uid == ip->uid;
  if(allowed){
    ip->mode = mode;
    iupdate(ip);
  }
  iunlockput(ip);
  end_op();
  if(!allowed)
    audit_mark(AUDIT_FILE_ACCESS);
  return allowed ? 0 : -1;
}

uint64
sys_chown(void)
{
  char path[MAXPATH];
  int uid, gid;

  argint(1, &uid);
  argint(2, &gid);
  if(uid < 0 || uid > 65534 || gid < 0 || gid > 65534 ||
     argstr(0, path, sizeof(path)) <= 0)
    return -1;
  if(myproc()->uid != 0){
    audit_mark(AUDIT_FILE_ACCESS);
    return -1;
  }
  begin_op();
  struct inode *ip = namei(path);
  if(ip == 0){
    end_op();
    return -1;
  }
  ilock(ip);
  ip->uid = uid;
  ip->gid = gid;
  iupdate(ip);
  iunlockput(ip);
  end_op();
  return 0;
}
#endif

// Create the path new as a link to the same inode as old.
uint64
sys_link(void)
{
  char name[DIRSIZ], new[MAXPATH], old[MAXPATH];
  struct inode *dp, *ip;

  if(argstr(0, old, MAXPATH) < 0 || argstr(1, new, MAXPATH) < 0)
    return -1;

  begin_op();
  if((ip = namei(old)) == 0){
    end_op();
    return -1;
  }

  ilock(ip);
  if(ip->type == T_DIR){
    iunlockput(ip);
    end_op();
    return -1;
  }

#if SECURITY
  if(myproc()->uid != 0 && myproc()->uid != ip->uid){
    audit_mark(AUDIT_FILE_ACCESS);
    iunlockput(ip);
    end_op();
    return -1;
  }
#endif
  ip->nlink++;
  iupdate(ip);
  iunlock(ip);

  if((dp = nameiparent(new, name)) == 0)
    goto bad;
  ilock(dp);
  if(!inode_access(dp, ACC_W | ACC_X) || dp->dev != ip->dev ||
     dirlink(dp, name, ip->inum) < 0){
    iunlockput(dp);
    goto bad;
  }
  iunlockput(dp);
  iput(ip);

  end_op();

  return 0;

bad:
  ilock(ip);
  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);
  end_op();
  return -1;
}

// Is the directory dp empty except for "." and ".." ?
static int
isdirempty(struct inode *dp)
{
  int off;
  struct dirent de;

  for(off=2*sizeof(de); off<dp->size; off+=sizeof(de)){
    if(readi(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
      panic("isdirempty: readi");
    if(de.inum != 0)
      return 0;
  }
  return 1;
}

uint64
sys_unlink(void)
{
  struct inode *ip, *dp;
  struct dirent de;
  char name[DIRSIZ], path[MAXPATH];
  uint off;

  if(argstr(0, path, MAXPATH) < 0)
    return -1;

  begin_op();
  if((dp = nameiparent(path, name)) == 0){
    end_op();
    return -1;
  }

  ilock(dp);

  if(!inode_access(dp, ACC_W | ACC_X))
    goto bad;

  // Cannot unlink "." or "..".
  if(namecmp(name, ".") == 0 || namecmp(name, "..") == 0)
    goto bad;

  if((ip = dirlookup(dp, name, &off)) == 0)
    goto bad;
  ilock(ip);

  if(ip->nlink < 1)
    panic("unlink: nlink < 1");
  if(ip->type == T_DIR && !isdirempty(ip)){
    iunlockput(ip);
    goto bad;
  }

  memset(&de, 0, sizeof(de));
  if(writei(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
    panic("unlink: writei");
  if(ip->type == T_DIR){
    dp->nlink--;
    iupdate(dp);
  }
  iunlockput(dp);

  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);

  end_op();

  return 0;

bad:
  iunlockput(dp);
  end_op();
  return -1;
}

static struct inode*
create(char *path, short type, short major, short minor, char *target)
{
  struct inode *ip, *dp;
  char name[DIRSIZ];

  if((dp = nameiparent(path, name)) == 0)
    return 0;

  ilock(dp);

  if(!inode_access(dp, ACC_X)){
    iunlockput(dp);
    return 0;
  }
  if((ip = dirlookup(dp, name, 0)) != 0){
    iunlockput(dp);
    ilock(ip);
    if(type == T_FILE && (ip->type == T_FILE || ip->type == T_DEVICE || ip->type == T_SYMLINK))
      return ip;
    iunlockput(ip);
    return 0;
  }

  if(!inode_access(dp, ACC_W) || (ip = ialloc(dp->dev, type)) == 0){
    iunlockput(dp);
    return 0;
  }

  ilock(ip);
  ip->major = major;
  ip->minor = minor;
  ip->nlink = 1;
#if SECURITY
  ip->uid = myproc()->uid;
  ip->gid = myproc()->gid;
  ip->mode = type == T_DIR ? 0755 : type == T_SYMLINK ? 0777 : 0644;
#endif
  iupdate(ip);

  if(type == T_DIR){  // Create . and .. entries.
    // No ip->nlink++ for ".": avoid cyclic ref count.
    if(dirlink(ip, ".", ip->inum) < 0 || dirlink(ip, "..", dp->inum) < 0)
      goto fail;
  }

  if(target){
    int size = strlen(target) + 1;
    if(writei(ip, 0, (uint64)target, 0, size) != size)
      goto fail;
  }

  if(dirlink(dp, name, ip->inum) < 0)
    goto fail;

  if(type == T_DIR){
    // now that success is guaranteed:
    dp->nlink++;  // for ".."
    iupdate(dp);
  }

  iunlockput(dp);

  return ip;

 fail:
  // something went wrong. de-allocate ip.
  ip->nlink = 0;
  iupdate(ip);
  iunlockput(ip);
  iunlockput(dp);
  return 0;
}

uint64
sys_symlink(void)
{
  char target[MAXPATH], path[MAXPATH];
  if(argstr(0, target, sizeof(target)) <= 0 || argstr(1, path, sizeof(path)) <= 0)
    return -1;

  begin_op();
  struct inode *ip = create(path, T_SYMLINK, 0, 0, target);
  if(ip)
    iunlockput(ip);
  end_op();
  return ip ? 0 : -1;
}

// Resolve a final-component symlink relative to the directory holding it.
// Drop its inode lock before doing another lookup, including for self links.
static struct inode *
followlink(struct inode *ip, char path[MAXPATH])
{
  char target[MAXPATH];
  int n = ip->size;
  int valid = n > 0 && n <= MAXPATH &&
    readi(ip, 0, (uint64)target, 0, n) == n && target[n-1] == 0;
  iunlockput(ip);
  if(!valid)
    return 0;

  int prefix = 0;
  if(target[0] != '/'){
    for(int i = 0; path[i]; i++)
      if(path[i] == '/')
        prefix = i + 1;
  }
  if(prefix + n > MAXPATH)
    return 0;
  memmove(path + prefix, target, n);
  ip = namei(path);
  if(ip)
    ilock(ip);
  return ip;
}

uint64
sys_open(void)
{
  char path[MAXPATH];
  int fd, omode;
  struct file *f;
  struct inode *ip;
  int n;

  argint(1, &omode);
#if SECURITY
  int readonly = myproc()->sandbox_readonly;
  if(readonly && (omode & (O_CREATE | O_TRUNC)))
    return deny_sandbox();
  int access = omode & (O_WRONLY | O_RDWR);
  // Reject malformed requests before O_CREATE can add a directory entry.
  if(access == (O_WRONLY | O_RDWR) ||
     ((omode & O_TRUNC) && access == O_RDONLY))
    return -1;
  int rights = access == O_RDONLY ? ACC_R :
               access == O_WRONLY ? ACC_W : ACC_R | ACC_W;
#endif
  if((n = argstr(0, path, MAXPATH)) < 0)
    return -1;

  begin_op();

  if(omode & O_CREATE){
    ip = create(path, T_FILE, 0, 0, 0);
    if(ip == 0){
      end_op();
      return -1;
    }
  } else {
    if((ip = namei(path)) == 0){
      end_op();
      return -1;
    }
    ilock(ip);
  }

  for(int depth = 0; ip->type == T_SYMLINK && !(omode & O_NOFOLLOW); depth++){
    int open_masked = (myproc()->sandbox_mask & (1UL << SYS_open)) != 0;
    if(depth == 10 || open_masked){
      iunlockput(ip);
      end_op();
#if SECURITY
      if(open_masked)
        return deny_sandbox();
#endif
      return -1;
    }
    if((ip = followlink(ip, path)) == 0){
      end_op();
      return -1;
    }
  }
#if SECURITY
  if(readonly && access != O_RDONLY && !(ip->type == T_DEVICE && ip->major == CONSOLE)){
    iunlockput(ip);
    end_op();
    return deny_sandbox();
  }
#endif
  if((ip->type == T_DIR || ip->type == T_SYMLINK) && (omode & ~O_NOFOLLOW) != O_RDONLY){
    iunlockput(ip);
    end_op();
    return -1;
  }

#if SECURITY
  // Check the final target before allocating an fd or truncating data.
  if(!inode_access(ip, rights)){
    iunlockput(ip);
    end_op();
    return -1;
  }
#endif
  if(ip->type == T_DEVICE && (ip->major < 0 || ip->major >= NDEV)){
    iunlockput(ip);
    end_op();
    return -1;
  }

  if((f = filealloc()) == 0 || (fd = fdalloc(f)) < 0){
    if(f)
      fileclose(f);
    iunlockput(ip);
    end_op();
    return -1;
  }

  if(ip->type == T_DEVICE){
    f->type = FD_DEVICE;
    f->major = ip->major;
  } else {
    f->type = FD_INODE;
    f->off = 0;
  }
  f->ip = ip;
  f->readable = !(omode & O_WRONLY);
  f->writable = (omode & O_WRONLY) || (omode & O_RDWR);

  if((omode & O_TRUNC) && ip->type == T_FILE){
    itrunc(ip);
  }

  iunlock(ip);
  end_op();

  return fd;
}

uint64
sys_mkdir(void)
{
  char path[MAXPATH];
  struct inode *ip;

  begin_op();
  if(argstr(0, path, MAXPATH) < 0 || (ip = create(path, T_DIR, 0, 0, 0)) == 0){
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

uint64
sys_mknod(void)
{
  struct inode *ip;
  char path[MAXPATH];
  int major, minor;
#if SECURITY
  if(myproc()->uid != 0){
    if(argstr(0, path, MAXPATH) > 0)
      audit_mark(AUDIT_FILE_ACCESS);
    return -1;
  }
#endif

  begin_op();
  argint(1, &major);
  argint(2, &minor);
  if((argstr(0, path, MAXPATH)) < 0 ||
     (ip = create(path, T_DEVICE, major, minor, 0)) == 0){
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

uint64
sys_chdir(void)
{
  char path[MAXPATH];
  struct inode *ip;
  struct proc *p = myproc();
  
  begin_op();
  if(argstr(0, path, MAXPATH) < 0 || (ip = namei(path)) == 0){
    end_op();
    return -1;
  }
  ilock(ip);
  if(ip->type != T_DIR || !inode_access(ip, ACC_X)){
    iunlockput(ip);
    end_op();
    return -1;
  }
  iunlock(ip);
  iput(p->cwd);
  end_op();
  p->cwd = ip;
  return 0;
}

uint64
sys_exec(void)
{
  char path[MAXPATH], *argv[MAXARG];
  int i;
  uint64 uargv, uarg;

  argaddr(1, &uargv);
  if(argstr(0, path, MAXPATH) < 0) {
    return -1;
  }
  memset(argv, 0, sizeof(argv));
  for(i=0;; i++){
    if(i >= NELEM(argv)){
      goto bad;
    }
    if(fetchaddr(uargv+sizeof(uint64)*i, (uint64*)&uarg) < 0){
      goto bad;
    }
    if(uarg == 0){
      argv[i] = 0;
      break;
    }
    argv[i] = kalloc();
    if(argv[i] == 0)
      goto bad;
    if(fetchstr(uarg, argv[i], PGSIZE) < 0)
      goto bad;
  }

  int ret = kexec(path, argv);

  for(i = 0; i < NELEM(argv) && argv[i] != 0; i++)
    kfree(argv[i]);

  return ret;

 bad:
  for(i = 0; i < NELEM(argv) && argv[i] != 0; i++)
    kfree(argv[i]);
  return -1;
}

uint64
sys_pipe(void)
{
  uint64 fdarray; // user pointer to array of two integers
  struct file *rf, *wf;
  int fd0, fd1;
  struct proc *p = myproc();

  argaddr(0, &fdarray);
  if(pipealloc(&rf, &wf) < 0)
    return -1;
  fd0 = -1;
  if((fd0 = fdalloc(rf)) < 0 || (fd1 = fdalloc(wf)) < 0){
    if(fd0 >= 0)
      p->ofile[fd0] = 0;
    fileclose(rf);
    fileclose(wf);
    return -1;
  }
  if(copyout(p->pagetable, fdarray, (char*)&fd0, sizeof(fd0)) < 0 ||
     copyout(p->pagetable, fdarray+sizeof(fd0), (char *)&fd1, sizeof(fd1)) < 0){
    p->ofile[fd0] = 0;
    p->ofile[fd1] = 0;
    fileclose(rf);
    fileclose(wf);
    return -1;
  }
  return 0;
}

uint64
sys_mmap(void)
{
  uint64 addr;
  int len, prot, flags;
  struct file *f;
  uint64 offset;
  struct proc *p = myproc();

  argaddr(0, &addr);
  argint(1, &len);
  argint(2, &prot);
  argint(3, &flags);
  if(argfd(4, 0, &f) < 0)
    return -1;
  argaddr(5, &offset);

  if(addr != 0 || len <= 0 || offset % PGSIZE ||
     offset > (uint64)MAXFILE * BSIZE || len > 0x7fffffff - (PGSIZE - 1))
    return -1;
  if((flags != MAP_SHARED && flags != MAP_PRIVATE) ||
     !(prot & (PROT_READ | PROT_WRITE)) || (prot & ~(PROT_READ | PROT_WRITE)))
    return -1;
  if(f->type != FD_INODE || !f->readable)
    return -1;
  int shared_write = flags == MAP_SHARED && (prot & PROT_WRITE);
#if SECURITY
  if(shared_write && p->sandbox_readonly)
    return deny_sandbox();
#endif
  if(shared_write && !f->writable)
    return -1;
  ilock(f->ip);
  int regular = f->ip->type == T_FILE;
  iunlock(f->ip);
  if(!regular)
    return -1;
  len = PGROUNDUP(len);

  struct vma *v = 0;
  for(int i = 0; i < NVMA; i++){
    if(!p->vmas[i].used){
      v = &p->vmas[i];
      break;
    }
  }
  if(v == 0 || p->mmap_hint < PGROUNDUP(p->sz) + (uint64)len)
    return -1;

  // No physical pages are allocated here: pages are loaded lazily
  // from the file on the first access (see vmfault in vm.c).
  uint64 va = p->mmap_hint - len;
  p->mmap_hint = va;

  v->used = 1;
  v->addr = va;
  v->len = len;
  v->prot = prot;
  v->flags = flags;
  v->file = filedup(f);
  v->offset = offset;
  return va;
}

uint64
sys_munmap(void)
{
  uint64 addr;
  int len;
  struct proc *p = myproc();

  argaddr(0, &addr);
  argint(1, &len);
  if(len <= 0 || len > 0x7fffffff - (PGSIZE - 1) || addr % PGSIZE || addr >= MAXVA)
    return -1;
  len = PGROUNDUP(len);

  struct vma *v = 0;
  for(int i = 0; i < NVMA; i++){
    if(p->vmas[i].used && addr >= p->vmas[i].addr &&
       addr + len <= p->vmas[i].addr + p->vmas[i].len){
      v = &p->vmas[i];
      break;
    }
  }
  if(v == 0)
    return -1;

  int fromstart = (addr == v->addr);
  int fromend = (addr + len == v->addr + v->len);
  if(!fromstart && !fromend)
    return -1;  // splitting a region in the middle is not supported

  if(v->flags == MAP_SHARED &&
     vmwriteback(p->pagetable, addr, len, v->offset + (addr - v->addr), v->file->ip) < 0)
    return -1;

  uvmunmap(p->pagetable, addr, len / PGSIZE, 1);

  if(fromstart && fromend){
    fileclose(v->file);
    v->used = 0;
  } else if(fromstart){
    v->addr += len;
    v->offset += len;
    v->len -= len;
  } else {
    v->len -= len;
  }
  if(addr == p->mmap_hint){
    p->mmap_hint = USYSCALL;
    for(int i = 0; i < NVMA; i++)
      if(p->vmas[i].used && p->vmas[i].addr < p->mmap_hint)
        p->mmap_hint = p->vmas[i].addr;
  }
  return 0;
}
