// The 32 bytes of a card, written down by hand from protocol/lumen-glass-v1.xml.
#include "wire.hpp"

#include <cstdio>
#include <cstring>

using namespace lumen::wire;

static int failed = 0;
#define CHECK(x) ((x) ? void() : (void)(++failed, std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x)))

static bool is(const CardInput& card, const unsigned char (&want)[32]) {
    const auto words = encode(card);
    unsigned char got[32]{};
    if (words)
        store(*words, got);
    return words && !std::memcmp(got, want, 32);
}

int main() {
    // A sidebar at (0, 48.5), 220 x 600, dark ink
    CHECK(is({.id = 7, .x = 0, .y = 48.5, .w = 220, .h = 600, .style = Style::DarkInk},
             {7, 0, 0, 0,  0, 0, 0, 0,  0x80, 0x30, 0, 0,  0, 0xDC, 0, 0,  0, 0x58, 2, 0,  0, 0, 0, 0,  0, 4, 0, 0,  2, 0, 0, 0}));
    // A menu, radius 12, light ink; ids and negative places keep all of their bytes
    CHECK(is({.id = 0x01020304, .x = -1.25, .y = 0, .w = 180, .h = 90, .radius = 12, .style = Style::LightInk},
             {4, 3, 2, 1,  0xC0, 0xFE, 0xFF, 0xFF,  0, 0, 0, 0,  0, 0xB4, 0, 0,  0, 0x5A, 0, 0,  0, 0x0C, 0, 0,  0, 4, 0, 0,  1, 0, 0, 0}));
    CHECK((*encode({.id = 1, .w = 10, .h = 40, .radius = 12}))[5] == 5 * 256); // never more than half of the short side
    CHECK(!encode({.id = 0, .w = 10, .h = 10}));
    CHECK(!encode({.id = 1, .w = 0, .h = 10}));
    CHECK(!encode({.id = 1, .x = 1e9, .w = 10, .h = 10}));
    CHECK(join(high(0x123456789ABCDEFULL), low(0x123456789ABCDEFULL)) == 0x123456789ABCDEFULL);
    std::puts(failed ? "FAILED" : "ok");
    return failed != 0;
}
