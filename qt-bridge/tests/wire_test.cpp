// Compares src/wire.hpp with the compositor's own contract.
#include "DESIGN.hpp"
#include "wire.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

static int failures = 0;
#define CHECK(x) ((x) ? void() : (++failures, void(std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x))))

using namespace lumen;

static_assert(wire::cardBytes == sizeof(glass::Card) && wire::maxCards == glass::maxCards);
static_assert(int(wire::ClearLiquid) == int(glass::Profile::clearLiquid));
static_assert(int(wire::FocusedSheet) == int(glass::Profile::focusedSheet));
static_assert(int(wire::Style::DarkInk) == int(glass::Style::darkInk));

static glass::Result accept(const glass::Card& card) {
    glass::Replacement msg{.owner = {1}, .serial = 1, .phase = glass::Phase::prepare,
                           .surfaceWidth = 100, .surfaceHeight = 100, .cards = {&card, 1}};
    return glass::validate(msg, 0);
}

int main() {
    // Exact bytes, signed coordinates, rounding.
    const auto words = wire::encode({.id = 0x01020304, .x = -1.5, .y = 10.25, .w = 300.5, .h = 44,
                                     .radius = 12.001, .material = wire::BalancedOptical,
                                     .style = wire::styleOf(true, true)});
    CHECK(words);
    unsigned char bytes[32];
    wire::store(*words, bytes);
    const unsigned char expected[32] = {4,    3, 2, 1, 0x80, 0xfe, 0xff, 0xff, 0x40, 0x0a, 0, 0, 0x80, 0x2c, 1, 0,
                                        0, 0x2c, 0, 0, 0,    0x0c, 0,    0,    0,    4,    0, 0, 2,    0,    0, 0};
    CHECK(std::memcmp(bytes, expected, 32) == 0);
    glass::Card card; // this test only runs on little-endian hosts
    std::memcpy(&card, bytes, 32);
    CHECK((card == glass::Card{0x01020304, -384, 2624, 76928, 11264, 3072, 1024, glass::Style::darkInk}));
    CHECK(accept(card) == glass::Result::ok);

    // Everything encode() emits passes the compositor's validate().
    int emitted = 0;
    for (double w : {0.001, 0.002, 0.5, 33.333, 32768.0, 32769.0, -4.0})
        for (double r : {-3.0, 0.0, 7.7, 1e4, 1e9})
            for (int material : {-1, 0, 1, 2, 3})
                for (double x : {-32768.0, 0.0, 32768.0, 1e12, double(NAN)})
                    if (const auto c = wire::encode({.id = 7, .x = x, .y = 0, .w = w, .h = 21.7, .radius = r, .material = material})) {
                        wire::store(*c, bytes);
                        std::memcpy(&card, bytes, 32);
                        CHECK(accept(card) == glass::Result::ok);
                        ++emitted;
                    }
    CHECK(emitted > 50);
    CHECK(!wire::encode({.id = 0, .w = 1, .h = 1}));
    CHECK(wire::styleOf(false, true) == wire::Style::Neutral && wire::styleOf(true, false) == wire::Style::LightInk);

    // Per-card invAlpha packed in word 7 bits 8..15.
    CHECK(!wire::encode({.id = 1, .w = 10, .h = 10, .opacity = 0.0}));
    CHECK(!wire::encode({.id = 1, .w = 10, .h = 10, .opacity = 0.01}));
    CHECK(!wire::encode({.id = 1, .w = 10, .h = 10, .opacity = double(NAN)}));
    for (const double alpha : {0.05, 0.25, 0.5, 0.75, 1.0}) {
        const auto w = wire::encode({.id = 9, .x = 1, .y = 2, .w = 50, .h = 40, .radius = 8,
                                     .material = wire::BalancedOptical, .style = wire::Style::LightInk, .opacity = alpha});
        CHECK(w.has_value());
        wire::store(*w, bytes);
        const auto expectedInv = static_cast<unsigned char>(std::lround((1.0 - alpha) * 255.0));
        CHECK(bytes[28] == 1 && bytes[29] == expectedInv && bytes[30] == 0 && bytes[31] == 0);
        std::memcpy(&card, bytes, 32);
        CHECK(accept(card) == glass::Result::ok);
        CHECK(glass::cardStyle(card) == glass::Style::lightInk);
        CHECK(glass::cardInvAlpha(card) == expectedInv);
        CHECK(std::abs(glass::cardOpacity(card) - (1.0F - expectedInv / 255.0F)) < 1e-6F);
    }
    card.style = glass::packStyle(glass::Style::darkInk, 255);
    CHECK(accept(card) == glass::Result::invalid);
    card.style = static_cast<glass::Style>(0x00010002u);
    CHECK(accept(card) == glass::Result::invalid);

    // Serials cross the 32-bit boundary.
    for (std::uint64_t s : {1ull, 0xffffffffull, 0x100000000ull, 0x123456789abcdef0ull})
        CHECK(wire::join(wire::high(s), wire::low(s)) == s);
    CHECK(wire::high(0x100000000ull) == 1 && wire::low(0x100000000ull) == 0);

    std::printf("wire_test: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
