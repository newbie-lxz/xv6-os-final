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

// Collect children on the heap so depth costs neither stack nor open files.
struct pending {
  struct pending *next;
  char path[MAXPATH];
};

static int
find(char *root, const char *name, char **command, int nargs)
{
  struct pending *todo = malloc(sizeof(*todo));
  if(!todo || strlen(root) >= MAXPATH){
    fprintf(2, "find: cannot start at %s\n", root);
    if(todo)
      free(todo);
    return 1;
  }
  strcpy(todo->path, root);
  todo->next = 0;
  int failed = 0;
  while(todo){
    struct pending *item = todo;
    todo = item->next;
    char *path = item->path;
    struct stat st;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if(fd < 0 || fstat(fd, &st) < 0){
      fprintf(2, "find: cannot read %s\n", path);
      if(fd >= 0)
        close(fd);
      free(item);
      failed = 1;
      continue;
    }

    if(st.type == T_DIR){
      // Splice the children before the remaining siblings in directory order.
      struct pending **tail = &todo;
      struct dirent entry;
      int n = strlen(path), slash = n && path[n-1] != '/', got;
      while((got = read(fd, &entry, sizeof(entry))) == sizeof(entry)){
        if(!entry.inum)
          continue;
        char part[DIRSIZ+1];
        memmove(part, entry.name, DIRSIZ);
        part[DIRSIZ] = 0;
        if(!strcmp(part, ".") || !strcmp(part, ".."))
          continue;
        if(n + slash + strlen(part) >= MAXPATH){
          fprintf(2, "find: path too long under %s\n", path);
          failed = 1;
          continue;
        }
        struct pending *child = malloc(sizeof(*child));
        if(!child){
          fprintf(2, "find: out of memory\n");
          exit(1);
        }
        memmove(child->path, path, n);
        if(slash)
          child->path[n] = '/';
        strcpy(child->path + n + slash, part);
        child->next = *tail;
        *tail = child;
        tail = &child->next;
      }
      failed |= got != 0;
    }
    close(fd);
    char *base = path;
    for(char *c = path; *c; c++)
      if(*c == '/' && c[1])
        base = c + 1;
    if(!strcmp(base, name))
      failed |= match(path, command, nargs);
    free(item);
  }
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
