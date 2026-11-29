#pragma once
#include <cstdio>
#include <string>

inline int g_fail = 0, g_pass = 0;
#define CHECK(cond, msg) do { if (cond) ++g_pass; else { ++g_fail; std::printf("FAIL: %s (%s:%d)\n", std::string(msg).c_str(), __FILE__, __LINE__); std::fflush(stdout);} } while (0)
