#pragma once
struct MdnsStub { bool begin(const char*) { return true; } void addService(const char*, const char*, int) {} void end() {} };
static MdnsStub MDNS;
