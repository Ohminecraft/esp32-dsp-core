#pragma once
#include <string.h>
inline int esp_app_get_elf_sha256(char* s, size_t n) { strncpy(s, "a1b2c3d4e", n - 1); s[n - 1] = 0; return 10; }
