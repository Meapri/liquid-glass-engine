#pragma once
#include <cstdio>
inline int failures = 0;
#define CHECK(...) check(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__, __LINE__)
inline bool check(bool ok, const char* what, int line) {
    if (!ok) {
        ++failures;
        std::printf("  FAIL line %d: %s\n", line, what);
    }
    return ok;
}
inline int finish(const char* name) {
    std::printf("%s: %s\n", name, failures ? "FAILED" : "ok");
    return failures != 0;
}
