/* Platform layer for the CYD port: time, tiny threads, files.
 * Source-compatible with the subset of StickTime Pi's plat.h that src\etx.c uses;
 * implemented in src\plat_esp32.cpp over esp_timer, FreeRTOS and LittleFS. */
#ifndef PLAT_H
#define PLAT_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(ESP_PLATFORM) || defined(ARDUINO_ARCH_ESP32)
typedef void *plat_thread;
typedef void *plat_mutex;
typedef void *plat_cond;
#else
#include <pthread.h>
typedef pthread_t plat_thread;
typedef pthread_mutex_t plat_mutex;
typedef pthread_cond_t plat_cond;
#endif

/* ---------------------------------------------------------------- time */
int64_t plat_now_us(void);
int64_t plat_wall_ms(void);
void plat_sleep_us(int64_t us);
void plat_sleep_until_us(int64_t t_us);

/* ---------------------------------------------------------------- threads */
int  plat_thread_start(plat_thread *t, void *(*fn)(void *), void *arg, bool detached);
void plat_thread_lower_priority(void);
int  plat_cpus_online(void);
void plat_mutex_init(plat_mutex *m);
void plat_mutex_lock(plat_mutex *m);
void plat_mutex_unlock(plat_mutex *m);
void plat_mutex_destroy(plat_mutex *m);
void plat_cond_init(plat_cond *c);
void plat_cond_signal(plat_cond *c);
void plat_cond_broadcast(plat_cond *c);
int  plat_cond_wait(plat_cond *c, plat_mutex *m, int ms);

/* ---------------------------------------------------------------- files */
/* CYD: the game's storage lives on the SD card when one mounted, else on LittleFS. */
void  plat_set_sd(int on);
void *plat_fs_ptr(void);
typedef struct {
  bool exists, is_dir;
  int64_t size;
  int64_t mtime;
} plat_stat_t;

int   plat_stat(const char *path, plat_stat_t *st);
char *plat_read_file(const char *path, size_t *len, size_t max);
int   plat_write_file_atomic(const char *path, const void *data, size_t len);
int   plat_mkdirs(const char *path);
int   plat_remove(const char *path);
int   plat_rename(const char *from, const char *to);

/* ---------------------------------------------------------------- misc */
size_t plat_strlcpy(char *dst, const char *src, size_t size);

#ifdef __cplusplus
}
#endif

#endif
