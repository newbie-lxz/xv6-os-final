struct schedinfo {
  int level;
  int cpu;
  uint ticks[MLFQ_LEVELS];
  uint boosts;
};
