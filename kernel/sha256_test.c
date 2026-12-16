#include "sha256.h"
#include "riscv.h"
#include "defs.h"

// 所有期望摘要均用独立的 Python hashlib 核对，见 TASK5.md R005。
static const char abc_digest[] =
  "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
static const char multi_message[] =
  "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
static const char multi_digest[] =
  "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
static const char incremental_digest[] =
  "54acfbfedc4d8da40f76f275e1a98f10af8ef1fb9fb39e5a67a00aabcbe6597c";

static void
check_digest(const char *name, const uint8 digest[SHA256_DIGEST_SIZE],
             const char *expected)
{
  static const char hex[] = "0123456789abcdef";
  char actual[2 * SHA256_DIGEST_SIZE + 1];

  for(int i = 0; i < SHA256_DIGEST_SIZE; i++){
    actual[2*i] = hex[digest[i] >> 4];
    actual[2*i + 1] = hex[digest[i] & 0xf];
  }
  actual[sizeof(actual) - 1] = '\0';
  if(strncmp(actual, expected, sizeof(actual)) != 0){
    printf("[FAIL] %s\nexpected %s\nactual   %s\n", name, expected, actual);
    panic("SHA-256 self test failed");
  }
}

static void
check_message(const char *name, const void *data, uint64 len, const char *expected)
{
  uint8 digest[SHA256_DIGEST_SIZE];

  sha256(data, len, digest);
  check_digest(name, digest, expected);
}

static void
test_padding(void)
{
  static const struct {
    uint len;
    const char *digest;
  } cases[] = {
    {55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"},
    {56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"},
    {63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34"},
    {64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"},
    {65, "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0"},
  };
  uint8 data[65];

  memset(data, 'a', sizeof(data));
  for(int i = 0; i < NELEM(cases); i++){
    uint8 digest[SHA256_DIGEST_SIZE];
    sha256(data, cases[i].len, digest);
    char name[] = "Padding boundary 00";
    name[sizeof(name) - 3] = '0' + cases[i].len / 10;
    name[sizeof(name) - 2] = '0' + cases[i].len % 10;
    check_digest(name, digest, cases[i].digest);
  }
}

static void
test_incremental(void)
{
  static const uint widths[] = {1, 7, 64, 129};
  uint8 storage[258] __attribute__((aligned(4)));
  uint8 *data = storage + 1;
  uint len = sizeof(storage) - 1;
  struct sha256_ctx ctx;
  uint8 digest[SHA256_DIGEST_SIZE];

  for(uint i = 0; i < len; i++)
    data[i] = (uint8)i;
  check_message("Incremental hashing (one shot)", data, len, incremental_digest);
  for(int i = 0; i < NELEM(widths); i++){
    sha256_init(&ctx);
    sha256_update(&ctx, 0, 0);
    for(uint pos = 0; pos < len; pos += widths[i]){
      uint count = len - pos;
      if(count > widths[i])
        count = widths[i];
      sha256_update(&ctx, data + pos, count);
    }
    sha256_final(&ctx, digest);
    check_digest("Incremental hashing (chunks)", digest, incremental_digest);
  }
}

static void
test_independent(void)
{
  struct sha256_ctx first, second;
  uint8 digest[SHA256_DIGEST_SIZE];

  // 在两个上下文之间交替写入，并在第二个上下文完成前结束第一个。
  sha256_init(&first);
  sha256_init(&second);
  sha256_update(&first, "a", 1);
  sha256_update(&second, multi_message, 17);
  sha256_update(&first, "bc", 2);
  sha256_final(&first, digest);
  check_digest("Independent contexts (first)", digest, abc_digest);
  sha256_update(&second, multi_message + 17, sizeof(multi_message) - 1 - 17);
  sha256_final(&second, digest);
  check_digest("Independent contexts (second)", digest, multi_digest);
}

static void
test_million_a(void)
{
  struct sha256_ctx ctx;
  uint8 data[250], digest[SHA256_DIGEST_SIZE];

  // 重复送入同一小块，避免为百万字节输入分配存储。
  memset(data, 'a', sizeof(data));
  sha256_init(&ctx);
  for(int i = 0; i < 1000000 / sizeof(data); i++)
    sha256_update(&ctx, data, sizeof(data));
  sha256_final(&ctx, digest);
  check_digest("Million a", digest,
               "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

void
sha256_selftest(void)
{
  static const uint8 binary[] = {
    0x00, 0x80, 0xff, 0x01, 0x00, 0x7f, 0xa5, 0x0d, 0x0a, 0xfe, 0x55,
  };
  static const char multi_long[] =
    "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
    "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";

  printf("SHA-256 Self Test\n");
  check_message("Empty input", 0, 0,
                "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  printf("[PASS] Empty input\n");
  check_message("abc", "abc", 3, abc_digest);
  printf("[PASS] abc\n");
  check_message("Multi-block (56 bytes)", multi_message, sizeof(multi_message) - 1,
                multi_digest);
  check_message("Multi-block (112 bytes)", multi_long, sizeof(multi_long) - 1,
                "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
  printf("[PASS] Multi-block\n");
  test_padding();
  printf("[PASS] Padding boundary\n");
  check_message("Binary input", binary, sizeof(binary),
                "9727eced5a624ffbaa70afa695eed71f13aeb2240e555468ff3a1450b3c6f178");
  printf("[PASS] Binary input\n");
  test_incremental();
  printf("[PASS] Incremental hashing\n");
  test_independent();
  printf("[PASS] Independent contexts\n");
  test_million_a();
  printf("[PASS] Million a\n");
  printf("ALL SHA256 TESTS PASSED\n");
}
