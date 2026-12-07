/* A small arena allocator for the game's Lua heap on the CYD.
 *
 * Why: with the system allocator the game's Lua heap (~185 KB, thousands of small
 * blocks) and the rest of the firmware interleave, so after the load only 3 KB of the
 * 80 KB free heap is contiguous and a 4 KB table fails. Serving Lua from dedicated
 * arenas keeps its blocks together and lets them coalesce.
 *
 * Arenas are split by block size so a burst of small strings cannot chop the space a big
 * table needs: <=1 KiB in the 8 KiB arenas, <=2 KiB in the 32 KiB one, <=8 KiB in the
 * 64 KiB one and the rest in the 96 KiB one. Under pressure any larger class is a fallback.
 *
 * Blocks: [size|free : 4 bytes][payload : size bytes][size : 4 bytes footer], so a
 * block can merge with its neighbour on either side. 8 bytes of overhead per block.
 * Payloads are 4-byte aligned, which is enough for this Lua (no doubles).
 */
#include "pool.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define POOL_MAX_ARENAS 32
#define HDR 4u
#define FTR 4u
#define MIN_PAYLOAD 16u
#define ALIGN 4u
#define SMALL_LIMIT 1024u

typedef struct {
  char *base;
  size_t size;
  int kind;   /* 0: <=1K, 1: <=2K, 2: <=8K, 3: >8K */
} arena_t;

static arena_t arenas[POOL_MAX_ARENAS];
static int narenas;
static size_t total_bytes, used_bytes;

static inline uint32_t blk_size(uint32_t h) { return h >> 1; }
static inline int blk_free(uint32_t h) { return (int)(h & 1u); }
static inline uint32_t make_hdr(uint32_t size, int free) { return (size << 1) | (uint32_t)(free ? 1 : 0); }

static char *block_payload(char *block) { return block + HDR; }
static char *next_block(char *block) { return block + HDR + blk_size(*(uint32_t *)block) + FTR; }

size_t pool_free_bytes(void) { return total_bytes - used_bytes; }
size_t pool_total_bytes(void) { return total_bytes; }
int pool_arenas(void) { return narenas; }
size_t pool_arena_size(int i) { return (i >= 0 && i < narenas) ? arenas[i].size : 0; }

size_t pool_largest_free(void) {
  size_t best = 0;
  for (int i = 0; i < narenas; i++) {
    char *block = arenas[i].base;
    char *end = arenas[i].base + arenas[i].size;
    while (block + HDR + FTR <= end) {
      uint32_t h = *(uint32_t *)block;
      uint32_t size = blk_size(h);
      if (blk_free(h) && size > best) best = size;
      if (size == 0) break;
      block = next_block(block);
    }
  }
  return best;
}

static void arena_add(void *p, size_t size, int kind) {
  char *base = (char *)p;
  uint32_t payload = (uint32_t)(size - HDR - FTR);
  *(uint32_t *)base = make_hdr(payload, 1);
  *(uint32_t *)(base + HDR + payload) = payload;
  arenas[narenas].base = base;
  arenas[narenas].size = size;
  arenas[narenas].kind = kind;
  narenas++;
  total_bytes += size;
}

void pool_init(size_t target) {
  static const size_t big[] = {96u << 10, 64u << 10, 48u << 10, 32u << 10};
  narenas = 0;
  total_bytes = used_bytes = 0;
  for (size_t i = 0; i < sizeof(big) / sizeof(big[0]) && total_bytes < target; i++) {
    void *p = malloc(big[i]);
    if (p) arena_add(p, big[i], big[i] >= (96u << 10) ? 3 : big[i] >= (48u << 10) ? 2 : 0);
  }
  while (total_bytes < target) {                 /* the rest in 8 KB pieces */
    void *p = malloc(8u << 10);
    if (!p) break;
    arena_add(p, 8u << 10, 0);
  }
}

static arena_t *arena_of(void *payload) {
  char *p = (char *)payload;
  for (int i = 0; i < narenas; i++)
    if (p >= arenas[i].base && p < arenas[i].base + arenas[i].size) return &arenas[i];
  return NULL;
}

int pool_owns(const void *payload) { return payload && arena_of((void *)payload) != NULL; }

static void coalesce_forward(char *block) {
  arena_t *a = arena_of(block_payload(block));
  if (!a) return;
  char *end = a->base + a->size;
  for (;;) {
    char *nb = next_block(block);
    uint32_t h = *(uint32_t *)block;
    if (nb + HDR + FTR > end) break;
    if (!blk_free(*(uint32_t *)nb)) break;
    {
      uint32_t nsize = blk_size(*(uint32_t *)nb);
      uint32_t size = blk_size(h) + HDR + nsize + FTR;
      *(uint32_t *)block = make_hdr(size, 1);
      *(uint32_t *)(block_payload(block) + size) = size;
    }
  }
}

static void coalesce_backward(char *block) {
  arena_t *a = arena_of(block_payload(block));
  char *prev_ftr;
  if (!a) return;
  prev_ftr = block - FTR;
  if (prev_ftr < a->base + HDR) return;
  {
    uint32_t psize = *(uint32_t *)prev_ftr;
    char *ph = block - FTR - psize - HDR;
    if (ph < a->base) return;
    if (blk_free(*(uint32_t *)ph)) {
      uint32_t size = blk_size(*(uint32_t *)ph) + HDR + blk_size(*(uint32_t *)block) + FTR;
      *(uint32_t *)ph = make_hdr(size, 1);
      *(uint32_t *)(block_payload(ph) + size) = size;
    }
  }
}

static void *alloc_in(int kind, size_t need) {
  for (int i = 0; i < narenas; i++) {
    char *block, *end;
    if (arenas[i].kind != kind) continue;
    block = arenas[i].base;
    end = arenas[i].base + arenas[i].size;
    while (block + HDR + FTR <= end) {
      uint32_t h = *(uint32_t *)block;
      uint32_t size = blk_size(h);
      if (blk_free(h) && size >= need) {
        if (size >= need + HDR + FTR + MIN_PAYLOAD) {
          uint32_t rest = size - (uint32_t)need - HDR - FTR;
          char *nb = block + HDR + need + FTR;
          *(uint32_t *)nb = make_hdr(rest, 1);
          *(uint32_t *)(block_payload(nb) + rest) = rest;
          *(uint32_t *)block = make_hdr((uint32_t)need, 0);
          *(uint32_t *)(block_payload(block) + need) = (uint32_t)need;
          used_bytes += need + HDR + FTR;
        } else {
          *(uint32_t *)block = make_hdr(size, 0);
          used_bytes += size + HDR + FTR;
        }
        return block_payload(block);
      }
      if (size == 0) break;
      block = next_block(block);
    }
  }
  return NULL;
}

void *pool_malloc(size_t n) {
  size_t need = (n + ALIGN - 1) & ~(size_t)(ALIGN - 1);
  void *p;
  if (need < MIN_PAYLOAD) need = MIN_PAYLOAD;
  {
    int kind = need <= 1024 ? 0 : need <= 2048 ? 1 : need <= 8192 ? 2 : 3;
    p = alloc_in(kind, need);
    if (!p) {                                   /* under pressure, any larger arena will do */
      static const int order[] = {3, 2, 1, 0};
      for (int i = 0; i < 4 && !p; i++) if (order[i] != kind) p = alloc_in(order[i], need);
    }
  }
  return p;
}

void pool_free(void *payload) {
  char *block;
  uint32_t h;
  if (!payload) return;
  block = (char *)payload - HDR;
  h = *(uint32_t *)block;
  if (!blk_free(h)) {
    used_bytes -= blk_size(h) + HDR + FTR;
    *(uint32_t *)block = make_hdr(blk_size(h), 1);
    coalesce_forward(block);
    coalesce_backward(block);
  }
}

void *pool_realloc(void *payload, size_t n) {
  char *block;
  uint32_t h, size;
  size_t need;
  if (!payload) return pool_malloc(n);
  block = (char *)payload - HDR;
  h = *(uint32_t *)block;
  size = blk_size(h);
  need = (n + ALIGN - 1) & ~(size_t)(ALIGN - 1);
  if (need < MIN_PAYLOAD) need = MIN_PAYLOAD;
  if (need <= size) {
    if (size >= need + HDR + FTR + MIN_PAYLOAD) {
      uint32_t rest = size - (uint32_t)need - HDR - FTR;
      char *nb = block + HDR + need + FTR;
      *(uint32_t *)nb = make_hdr(rest, 1);
      *(uint32_t *)(block_payload(nb) + rest) = rest;
      *(uint32_t *)block = make_hdr((uint32_t)need, 0);
      *(uint32_t *)(block_payload(block) + need) = (uint32_t)need;
      used_bytes -= size - (uint32_t)need;
      coalesce_forward(nb);
    }
    return payload;
  }
  {
    void *p = pool_malloc(n);
    if (!p) return NULL;
    memcpy(p, payload, size < n ? size : n);
    pool_free(payload);
    return p;
  }
}
