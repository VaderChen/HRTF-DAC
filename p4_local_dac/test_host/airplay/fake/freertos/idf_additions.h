#pragma once
#include "task.h"
#define xTaskCreatePinnedToCoreWithCaps(f, n, st, arg, pr, h, core, caps) ((void)(caps), xTaskCreatePinnedToCore(f, n, st, arg, pr, h, core))
