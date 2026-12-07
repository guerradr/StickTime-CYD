/* Arena allocator for the game's Lua heap (see src\pool.c). */
#ifndef POOL_H
#define POOL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void pool_init(size_t target);
void *pool_malloc(size_t n);
void pool_free(void *p);
void *pool_realloc(void *p, size_t n);
int pool_owns(const void *p);
size_t pool_free_bytes(void);
size_t pool_largest_free(void);
int pool_arenas(void);
size_t pool_arena_size(int i);
size_t pool_total_bytes(void);

#ifdef __cplusplus
}
#endif

#endif
