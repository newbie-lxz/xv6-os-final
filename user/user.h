#define SBRK_ERROR ((char *)-1)

struct stat;

// system calls
int fork(void);
int exit(int) __attribute__((noreturn));
int wait(int*);
int pipe(int*);
int write(int, const void*, int);
int read(int, void*, int);
int close(int);
int kill(int);
int exec(const char*, char**);
int open(const char*, int);
int mknod(const char*, short, short);
int unlink(const char*);
int fstat(int fd, struct stat*);
int link(const char*, const char*);
int mkdir(const char*);
int chdir(const char*);
int dup(int);
int getpid(void);
char* sys_sbrk(int,int);
int pause(int);
int uptime(void);

struct sysinfo;
struct schedinfo;
int trace(uint64);
int interpose(uint64, const char*);
int sigalarm(int, void (*)(void));
int sigreturn(void);
int symlink(const char*, const char*);
uint64 pgpte(const void*);
int kpgtbl(int);
int rwlktest(void);
int cpupin(int);
int sysinfo(struct sysinfo*);
int pgaccess(const void*, int, void*);
int vmprint(void);
int backtrace(void);
int statistics(void);
int schedinfo(struct schedinfo*);
int setpriority(int);
struct identity;
int getidentity(struct identity*);
int dropidentity(int, int);
int chmod(const char*, int);
int chown(const char*, int, int);
int pathstat(const char*, struct stat*);
int setsandbox(int);
struct audit_entry;
struct audit_stats;
int auditread(uint64, struct audit_entry*);
int auditstat(struct audit_stats*);
int verify(const char*);
int ugetpid(void);
void* mmap(void*, int, int, int, int, int);
int munmap(void*, int);

// ulib.c
int stat(const char*, struct stat*);
char* strcpy(char*, const char*);
void *memmove(void*, const void*, int);
char* strchr(const char*, char c);
int strcmp(const char*, const char*);
char* gets(char*, int max);
uint strlen(const char*);
void* memset(void*, int, uint);
int atoi(const char*);
int parseid(const char*);
int memcmp(const void *, const void *, uint);
void *memcpy(void *, const void *, uint);
char* sbrk(int);
char* sbrklazy(int);

// printf.c
void fprintf(int, const char*, ...) __attribute__ ((format (printf, 2, 3)));
void printf(const char*, ...) __attribute__ ((format (printf, 1, 2)));

// umalloc.c
void* malloc(uint);
void free(void*);
int parsemask(const char*, uint64*);

#ifdef LAB_NET
int bind(uint16);
int unbind(uint16);
int send(uint16, uint32, uint16, char*, uint32);
int recv(uint16, uint32*, uint16*, char*, uint32);
#endif
