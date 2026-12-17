#include "sha256.h"
#include "riscv.h"
#include "defs.h"

// 轮常量见 FIPS 180-4 §4.2.2。
static const uint32 round_constant[64] = {
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
  0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
  0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
  0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
  0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
  0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
  0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
  0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
  0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32
rotr(uint32 word, unsigned int shift)
{
  // 本算法使用的移位量均在 1 到 31 之间。
  return (word >> shift) | (word << (32 - shift));
}

static void
sha256_compress(struct sha256_ctx *ctx, const uint8 block[SHA256_BLOCK_SIZE])
{
  uint32 w[64];

  // 逐字节读取大端字，允许输入缓冲区未对齐。
  for(int i = 0; i < 16; i++){
    const uint8 *p = block + 4*i;
    w[i] = ((uint32)p[0] << 24) | ((uint32)p[1] << 16) |
           ((uint32)p[2] << 8) | (uint32)p[3];
  }
  for(int i = 16; i < 64; i++){
    uint32 x = w[i - 15], y = w[i - 2];
    uint32 s0 = rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3);
    uint32 s1 = rotr(y, 17) ^ rotr(y, 19) ^ (y >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  uint32 a = ctx->state[0], b = ctx->state[1];
  uint32 c = ctx->state[2], d = ctx->state[3];
  uint32 e = ctx->state[4], f = ctx->state[5];
  uint32 g = ctx->state[6], h = ctx->state[7];

  // uint32 加法自动按 2^32 取模。每块执行 64 轮后累加到链值。
  for(int i = 0; i < 64; i++){
    uint32 s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    uint32 ch = (e & f) ^ (~e & g);
    uint32 t1 = h + s1 + ch + round_constant[i] + w[i];
    uint32 s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    uint32 maj = (a & b) ^ (a & c) ^ (b & c);
    uint32 t2 = s0 + maj;
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }

  ctx->state[0] += a;
  ctx->state[1] += b;
  ctx->state[2] += c;
  ctx->state[3] += d;
  ctx->state[4] += e;
  ctx->state[5] += f;
  ctx->state[6] += g;
  ctx->state[7] += h;
}

void
sha256_init(struct sha256_ctx *ctx)
{
  static const uint32 initial[8] = {
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
  };
  memmove(ctx->state, initial, sizeof(initial));
  ctx->bytes = 0;
}

void
sha256_update(struct sha256_ctx *ctx, const void *data, uint64 len)
{
  if(len == 0)
    return;

  const uint8 *p = data;
  uint used = ctx->bytes % SHA256_BLOCK_SIZE;
  ctx->bytes += len;

  // 先补齐上一段留下的尾块，随后直接压缩输入中的完整块。
  if(used != 0){
    uint take = SHA256_BLOCK_SIZE - used;
    if(len < take){
      memmove(ctx->block + used, p, len);
      return;
    }
    memmove(ctx->block + used, p, take);
    sha256_compress(ctx, ctx->block);
    p += take;
    len -= take;
  }
  while(len >= SHA256_BLOCK_SIZE){
    sha256_compress(ctx, p);
    p += SHA256_BLOCK_SIZE;
    len -= SHA256_BLOCK_SIZE;
  }
  if(len != 0)
    memmove(ctx->block, p, len);
}

void
sha256_final(struct sha256_ctx *ctx, uint8 digest[SHA256_DIGEST_SIZE])
{
  uint used = ctx->bytes % SHA256_BLOCK_SIZE;
  uint64 bits = ctx->bytes << 3;

  // 追加 0x80 和零，最后 8 字节写入原始消息的大端位长度。
  // 若当前块放不下位长度，就先压缩一次，再使用一个填充块。
  ctx->block[used++] = 0x80;
  if(used > SHA256_BLOCK_SIZE - 8){
    memset(ctx->block + used, 0, SHA256_BLOCK_SIZE - used);
    sha256_compress(ctx, ctx->block);
    used = 0;
  }
  memset(ctx->block + used, 0, SHA256_BLOCK_SIZE - 8 - used);
  for(int i = SHA256_BLOCK_SIZE - 1; i >= SHA256_BLOCK_SIZE - 8; i--){
    ctx->block[i] = (uint8)bits;
    bits >>= 8;
  }
  sha256_compress(ctx, ctx->block);

  for(int i = 0; i < 8; i++){
    uint32 word = ctx->state[i];
    digest[4*i] = (uint8)(word >> 24);
    digest[4*i + 1] = (uint8)(word >> 16);
    digest[4*i + 2] = (uint8)(word >> 8);
    digest[4*i + 3] = (uint8)word;
  }
}

void
sha256(const void *data, uint64 len, uint8 digest[SHA256_DIGEST_SIZE])
{
  struct sha256_ctx ctx;

  sha256_init(&ctx);
  sha256_update(&ctx, data, len);
  sha256_final(&ctx, digest);
}
