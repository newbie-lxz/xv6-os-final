#ifndef XV6_IDENTITY_H
#define XV6_IDENTITY_H

// Include types.h before this shared kernel/user ABI header.
struct identity {
  uint32 uid;
  uint32 gid;
};

#endif
