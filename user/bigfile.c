#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "kernel/fs.h"
#include "user/user.h"

enum { BATCH = 16, EXPECTED_BLOCKS = 65803 };
static uint data[BATCH][BSIZE / sizeof(uint)];

int
main(void)
{
  int fd = open("big.file", O_CREATE | O_WRONLY | O_TRUNC);
  if(fd < 0)
    exit(1);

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
    block += count;
  }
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
    block += count;
  }
  if(read(fd, data, BSIZE) != 0 || close(fd) < 0 || unlink("big.file") < 0){
    printf("bigfile: EOF or cleanup failed\n");
    exit(1);
  }
  printf("bigfile done; ok\n");
  exit(0);
}
