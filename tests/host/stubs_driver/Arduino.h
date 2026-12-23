#pragma once
#include <cstdint>
extern uint32_t fake_ms;
inline uint32_t millis() { return fake_ms; }
