#ifndef XV6_SHA256_H
#define XV6_SHA256_H

#include "types.h"

#define SHA256_DIGEST_SIZE 32
#define SHA256_BLOCK_SIZE 64

struct sha256_ctx {
  uint32 state[8];
  uint64 bytes;
  uint8 block[SHA256_BLOCK_SIZE];
};

// 输入是内核缓冲区，len 以字节为单位。总长度必须小于 2^61 字节。
// len 为 0 时 data 可以为空。final 输出 32 字节，再次使用前须 init。
void sha256_init(struct sha256_ctx *ctx);
void sha256_update(struct sha256_ctx *ctx, const void *data, uint64 len);
void sha256_final(struct sha256_ctx *ctx, uint8 digest[SHA256_DIGEST_SIZE]);
void sha256(const void *data, uint64 len, uint8 digest[SHA256_DIGEST_SIZE]);

#endif
