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
    u64 glasses{}, accents{};                               // of window accents: finished, and laid over a window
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

// The finished glass of one window accent by itself, so that a frame which only redraws the window needs no other shader.
struct AccentGlass {
    u32 texture{}, fbo{};
    i32 width{}, height{}; // as allocated, the glass fills the first corner of it
    [[nodiscard]] static u64 cost(i32 width, i32 height) noexcept { return static_cast<u64>(width) * static_cast<u64>(height) * 4; }
    [[nodiscard]] u64 bytes() const noexcept { return cost(width, height); }
};

// One accent and the window under it, all in pixels of the target. Order as in shaders::windowAccent.
struct AccentBlock {
    enum Slot : u32 { card, shape, content, uvBox, windowBox, cut, style, glassAt, ink, slots };
    std::array<Row, slots> v{};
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
    // The same finish for glass that belongs to a window, see cutTo(). Needs prepare() first.
    [[nodiscard]] bool prepareCut(u32 variant) noexcept; // and the one for corners of the window, see followWindow()
    [[nodiscard]] bool preparedCut(u32 variant) const noexcept { return variant < variantCount && cut_[variant].id && cut_[2].id; } // no GL
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    Result reserve(const SampleKey&, Pyramid& out) noexcept override;
    bool refillable(const SampleKey&, const Pyramid&) const noexcept override;
    Result capture(const Target&, const SampleKey&, const Level& fine) noexcept override;
    Result reduce(const Level& fine, const Level& coarse) noexcept override;
    void release(Pyramid&) noexcept override;
    Result finish(const Target&, const Island&, const Pyramid&) noexcept override; // no lease: plate
    Result finishWithBlock(const Target&, const Island&, const Pyramid&, FinishBlock) noexcept;
    // What is drawn over a picture out of focus, and the picture itself not. It is drawn on a layer of its own, since the
    // screen may have no alpha, or two bits of it. layer() makes `layer` the picture `below` with an alpha of nothing: from
    // there on that alpha counts what covers it. Result::unavailable if it has less than eight bits. fade() lays `below` over
    // what came since, and with `first` that covers so much less. defocus() puts what is on the layer over `screen`, which
    // still is the picture, blurred by so many pixels (sigma). Without the memory for that, and at 0, it is there as sharp as
    // it was drawn. All of both has to be drawn in this frame.
    Result layer(const Target& layer, u32 below) noexcept;
    Result fade(const Target& layer, u32 below, float over, bool first) noexcept;
    Result defocus(const Target& screen, u32 layer, float sigma) noexcept;
    void loseContext() noexcept override;

    // Window accents. prepareAccent() compiles, never from a draw. renderAccent() finishes the glass of an island into a
    // texture of its own, all of it or only `parts`, and makes that texture if it has to. drawAccent() lays it over the window.
    [[nodiscard]] bool prepareAccent() noexcept;
    Result renderAccent(AccentGlass&, const Island&, const Pyramid&, const FinishBlock&, Region parts) noexcept;
    Result drawAccent(const Target&, Region parts, u32 window, const AccentGlass&, const AccentBlock&) noexcept;
    bool sampleAccent(u32 card, u32 window, const AccentBlock&) noexcept; // the bar's own color, for submitLuma()
    void release(AccentGlass&) noexcept;

    // After fill(): averages the levels under `paint` into 4 x 4 texels of a shared atlas. submitLuma()
    // sends all of them to a pixel buffer behind a fence. Neither waits for the GPU.
    bool sampleLuma(const SampleKey&, Rect paint, const Level& coarse) noexcept;
    // The same for a picture of its own, such as a wallpaper: one cell for each of its equal parts, `side` of them each way.
    bool samplePicture(u32 texture, u32 side) noexcept;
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
        i32 rect{-1}, extent{-1}, window{-1}, origin{-1}, block{-1}, aux{-1}, lod{-1}, accent{-1};
    };
    bool create(u32 width, u32 height, Pyramid& out) noexcept override;
    void destroy(Pyramid&) noexcept override;
    bool objects() noexcept;
    void initBinaryCache() noexcept;
    bool build(Program&, const char* fragment, const std::string& defines, const char* vertex = nullptr) noexcept;
    Result reduceTo(const Level& fine, const Level& coarse, u32 needMips) noexcept;
    Result finishImpl(const Target&, const Island&, const Pyramid&, FinishBlock, bool replace, bool invalidateWhole) noexcept;
    void draw(const Program&, u32 texture, u32 width, u32 height) noexcept;
    void paste(const Target&, u32 picture, float over) noexcept; // how it blends is up to the caller
    Result check() noexcept;  // always asks
    Result passed() noexcept { return auditErrors ? check() : Result::ok; }

    struct Readback { // one pixel buffer, reused
        u32 buffer{};
        __GLsync* fence{}; // set while on its way
        u64 order{};
        LumaRead what;
    };
    bool lumaObjects() noexcept;
    void dropAtlas() noexcept;
    bool sampled() noexcept; // the cell lumaSlot() gave last
    void discard(Readback&) noexcept;
    [[nodiscard]] std::optional<std::array<i32, 2>> lumaSlot(u32 card) noexcept; // the corner of its cell in the atlas

    const PaletteBook& palettes_;
    Deleted deleted_{};
    std::string error_;
    bool binaryCacheInit_{}, binaryCacheReady_{};
    std::string binaryCacheDir_, binaryCacheKeyPrefix_;
    std::array<Program, variantCount> finish_{}, cut_{};
    Program interior_{}, interiorCoarse_{}, interiorPlain_{}, capture_{}, captureLayer_{}, binomial_{}, luma_{}, defocus_{}, fade_{}, accent_{}, accentTone_{};
    u32 vao_{}, linear_{}, trilinear_{};
    u32 atlas_{}, atlasFbo_{};
    std::vector<LumaRead::Cell> cells_; // drawn into the atlas since the last submitLuma()
    std::vector<Readback> readbacks_;
    u64 readbackOrder_{};
};

} // namespace lumen::glass
