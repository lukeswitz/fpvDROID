#pragma once

#ifdef ESP_PLATFORM
#include <esp_attr.h>
#define C5_FAST IRAM_ATTR
#else
#define C5_FAST
#endif
