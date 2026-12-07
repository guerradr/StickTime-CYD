/* Loader for the CYD: like lib\lua53\lundump.c, but the instruction arrays are not
 * copied out of the dump. Each Proto points into a separate, 4-byte-aligned code blob
 * in flash (data\sticktime-code.bin, built by tools\build_game.py), and the dump's own
 * copy of the code is skipped.
 *
 * The dump is the EdgeTX variant of Lua 5.3.6 this project compiles: one-byte string
 * lengths (0 = NULL, 0xFF then a 4-byte size), a leading sizeupvalues byte, and 32-bit
 * line info. Everything else follows lundump.c.
 *
 * Built on stock lundump.c (Lua 5.3.6, (c) Lua.org, PUC-Rio), GPL-2.0 like the rest.
 */
#define lundump_c
#define LUA_CORE

#include "lprefix.h"

#include <stdint.h>
#include <string.h>

#include "lua.h"

#include "ldebug.h"
#include "ldo.h"
#include "lfunc.h"
#include "lgc.h"
#include "lmem.h"
#include "lobject.h"
#include "lstate.h"
#include "lstring.h"
#include "ltable.h"
#include "lundump.h"
#include "lzio.h"

#include "lua_loader.h"

#if !defined(luai_verifycode)
#define luai_verifycode(L,b,f)  /* empty */
#endif

typedef struct {
  lua_State *L;
  ZIO *Z;
  const char *name;
  const char *code;      /* aligned instruction blob in flash */
  size_t code_len;
  size_t code_off;
} LoadState;

static l_noret error(LoadState *S, const char *why) {
  luaO_pushfstring(S->L, "%s: %s precompiled chunk", S->name, why);
  luaD_throw(S->L, LUA_ERRSYNTAX);
}

#define LoadVector(S,b,n)	LoadBlock(S,(b),(n)*sizeof((b)[0]))

static void LoadBlock (LoadState *S, void *b, size_t size) {
  if (luaZ_read(S->Z, b, size) != 0)
    error(S, "truncated");
}

/* advance over bytes in the dump without keeping them */
static void LoadSkip (LoadState *S, size_t size) {
  char buff[64];
  while (size > 0) {
    size_t n = size < sizeof buff ? size : sizeof buff;
    LoadBlock(S, buff, n);
    size -= n;
  }
}

#define LoadVar(S,x)		LoadVector(S,&x,1)

static lu_byte LoadByte (LoadState *S) {
  lu_byte x;
  LoadVar(S, x);
  return x;
}

static int LoadInt (LoadState *S) {
  int x;
  LoadVar(S, x);
  return x;
}

static lua_Number LoadNumber (LoadState *S) {
  lua_Number x;
  LoadVar(S, x);
  return x;
}

static lua_Integer LoadInteger (LoadState *S) {
  lua_Integer x;
  LoadVar(S, x);
  return x;
}

static TString *LoadString (LoadState *S, Proto *p) {
  lua_State *L = S->L;
  size_t size = LoadByte(S);
  TString *ts;
  if (size == 0xFF)
    LoadVar(S, size);
  if (size == 0)
    return NULL;
  else if (--size <= LUAI_MAXSHORTLEN) {  /* short string? */
    char buff[LUAI_MAXSHORTLEN];
    LoadVector(S, buff, size);
    ts = luaS_newlstr(L, buff, size);
  }
  else {  /* long string */
    ts = luaS_createlngstrobj(L, size);
    setsvalue2s(L, L->top, ts);  /* anchor it ('loadVector' can GC) */
    luaD_inctop(L);
    LoadVector(S, getstr(ts), size);  /* load directly in final place */
    L->top--;  /* pop string */
  }
  luaC_objbarrier(L, p, ts);
  return ts;
}

/* The difference from stock: the code stays in the blob, the dump's copy is skipped.
 * n*4 bytes always keeps the next array 4-byte aligned, which is why the builder can
 * concatenate them and the dump's own (mis)alignment never matters. */
static void LoadCode (LoadState *S, Proto *f) {
  int n = LoadInt(S);
  size_t bytes = (size_t)n * sizeof(Instruction);
  if (n < 0 || bytes > S->code_len - S->code_off)
    error(S, "flash code blob truncated");
  f->code = (Instruction *)(S->code + S->code_off);
  f->sizecode = n;
  S->code_off += bytes;
  LoadSkip(S, bytes);
}

static void LoadFunction(LoadState *S, Proto *f, TString *psource);

static void LoadConstants (LoadState *S, Proto *f) {
  int i;
  int n = LoadInt(S);
  f->k = luaM_newvector(S->L, n, TValue);
  f->sizek = n;
  for (i = 0; i < n; i++)
    setnilvalue(&f->k[i]);
  for (i = 0; i < n; i++) {
    TValue *o = &f->k[i];
    int t = LoadByte(S);
    switch (t) {
    case LUA_TNIL:
      setnilvalue(o);
      break;
    case LUA_TBOOLEAN:
      setbvalue(o, LoadByte(S));
      break;
    case LUA_TNUMFLT:
      setfltvalue(o, LoadNumber(S));
      break;
    case LUA_TNUMINT:
      setivalue(o, LoadInteger(S));
      break;
    case LUA_TSHRSTR:
    case LUA_TLNGSTR:
      setsvalue2n(S->L, o, LoadString(S, f));
      break;
    default:
      lua_assert(0);
    }
  }
}

static void LoadProtos (LoadState *S, Proto *f) {
  int i;
  int n = LoadInt(S);
  f->p = luaM_newvector(S->L, n, Proto *);
  f->sizep = n;
  for (i = 0; i < n; i++)
    f->p[i] = NULL;
  for (i = 0; i < n; i++) {
    f->p[i] = luaF_newproto(S->L);
    luaC_objbarrier(S->L, f, f->p[i]);
    LoadFunction(S, f->p[i], f->source);
  }
}

static void LoadUpvalues (LoadState *S, Proto *f) {
  int i, n;
  n = LoadInt(S);
  f->upvalues = luaM_newvector(S->L, n, Upvaldesc);
  f->sizeupvalues = n;
  for (i = 0; i < n; i++)
    f->upvalues[i].name = NULL;
  for (i = 0; i < n; i++) {
    f->upvalues[i].instack = LoadByte(S);
    f->upvalues[i].idx = LoadByte(S);
  }
}

static void LoadDebug (LoadState *S, Proto *f) {
  int i, n;
  n = LoadInt(S);
  f->lineinfo = luaM_newvector(S->L, n, int);
  f->sizelineinfo = n;
  LoadVector(S, f->lineinfo, n);
  n = LoadInt(S);
  f->locvars = luaM_newvector(S->L, n, LocVar);
  f->sizelocvars = n;
  for (i = 0; i < n; i++)
    f->locvars[i].varname = NULL;
  for (i = 0; i < n; i++) {
    f->locvars[i].varname = LoadString(S, f);
    f->locvars[i].startpc = LoadInt(S);
    f->locvars[i].endpc = LoadInt(S);
  }
  n = LoadInt(S);
  for (i = 0; i < n; i++)
    f->upvalues[i].name = LoadString(S, f);
}

static void LoadFunction (LoadState *S, Proto *f, TString *psource) {
  f->source = LoadString(S, f);
  if (f->source == NULL)  /* no source in dump? */
    f->source = psource;  /* reuse parent's source */
  f->linedefined = LoadInt(S);
  f->lastlinedefined = LoadInt(S);
  f->numparams = LoadByte(S);
  f->is_vararg = LoadByte(S);
  f->maxstacksize = LoadByte(S);
  LoadCode(S, f);
  LoadConstants(S, f);
  LoadUpvalues(S, f);
  LoadProtos(S, f);
  LoadDebug(S, f);
}

static void checkliteral (LoadState *S, const char *s, const char *msg) {
  char buff[sizeof(LUA_SIGNATURE) + sizeof(LUAC_DATA)];
  size_t len = strlen(s);
  LoadVector(S, buff, len);
  if (memcmp(s, buff, len) != 0)
    error(S, msg);
}

static void fchecksize (LoadState *S, size_t size, const char *tname) {
  if (LoadByte(S) != size)
    error(S, luaO_pushfstring(S->L, "%s size mismatch in", tname));
}

#define checksize(S,t)	fchecksize(S,sizeof(t),#t)

static void checkHeader (LoadState *S) {
  checkliteral(S, LUA_SIGNATURE + 1, "not a");
  if (LoadByte(S) != LUAC_VERSION)
    error(S, "version mismatch in");
  if (LoadByte(S) != LUAC_FORMAT)
    error(S, "format mismatch in");
  checkliteral(S, LUAC_DATA, "corrupted");
  checksize(S, int);
  checksize(S, size_t);
  checksize(S, Instruction);
  checksize(S, lua_Integer);
  checksize(S, lua_Number);
  if (LoadInteger(S) != LUAC_INT)
    error(S, "endianness mismatch in");
  if (LoadNumber(S) != LUAC_NUM)
    error(S, "float format mismatch in");
}

static LClosure *luaU_undump_flash (lua_State *L, ZIO *Z, const char *name,
                                   const char *code, size_t code_len) {
  LoadState S;
  LClosure *cl;
  if (*name == '@' || *name == '=')
    S.name = name + 1;
  else if (*name == LUA_SIGNATURE[0])
    S.name = "binary string";
  else
    S.name = name;
  S.L = L;
  S.Z = Z;
  S.code = code;
  S.code_len = code_len;
  S.code_off = 0;
  checkHeader(&S);
  cl = luaF_newLclosure(L, LoadByte(&S));
  setclLvalue(L, L->top, cl);
  luaD_inctop(L);
  cl->p = luaF_newproto(L);
  luaC_objbarrier(L, cl, cl->p);
  LoadFunction(&S, cl->p, NULL);
  lua_assert(cl->nupvalues == cl->p->sizeupvalues);
  luai_verifycode(L, buff, cl->p);
  return cl;
}

/* ---------------------------------------------------------------- public API */

typedef struct {
  const char *data;
  size_t len;
} MemReader;

static const char *mem_reader (lua_State *L, void *ud, size_t *size) {
  MemReader *r = (MemReader *)ud;
  (void)L;
  if (r->len == 0) {
    *size = 0;
    return NULL;
  }
  *size = r->len;
  r->len = 0;
  return r->data;
}

typedef struct {
  ZIO z;
  const char *code;
  size_t code_len;
  const char *name;
} FlashUndump;

static void undump_body (lua_State *L, void *ud) {
  FlashUndump *u = (FlashUndump *)ud;
  LClosure *cl = luaU_undump_flash(L, &u->z, u->name, u->code, u->code_len);
  luaF_initupvals(L, cl);   /* f_parser does this after a normal undump */
}

int lua_load_flash_chunk (lua_State *L, const void *dump, size_t dlen, const char *name,
                          const void *code, size_t clen) {
  MemReader r;
  FlashUndump u;
  uintptr_t base, aligned;
  size_t skip;

  if (!L || !dump || dlen < 1 || !code) return LUA_ERRSYNTAX;
  /* f_parser() consumes the signature's first byte before luaU_undump runs */
  if (((const unsigned char *)dump)[0] != (unsigned char)LUA_SIGNATURE[0]) return LUA_ERRSYNTAX;

  /* the embedded symbol is not guaranteed to be 4-aligned; raise it, the arrays inside
   * are aligned relative to the start of the blob */
  base = (uintptr_t)code;
  aligned = (base + 3u) & ~(uintptr_t)3u;
  skip = (size_t)(aligned - base);
  if (clen <= skip) return LUA_ERRSYNTAX;

  r.data = (const char *)dump + 1;
  r.len = dlen - 1;
  luaZ_init(L, &u.z, mem_reader, &r);
  u.code = (const char *)aligned;
  u.code_len = clen - skip;
  u.name = name ? name : "?";

  int status = luaD_pcall(L, undump_body, &u, savestack(L, L->top), 0);
  if (status == LUA_OK) {
    /* lua_load() does this after the parser: the chunk's first upvalue is _ENV */
    LClosure *f = clLvalue(L->top - 1);
    if (f->nupvalues >= 1) {
      Table *reg = hvalue(&G(L)->l_registry);
      const TValue *gt = luaH_getint(reg, LUA_RIDX_GLOBALS);
      setobj(L, f->upvals[0]->v, gt);
      luaC_upvalbarrier(L, f->upvals[0]);
    }
  }
  return status;
}
