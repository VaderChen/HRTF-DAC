#pragma once

// 平台差異集中於此：韌體使用 heap_caps / spinlock，主機端測試使用標準 C
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#define DSP_HOT                 IRAM_ATTR
#define DSP_LOCK_DEFINE(name)   static portMUX_TYPE name = portMUX_INITIALIZER_UNLOCKED
#define DSP_LOCK(l)             portENTER_CRITICAL(l)
#define DSP_UNLOCK(l)           portEXIT_CRITICAL(l)

// 高頻存取資料：優先內部 L2MEM，不足才退到 PSRAM
static inline void *dsp_alloc_fast(size_t bytes)
{
    void *p = heap_caps_aligned_calloc(64, 1, bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_aligned_calloc(64, 1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
// 循序存取的大型延遲線與暫存：放 PSRAM，經 L2 cache 存取
static inline void *dsp_alloc_big(size_t bytes)
{
    void *p = heap_caps_aligned_calloc(64, 1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_aligned_calloc(64, 1, bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
#else
#define DSP_HOT
#define DSP_LOCK_DEFINE(name)   static int name
#define DSP_LOCK(l)             ((void)(l))
#define DSP_UNLOCK(l)           ((void)(l))
static inline void *dsp_alloc_fast(size_t bytes) { return calloc(1, bytes); }
static inline void *dsp_alloc_big(size_t bytes)  { return calloc(1, bytes); }
#endif

// 多處呼叫的小迴圈：不要在每個呼叫處各展開一份 (IRAM 佔用內部記憶體)
#define DSP_SHARED              DSP_HOT __attribute__((noinline))

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
