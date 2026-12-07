/* Code-in-flash loader for the EdgeTX Lua 5.3.6 dump (see src\lua_loader.c). */
#ifndef LUA_LOADER_H
#define LUA_LOADER_H

#include <stddef.h>

struct lua_State;

#ifdef __cplusplus
extern "C" {
#endif

/* Undump a chunk whose instruction arrays live in `code` (built by tools\build_game.py).
 * On success pushes the closure on the stack and returns LUA_OK. On error returns the
 * Lua status with the message on the stack, like luaL_loadbufferx. The caller must have
 * installed an error handler or be inside a protected call. */
int lua_load_flash_chunk(struct lua_State *L, const void *dump, size_t dlen, const char *name,
                         const void *code, size_t clen);

#ifdef __cplusplus
}
#endif

#endif
