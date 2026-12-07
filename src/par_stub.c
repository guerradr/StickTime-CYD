/* par.h on the CYD: the frame is drawn by the calling task in bands, so there is no
 * thread pool. lcd.c only asks for the thread count and runs parts. */
#include "par.h"

#include <stdlib.h>

struct par {
  int threads;
};

par_t *par_open(int threads) {
  par_t *p = malloc(sizeof *p);
  if (p) p->threads = threads > 1 ? threads : 1;
  return p;
}

void par_close(par_t *p) { free(p); }

int par_threads(const par_t *p) { return p ? p->threads : 1; }

void par_run(par_t *p, int parts, par_fn fn, void *ctx) {
  (void)p;
  for (int i = 0; i < parts; i++) fn(ctx, i);
}

unsigned long long par_plan(int ncpu, int pinned, int *threads) {
  (void)ncpu;
  (void)pinned;
  if (threads) *threads = 1;
  return 1ull;
}
