#pragma once
#ifdef REAL_WIFI            // test_wifi.cpp
#include <Arduino.h>
#include <map>
inline std::map<std::string, std::string> g_prefs;      // "namespace/key"
struct Preferences {
    std::string ns;
    std::string* find(const char* k) { auto it = g_prefs.find(ns + "/" + k); return it == g_prefs.end() ? nullptr : &it->second; }
    bool begin(const char* name, bool) { ns = name; return true; }
    void end() {}
    void clear() { for (auto it = g_prefs.begin(); it != g_prefs.end();) it = it->first.rfind(ns + "/", 0) == 0 ? g_prefs.erase(it) : std::next(it); }
    bool getBool(const char* k, bool d) { auto* v = find(k); return v ? *v == "1" : d; }
    uint32_t getUInt(const char* k, uint32_t d) { auto* v = find(k); return v ? (uint32_t)std::stoul(*v) : d; }
    size_t getString(const char* k, char* out, size_t n) { auto* v = find(k); if (v) snprintf(out, n, "%s", v->c_str()); return v ? v->size() : 0; }
    void putBool(const char* k, bool v) { g_prefs[ns + "/" + k] = v ? "1" : "0"; }
    void putUInt(const char* k, uint32_t v) { g_prefs[ns + "/" + k] = std::to_string(v); }
    void putString(const char* k, const char* v) { g_prefs[ns + "/" + k] = v; }
};
#else
struct Preferences {};
#endif
