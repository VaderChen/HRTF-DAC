#pragma once
#include <unistd.h>
#include "FreeRTOS.h"
typedef SemaphoreHandle_t TaskHandle_t;
extern _Thread_local TaskHandle_t fake_self;
typedef struct { void (*f)(void *); TaskHandle_t h; } fake_start_t;
static inline void *fake_run(void *p) { fake_start_t *a = p; fake_self = a->h; a->f(NULL); return NULL; }
static inline BaseType_t xTaskCreatePinnedToCore(void (*f)(void *), const char *n, uint32_t st, void *arg, int pr, TaskHandle_t *h, int core)
{
    (void)n; (void)st; (void)arg; (void)pr; (void)core;
    fake_start_t *a = malloc(sizeof(*a));
    pthread_t t;
    a->f = f;
    a->h = fake_sem(0);
    *h = a->h;
    return pthread_create(&t, NULL, fake_run, a) == 0;
}
#define xTaskNotifyGive(h)     fake_give((h), false)
#define ulTaskNotifyTake(c, t) fake_take(fake_self, (t), true)
#define vTaskSuspend(h)        pause()
#define xTaskGetTickCount()    0U
#define vTaskDelayUntil(w, t)  ((void)(w), usleep((useconds_t)(t) * 1000U))
#define vTaskDelay(t)          usleep((useconds_t)(t) * 1000U)
