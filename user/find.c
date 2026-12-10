#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/fs.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "user/user.h"

static int
match(char *path, char **command, int nargs)
{
  if(nargs == 0){
    printf("%s\n", path);
    return 0;
  }
  int child = fork(), status;
  if(child < 0)
    return 1;
  if(child == 0){
    char *args[MAXARG];
    for(int i = 0; i < nargs; i++)
      args[i] = command[i];
    args[nargs] = path;
    args[nargs+1] = 0;
    exec(args[0], args);
    fprintf(2, "find: cannot exec %s\n", args[0]);
    exit(1);
  }
  return wait(&status) != child || status != 0;
}

static int
find(char *path, const char *name, char **command, int nargs)
{
  struct stat st;
  struct dirent entry;
  int fd = open(path, O_RDONLY | O_NOFOLLOW), failed = 0;
  if(fd < 0 || fstat(fd, &st) < 0){
    fprintf(2, "find: cannot read %s\n", path);
    if(fd >= 0)
      close(fd);
    return 1;
  }

  char *base = path;
  for(char *c = path; *c; c++)
    if(*c == '/' && c[1])
      base = c + 1;
  if(strcmp(base, name) == 0)
    failed = match(path, command, nargs);

  if(st.type == T_DIR){
    char child[MAXPATH], entryname[DIRSIZ+1];
    int n = strlen(path), got;
    if(n + DIRSIZ + 2 > sizeof(child)){
      fprintf(2, "find: path too long: %s\n", path);
      close(fd);
      return 1;
    }
    strcpy(child, path);
    if(n && child[n-1] != '/')
      child[n++] = '/';
    while((got = read(fd, &entry, sizeof(entry))) == sizeof(entry)){
      if(entry.inum == 0)
        continue;
      memmove(entryname, entry.name, DIRSIZ);
      entryname[DIRSIZ] = 0;
      if(strcmp(entryname, ".") == 0 || strcmp(entryname, "..") == 0)
        continue;
      strcpy(child + n, entryname);
      failed |= find(child, name, command, nargs);
    }
    failed |= got != 0;
  }
  close(fd);
  return failed;
}

int
main(int argc, char **argv)
{
  if(argc != 3 && (argc < 5 || argc - 2 > MAXARG || strcmp(argv[3], "-exec"))){
    fprintf(2, "usage: find path name [-exec command [args...]]\n");
    exit(1);
  }
  exit(find(argv[1], argv[2], argv + (argc == 3 ? 3 : 4), argc == 3 ? 0 : argc - 4));
}
