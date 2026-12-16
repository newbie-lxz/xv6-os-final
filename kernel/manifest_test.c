#include "manifest.h"
#include "riscv.h"
#include "defs.h"

void
manifest_selftest(void)
{
  static const char hex[] = "0123456789abcdef";
  uint count = manifest_count();

  printf("Trusted Manifest Self Test\n");
  printf("manifest: count=%d\n", count);
  for(uint i = 0; i < count; i++){
    const struct manifest_entry *entry = manifest_at(i);
    if(entry == 0 || manifest_find(entry->path) != entry)
      panic("manifest index and exact lookup disagree");
    if(manifest_find(entry->path + 1) != 0)
      panic("manifest accepted a basename");
    char digest[2 * SHA256_DIGEST_SIZE + 1];
    for(int j = 0; j < SHA256_DIGEST_SIZE; j++){
      digest[2*j] = hex[entry->digest[j] >> 4];
      digest[2*j + 1] = hex[entry->digest[j] & 0xf];
    }
    digest[sizeof(digest) - 1] = '\0';
    printf("manifest: %s size=%lu boot=%d sha256=%s\n",
           entry->path, entry->size, entry->boot, digest);
  }
  if(manifest_find(0) != 0 || manifest_find("") != 0 ||
     manifest_find("/") != 0 || manifest_find("/nested/init") != 0)
    panic("manifest accepted an unknown path");
  printf("[PASS] Exact lookup and unknown paths\n");
  if(manifest_at(count) != 0 || manifest_at(~0U) != 0)
    panic("manifest accepted an out-of-range index");
  printf("[PASS] Index bounds\n");
}
