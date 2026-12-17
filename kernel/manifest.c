#include "manifest.h"
#include "riscv.h"
#include "defs.h"

static const struct manifest_entry entries[] = {
#include "_manifest_entries.inc"
};

uint
manifest_count(void)
{
  return NELEM(entries);
}

const struct manifest_entry *
manifest_at(uint index)
{
  if(index >= manifest_count())
    return 0;
  return &entries[index];
}

const struct manifest_entry *
manifest_find(const char *path)
{
  if(path == 0)
    return 0;
  for(uint i = 0; i < manifest_count(); i++){
    const char *key = entries[i].path;
    if(strncmp(path, key, strlen(key) + 1) == 0)
      return &entries[i];
  }
  return 0;
}
