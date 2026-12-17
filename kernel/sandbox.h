#ifndef XV6_SANDBOX_H
#define XV6_SANDBOX_H

enum sandbox_policy {
  SANDBOX_NOFORK = 1,
  SANDBOX_READONLY,
  SANDBOX_RESTRICTED,
};

#endif
