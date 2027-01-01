// Host stub: every document is empty
#pragma once
#include <stddef.h>
struct JsonVariant { const char* operator|(const char* other) const { return other; } template <class T> void operator=(const T&) {} };
struct JsonDocument { JsonVariant operator[](const char*) { return {}; } };
struct DeserializationError { explicit operator bool() const { return false; } };
inline DeserializationError deserializeJson(JsonDocument&, const void*, size_t) { return {}; }
inline size_t serializeJson(const JsonDocument&, char* out, size_t) { out[0] = 0; return 0; }
