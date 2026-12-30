#pragma once
// 電腦端測試用：以 pthread 模擬收訊引擎用到的 FreeRTOS 功能
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
typedef uint32_t TickType_t;
typedef int BaseType_t;
#define pdTRUE 1
#define pdPASS 1
#define portMAX_DELAY 0xFFFFFFFFU
#define pdMS_TO_TICKS(x) ((TickType_t)(x))
typedef struct fake_sem { pthread_mutex_t m; pthread_cond_t c; uint32_t n; bool binary; } *SemaphoreHandle_t;
static inline SemaphoreHandle_t fake_sem(uint32_t n)
{
    SemaphoreHandle_t s = calloc(1, sizeof(*s));
    pthread_mutex_init(&s->m, NULL);
    pthread_cond_init(&s->c, NULL);
    s->n = n;
    return s;
}
static inline uint32_t fake_take(SemaphoreHandle_t s, TickType_t ms, bool all)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_sec += ms / 1000U;
    t.tv_nsec += (long)(ms % 1000U) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&s->m);
    while (s->n == 0U && (ms == portMAX_DELAY ? pthread_cond_wait(&s->c, &s->m) : pthread_cond_timedwait(&s->c, &s->m, &t)) == 0) {}
    const uint32_t got = s->n;
    if (got) s->n = all ? 0U : got - 1U;
    pthread_mutex_unlock(&s->m);
    return got;
}
static inline void fake_give(SemaphoreHandle_t s, bool once)
{
    pthread_mutex_lock(&s->m);
    s->n = once ? 1U : s->n + 1U;
    pthread_cond_signal(&s->c);
    pthread_mutex_unlock(&s->m);
}
typedef pthread_mutex_t portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER
#define taskENTER_CRITICAL(m) pthread_mutex_lock(m)
#define taskEXIT_CRITICAL(m)  pthread_mutex_unlock(m)
