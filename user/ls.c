#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/fs.h"
#include "kernel/fcntl.h"

char*
fmtname(char *path)
{
  static char buf[DIRSIZ+1];
  char *p;

  // Find first character after last slash.
  for(p=path+strlen(path); p >= path && *p != '/'; p--)
    ;
  p++;

  // Return blank-padded name.
  if(strlen(p) >= DIRSIZ)
    return p;
  memmove(buf, p, strlen(p));
  memset(buf+strlen(p), ' ', DIRSIZ-strlen(p));
  buf[sizeof(buf)-1] = '\0';
  return buf;
}

#if SECURITY
static void
printlong(char *path, struct stat *st)
{
  char permissions[11] = "----------";
  const char *bits = "rwxrwxrwx";
  if(st->type == T_DIR)
    permissions[0] = 'd';
  else if(st->type == T_DEVICE)
    permissions[0] = 'c';
  else if(st->type == T_SYMLINK)
    permissions[0] = 'l';
  for(int i = 0; i < 9; i++){
    if(st->mode & (0400 >> i))
      permissions[i + 1] = bits[i];
  }
  printf("%s %u %u %lu %s\n", permissions, (uint)st->uid, (uint)st->gid,
         st->size, fmtname(path));
}
#endif

static void
ls(char *path, int longfmt)
{
  char buf[512], *p;
  int fd;
  struct dirent de;
  struct stat st;

#if SECURITY
  if(longfmt){
    if(pathstat(path, &st) < 0){
      fprintf(2, "ls: cannot stat %s\n", path);
      return;
    }
    if(st.type != T_DIR){
      printlong(path, &st);
      return;
    }
  }
#endif

  if((fd = open(path, O_RDONLY)) < 0){
    fprintf(2, "ls: cannot open %s\n", path);
    return;
  }

  if(fstat(fd, &st) < 0){
    fprintf(2, "ls: cannot stat %s\n", path);
    close(fd);
    return;
  }

  switch(st.type){
  case T_DEVICE:
  case T_FILE:
    printf("%s %d %d %d\n", fmtname(path), st.type, st.ino, (int) st.size);
    break;

  case T_DIR:
    if(strlen(path) + 1 + DIRSIZ + 1 > sizeof buf){
      printf("ls: path too long\n");
      break;
    }
    strcpy(buf, path);
    p = buf+strlen(buf);
    *p++ = '/';
    while(read(fd, &de, sizeof(de)) == sizeof(de)){
      if(de.inum == 0)
        continue;
      memmove(p, de.name, DIRSIZ);
      p[DIRSIZ] = 0;
#if SECURITY
      int result = longfmt ? pathstat(buf, &st) : stat(buf, &st);
#else
      int result = stat(buf, &st);
#endif
      if(result < 0){
        printf("ls: cannot stat %s\n", buf);
        continue;
      }
#if SECURITY
      if(longfmt){
        printlong(buf, &st);
        continue;
      }
#endif
      printf("%s %d %d %d\n", fmtname(buf), st.type, st.ino, (int) st.size);
    }
    break;
  }
  close(fd);
}

int
main(int argc, char *argv[])
{
  int first = 1, longfmt = 0;
#if SECURITY
  if(argc > 1 && strcmp(argv[1], "-l") == 0){
    longfmt = 1;
    first++;
  }
#endif

  if(argc == first)
    ls(".", longfmt);
  for(int i = first; i < argc; i++)
    ls(argv[i], longfmt);
  exit(0);
}
