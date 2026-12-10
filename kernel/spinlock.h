// Mutual exclusion lock.
struct spinlock {
  uint locked;
  uint failed;       // unsuccessful atomic acquisitions       // Is the lock held?

  // For debugging:
  char *name;        // Name of lock.
  struct cpu *cpu;   // The cpu holding the lock.
};


// Low bits count readers. High bits represent active and queued writers.
struct rwspinlock {
  uint64 state;
};
