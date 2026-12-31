#pragma once
#include "nvs.h"
esp_err_t nvs_flash_init_partition(const char* part);
esp_err_t nvs_flash_erase_partition(const char* part);
