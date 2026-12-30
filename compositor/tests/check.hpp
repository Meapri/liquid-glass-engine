#pragma once
#include <cstdio>
inline int failures = 0, checks = 0;
#define CHECK(...) (++checks, (__VA_ARGS__) ? void() : void((++failures, std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #__VA_ARGS__))))
inline int report(const char* name) {
    std::printf("%-6s %d checks, %d failures\n", name, checks, failures);
    return failures != 0;
}
