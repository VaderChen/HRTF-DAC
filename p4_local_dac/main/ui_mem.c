// LVGL 的記憶體全部放 PSRAM (sdkconfig: CONFIG_LV_USE_CUSTOM_MALLOC)。
// 介面有大量小物件，用一般的 malloc 會佔去約 50 KB 內部記憶體，擠掉繪圖緩衝與任務堆疊
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "src/stdlib/lv_mem.h"

#define UI_CAPS (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

void lv_mem_init(void) {}
void lv_mem_deinit(void) {}
lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes) { (void)mem; (void)bytes; return NULL; }
void lv_mem_remove_pool(lv_mem_pool_t pool) { (void)pool; }
void *lv_malloc_core(size_t size) { return heap_caps_malloc(size, UI_CAPS); }
void *lv_realloc_core(void *p, size_t new_size) { return heap_caps_realloc(p, new_size, UI_CAPS); }
void lv_free_core(void *p) { heap_caps_free(p); }
void lv_mem_monitor_core(lv_mem_monitor_t *m) { (void)m; }
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
