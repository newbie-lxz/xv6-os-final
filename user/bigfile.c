#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "kernel/fs.h"
#include "user/user.h"

enum { BATCH = 16, EXPECTED_BLOCKS = 65803 };
static uint data[BATCH][BSIZE / sizeof(uint)];

int
main(int argc, char **argv)
{
  int verbose = argc == 2 && strcmp(argv[1], "-v") == 0;
  int fd = open("big.file", O_CREATE | O_WRONLY | O_TRUNC);
  if(fd < 0)
    exit(1);

  if(verbose)
    printf("writing bigfile (one dot per 100 blocks)\n");
  // Batch disk transactions, retaining a separate value for every block.
  for(int block = 0; block < EXPECTED_BLOCKS; ){
    int count = EXPECTED_BLOCKS - block;
    if(count > BATCH)
      count = BATCH;
    for(int i = 0; i < count; i++)
      data[i][0] = block + i;
    if(write(fd, data, count*BSIZE) != count*BSIZE){
      printf("bigfile: write failed at block %d\n", block);
      exit(1);
    }
    // A batch may cross a 100-block boundary without landing on it.
    if(verbose && (block + count) / 100 != block / 100)
      printf(".");
    block += count;
  }
  if(verbose)
    printf("\n");
  if(write(fd, data, BSIZE) >= 0 || close(fd) < 0){
    printf("bigfile: size limit failed\n");
    exit(1);
  }
  printf("wrote %d blocks\n", EXPECTED_BLOCKS);
  printf("reading bigfile\n");

  fd = open("big.file", O_RDONLY);
  if(fd < 0)
    exit(1);
  for(int block = 0; block < EXPECTED_BLOCKS; ){
    int count = EXPECTED_BLOCKS - block;
    if(count > BATCH)
      count = BATCH;
    if(read(fd, data, count*BSIZE) != count*BSIZE){
      printf("bigfile: read failed at block %d\n", block);
      exit(1);
    }
    for(int i = 0; i < count; i++)
      if(data[i][0] != block + i){
        printf("bigfile: wrong content at block %d\n", block + i);
        exit(1);
      }
    // A batch may cross a 100-block boundary without landing on it.
    if(verbose && (block + count) / 100 != block / 100)
      printf(".");
    block += count;
  }
  if(verbose)
    printf("\n");
  if(read(fd, data, BSIZE) != 0 || close(fd) < 0 || unlink("big.file") < 0){
    printf("bigfile: EOF or cleanup failed\n");
    exit(1);
  }
  // Recreate after unlink and cross the double-indirect boundary twice.
  // On the second pass O_TRUNC must discard all previous mappings.
  for(int pass = 0; pass < 2; pass++){
    fd = open("big.file", O_CREATE | O_RDWR | O_TRUNC);
    struct stat st;
    if(fd < 0 || fstat(fd, &st) < 0 || st.size != 0)
      exit(1);
    memset(data, pass + 1, sizeof(data));
    for(int block = 0; block < NDIRECT + NINDIRECT + 1; block += BATCH)
      if(write(fd, data, sizeof(data)) != sizeof(data))
        exit(1);
    close(fd);
    fd = open("big.file", O_RDONLY);
    if(fd < 0)
      exit(1);
    for(int block = 0; block < NDIRECT + NINDIRECT + 1; block += BATCH){
      memset(data, 0, sizeof(data));
      if(read(fd, data, sizeof(data)) != sizeof(data) ||
         data[BATCH-1][0] != (pass+1) * 0x01010101U)
        exit(1);
    }
    close(fd);
  }
  if(unlink("big.file") < 0)
    exit(1);
  printf("bigfile recreate and truncate: OK\n");
  printf("bigfile done; ok\n");
  exit(0);
}
