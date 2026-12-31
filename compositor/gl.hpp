#pragma once

// GLES 3.2 adapter for Pipeline. No Hyprland types, so the tests can run it on
// a surfaceless context. Callers hold a StateGuard around every GL operation.
#include "core.hpp"

struct __GLsync;

namespace lumen::glass {

// Saves and restores exactly what the pipeline touches. The compositor caches
// parts of the GL state, and putting back the real values keeps it truthful.
// Asks for GL errors around every operation, for tests. Otherwise only setup and allocation
// do: a query per pass would make a threaded driver wait for its own command queue.
extern bool auditErrors;

class StateGuard {
  public:
    StateGuard() noexcept;
    ~StateGuard();
    StateGuard(const StateGuard&) = delete;
    StateGuard& operator=(const StateGuard&) = delete;

  private:
    std::array<i32, 2> texture_{}, sampler_{};
    std::array<i32, 4> viewport_{}, blend_{};
    std::array<i32, 2> equation_{};
    std::array<unsigned char, 4> mask_{};
    std::array<bool, 5> caps_{};
    i32 program_{}, vao_{}, draw_{}, unit_{};
    bool maskModified_{};
};

// The same for what a readback touches. Apart, because hardly any frame has one.
class PackGuard {
  public:
    PackGuard() noexcept;
    ~PackGuard();
    PackGuard(const PackGuard&) = delete;
    PackGuard& operator=(const PackGuard&) = delete;

  private:
    std::array<i32, 4> store_{};
    i32 buffer_{}, read_{};
};

struct Counters {
    u64 d1{}, d2{}, finish{}, plates{}, errors{}, pixels{}; // pixels: shaded by finish()
    u64 lumaReads{};                                        // batches of cards that came back
};

// The backdrop of some cards of one surface, measured on the GPU and back without a wait.
struct LumaRead {
    struct Cell {
        u32 card{};
        float luma{}; // perceptual, 0..1: a gray is its display value
    };
    u64 owner{};
    std::int64_t output{};
    std::vector<Cell> cells;
};

class GlesPipeline final : public Pipeline, private Pool::Backend {
  public:
    using Deleted = void (*)(u32 fbo) noexcept; // lets a host drop its FBO cache
    explicit GlesPipeline(const PaletteBook& palettes, Deleted deleted = nullptr)
        : palettes_(palettes), deleted_(deleted) {}
    ~GlesPipeline() override; // the context must be current, or already lost

    // Compiles. Never called from a draw.
    [[nodiscard]] bool prepare(u32 variant) noexcept;
    [[nodiscard]] bool prepared(u32 variant) const noexcept { return variant < variantCount && finish_[variant].id; } // no GL
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    Result reserve(const SampleKey&, Pyramid& out) noexcept override;
    bool refillable(const SampleKey&, const Pyramid&) const noexcept override;
    Result downHalf(const Target&, const SampleKey&, const Level& half) noexcept override;
    Result downQuarter(const Level& half, const Level& quarter) noexcept override;
    void release(Pyramid&) noexcept override;
    Result finish(const Target&, const Island&, const Pyramid&) noexcept override; // no lease: plate
    Result finishWithBlock(const Target&, const Island&, const Pyramid&, FinishBlock) noexcept;
    // Everything in the target out of focus by so many pixels (sigma). All of it has to be drawn in this frame.
    Result defocus(const Target&, float sigma) noexcept;
    void loseContext() noexcept override;

    // After fill(): averages the levels under `paint` into 4 x 4 texels of a shared atlas. submitLuma()
    // sends all of them to a pixel buffer behind a fence. Neither waits for the GPU.
    bool sampleLuma(const SampleKey&, Rect paint, const Level& quarter) noexcept;
    bool submitLuma(u64 owner, std::int64_t output) noexcept;
    // Everything whose fence has passed, oldest first, and no GL at all with nothing on the way. Waits up to
    // `patience` nanoseconds for each: only prepare does, a frame never.
    [[nodiscard]] std::vector<LumaRead> collectLuma(u64 patience = 0) noexcept;
    [[nodiscard]] bool lumaPending() const noexcept;
    void forgetLuma(u64 owner) noexcept; // no GL: what is on its way arrives as nobody's

    Pool pool{*this};
    Counters counters;
    View view; // scale and light of the next finish()

  private:
    struct Program {
        u32 id{};
        i32 rect{-1}, extent{-1}, window{-1}, origin{-1}, block{-1}, aux{-1}, lod{-1};
    };
    bool create(u32 width, u32 height, Pyramid& out) noexcept override;
    void destroy(Pyramid&) noexcept override;
    bool objects() noexcept;
    bool build(Program&, const char* fragment, const std::string& defines) noexcept;
    void draw(const Program&, u32 texture, u32 width, u32 height) noexcept;
    Result check() noexcept;  // always asks
    Result passed() noexcept { return auditErrors ? check() : Result::ok; }

    struct Readback { // one pixel buffer, reused
        u32 buffer{};
        __GLsync* fence{}; // set while on its way
        u64 order{};
        LumaRead what;
    };
    bool lumaObjects() noexcept;
    void discard(Readback&) noexcept;

    const PaletteBook& palettes_;
    Deleted deleted_{};
    std::string error_;
    std::array<Program, variantCount> finish_{};
    Program interior_{}, interiorQuarter_{}, interiorPlain_{}, capture_{}, binomial_{}, luma_{}, defocus_{};
    u32 vao_{}, linear_{}, trilinear_{};
    u32 atlas_{}, atlasFbo_{};
    std::vector<LumaRead::Cell> cells_; // drawn into the atlas since the last submitLuma()
    std::vector<Readback> readbacks_;
    u64 readbackOrder_{};
};

} // namespace lumen::glass
