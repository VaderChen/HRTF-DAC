#pragma once
#include "FreeRTOS.h"
#define xSemaphoreCreateMutex()  fake_sem(1)
#define xSemaphoreCreateBinary() fake_sem(0)
#define xSemaphoreTake(s, t)     (fake_take((s), (t), false) ? pdTRUE : 0)
#define xSemaphoreGive(s)        fake_give((s), true)
