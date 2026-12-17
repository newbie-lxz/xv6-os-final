#ifndef XV6_ACCESS_H
#define XV6_ACCESS_H

#define ACC_R 4
#define ACC_W 2
#define ACC_X 1

struct inode;
#if SECURITY
// Caller holds the inode sleep lock. Check all requested rights together.
int inode_access(struct inode *ip, int rights);
#else
#define inode_access(ip, rights) 1
#endif

#endif
