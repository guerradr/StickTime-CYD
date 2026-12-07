// Platform layer for the CYD: esp_timer, FreeRTOS primitives and LittleFS.
// Implements the subset of StickTime Pi's plat.h that src\etx.c uses.

#include <Arduino.h>
#include <LittleFS.h>
#include <SD.h>

extern "C" {
#include "plat.h"
}

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <errno.h>
#include <string.h>

extern "C" {

static bool use_sd = false;
void plat_set_sd(int on) { use_sd = on != 0; }
void *plat_fs_ptr(void) { return (void *)(use_sd ? (fs::FS *)&SD : (fs::FS *)&LittleFS); }
static fs::FS *fsx(void) { return (fs::FS *)(use_sd ? (fs::FS *)&SD : (fs::FS *)&LittleFS); }

int64_t plat_now_us(void) { return (int64_t)esp_timer_get_time(); }

int64_t plat_wall_ms(void) { return (int64_t)(esp_timer_get_time() / 1000); }

void plat_sleep_us(int64_t us) {
  if (us <= 0) return;
  if (us < 1000) delayMicroseconds((uint32_t)us);
  else delay((uint32_t)(us / 1000));
}

void plat_sleep_until_us(int64_t t_us) {
  int64_t d = t_us - plat_now_us();
  if (d > 0) plat_sleep_us(d);
}

/* ---------------------------------------------------------------- threads */

typedef struct {
  void *(*fn)(void *);
  void *arg;
} thread_start_t;

static void thread_trampoline(void *p) {
  thread_start_t *s = (thread_start_t *)p;
  void *(*fn)(void *) = s->fn;
  void *arg = s->arg;
  free(s);
  fn(arg);
}

int plat_thread_start(plat_thread *t, void *(*fn)(void *), void *arg, bool detached) {
  (void)detached;
  thread_start_t *s = (thread_start_t *)malloc(sizeof *s);
  if (!s) return -1;
  s->fn = fn;
  s->arg = arg;
  if (xTaskCreate(thread_trampoline, "etx-io", 6144, s, 1, NULL) != pdPASS) {
    free(s);
    return -1;
  }
  if (t) *t = (void *)1;   /* opaque handle: nothing joins it */
  return 0;
}

void plat_thread_lower_priority(void) { vTaskPrioritySet(NULL, 1); }

int plat_cpus_online(void) { return 2; }

void plat_mutex_init(plat_mutex *m) { *m = (void *)xSemaphoreCreateMutex(); }
void plat_mutex_lock(plat_mutex *m) { xSemaphoreTake((SemaphoreHandle_t)*m, portMAX_DELAY); }
void plat_mutex_unlock(plat_mutex *m) { xSemaphoreGive((SemaphoreHandle_t)*m); }
void plat_mutex_destroy(plat_mutex *m) {
  if (*m) vSemaphoreDelete((SemaphoreHandle_t)*m);
  *m = NULL;
}

void plat_cond_init(plat_cond *c) { *c = (void *)xSemaphoreCreateBinary(); }
void plat_cond_signal(plat_cond *c) { xSemaphoreGive((SemaphoreHandle_t)*c); }
void plat_cond_broadcast(plat_cond *c) { xSemaphoreGive((SemaphoreHandle_t)*c); }

int plat_cond_wait(plat_cond *c, plat_mutex *m, int ms) {
  SemaphoreHandle_t s = (SemaphoreHandle_t)*c;
  plat_mutex_unlock(m);
  TickType_t ticks = ms < 0 ? portMAX_DELAY : pdMS_TO_TICKS((uint32_t)ms);
  int r = xSemaphoreTake(s, ticks) == pdTRUE ? 0 : 1;
  plat_mutex_lock(m);
  return r;
}

/* ---------------------------------------------------------------- files */

int plat_stat(const char *path, plat_stat_t *st) {
  memset(st, 0, sizeof *st);
  File f = fsx()->open(path, "r");
  if (!f) return 0;                     /* missing: exists == false, not an error */
  st->exists = true;
  st->is_dir = f.isDirectory();
  st->size = (int64_t)f.size();
  st->mtime = 0;
  f.close();
  return 0;
}

char *plat_read_file(const char *path, size_t *len, size_t max) {
  File f = fsx()->open(path, "r");
  if (!f) {
    errno = ENOENT;
    return NULL;
  }
  size_t n = f.size();
  if (max && n > max) {
    f.close();
    errno = EFBIG;
    return NULL;
  }
  char *buf = (char *)malloc(n + 1);
  if (!buf) {
    f.close();
    errno = ENOMEM;
    return NULL;
  }
  size_t got = f.readBytes(buf, n);
  f.close();
  buf[got] = 0;
  *len = got;
  return buf;
}

int plat_write_file_atomic(const char *path, const void *data, size_t len) {
  char tmp[256];
  if (strlen(path) + 5 >= sizeof tmp) {
    errno = ENAMETOOLONG;
    return -1;
  }
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  File f = fsx()->open(tmp, "w");
  if (!f) {
    errno = EIO;
    return -1;
  }
  size_t put = f.write((const uint8_t *)data, len);
  f.close();
  if (put != len) {
    fsx()->remove(tmp);
    errno = EIO;
    return -1;
  }
  fsx()->remove(path);                  /* rename does not replace on FAT/LittleFS */
  if (!fsx()->rename(tmp, path)) {
    errno = EIO;
    return -1;
  }
  return 0;
}

int plat_mkdirs(const char *path) {
  char buf[256];
  size_t n = strlen(path);
  if (n == 0 || n >= sizeof buf) {
    errno = ENAMETOOLONG;
    return -1;
  }
  memcpy(buf, path, n + 1);
  for (size_t i = 1; i < n; i++) {
    if (buf[i] != '/') continue;
    buf[i] = 0;
    if (buf[0] && !fsx()->exists(buf)) fsx()->mkdir(buf);
    buf[i] = '/';
  }
  if (!fsx()->exists(buf)) fsx()->mkdir(buf);
  return fsx()->exists(buf) ? 0 : -1;
}

int plat_remove(const char *path) {
  if (fsx()->remove(path)) return 0;
  errno = ENOENT;
  return -1;
}

int plat_rename(const char *from, const char *to) {
  fsx()->remove(to);
  if (fsx()->rename(from, to)) return 0;
  errno = EIO;
  return -1;
}

/* ---------------------------------------------------------------- misc */

size_t plat_strlcpy(char *dst, const char *src, size_t size) {
  size_t n = src ? strlen(src) : 0;
  if (size) {
    size_t c = n < size - 1 ? n : size - 1;
    if (c) memcpy(dst, src, c);
    dst[c] = 0;
  }
  return n;
}

}  // extern "C"
