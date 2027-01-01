#include "gl.hpp"

#include "shaders.hpp"

#include <GLES3/gl32.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace lumen::glass {

namespace {
constexpr std::array<GLenum, 5> caps{GL_SCISSOR_TEST, GL_BLEND, GL_STENCIL_TEST, GL_DEPTH_TEST, GL_CULL_FACE};

std::string powerOf(u32 variant) { return "#define LG_POWER " + std::to_string(variant == 3 ? 3 : variant == 2 ? 0 : 2 * (variant + 1)) + "\n"; }

void drainErrors() noexcept { // bounded: a lost context reports forever
    for (int i = 0; i < 8 && glGetError() != GL_NO_ERROR; ++i) {}
}

struct BinaryHeader {
    u32 magic{0x4C474243u}; // "LGBC"
    u32 version{1};
    u32 format{};
    u32 size{};
    u64 keyHi{};
    u64 keyLo{};
};
static_assert(sizeof(BinaryHeader) == 32);

constexpr std::size_t maxProgramBinaryBytes = 16u << 20;

std::pair<u64, u64> hashShaderKey(std::string_view prefix, std::string_view vs, std::string_view fs) noexcept {
    const auto splitmix = [](u64 x) noexcept {
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31);
    };
    u64 h1 = 0xcbf29ce484222325ULL, h2 = 0x84222325cbf29ce4ULL;
    const auto feed = [&](std::string_view s) noexcept {
        for (const unsigned char ch : s) {
            h1 = (h1 ^ ch) * 0x100000001b3ULL;
            h2 = (h2 ^ (ch + 0x9eu)) * 0x100000001b3ULL;
        }
        h1 ^= 0xffULL;
        h2 ^= 0xa5ULL;
    };
    feed("lgbin-v1");
    feed(prefix);
    feed(vs);
    feed(fs);
    return {splitmix(h1 ^ (h2 >> 17)), splitmix(h2 ^ (h1 >> 23))};
}

std::string hexKey(u64 hi, u64 lo) {
    std::array<char, 33> buf{};
    std::snprintf(buf.data(), buf.size(), "%016llx%016llx", static_cast<unsigned long long>(hi), static_cast<unsigned long long>(lo));
    return std::string(buf.data(), 32);
}

bool ensureDir(const std::string& path) noexcept {
    if (path.empty())
        return false;
    struct stat st{};
    if (stat(path.c_str(), &st) == 0)
        return S_ISDIR(st.st_mode);
    std::string cur;
    cur.reserve(path.size());
    for (std::size_t i = 0; i < path.size(); ++i) {
        cur.push_back(path[i]);
        if ((path[i] == '/' && i > 0) || i + 1 == path.size())
            (void)mkdir(cur.c_str(), 0700);
    }
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool loadProgramBinary(const std::string& path, u64 keyHi, u64 keyLo, GLuint& programOut) noexcept try {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat st{};
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= static_cast<off_t>(sizeof(BinaryHeader))) {
        close(fd);
        return false;
    }
    BinaryHeader hdr{};
    if (read(fd, &hdr, sizeof(hdr)) != static_cast<ssize_t>(sizeof(hdr)) ||
        hdr.magic != 0x4C474243u || hdr.version != 1 || hdr.keyHi != keyHi || hdr.keyLo != keyLo ||
        hdr.size == 0 || hdr.size > maxProgramBinaryBytes ||
        static_cast<std::size_t>(st.st_size) != sizeof(BinaryHeader) + hdr.size) {
        close(fd);
        return false;
    }
    std::vector<unsigned char> payload(hdr.size);
    std::size_t done = 0;
    while (done < hdr.size) {
        const ssize_t n = read(fd, payload.data() + done, hdr.size - done);
        if (n <= 0) {
            close(fd);
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    close(fd);
    const GLuint id = glCreateProgram();
    if (!id)
        return false;
    glProgramBinary(id, static_cast<GLenum>(hdr.format), payload.data(), static_cast<GLsizei>(hdr.size));
    GLint ok = 0;
    glGetProgramiv(id, GL_LINK_STATUS, &ok);
    const GLenum err = glGetError();
    if (!ok || err != GL_NO_ERROR) {
        drainErrors();
        glDeleteProgram(id);
        return false;
    }
    programOut = id;
    return true;
} catch (...) {
    return false;
}

void saveProgramBinary(const std::string& dir, const std::string& path, u64 keyHi, u64 keyLo, GLuint program) noexcept try {
    GLint len = 0;
    glGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &len);
    if (len <= 0 || static_cast<std::size_t>(len) > maxProgramBinaryBytes) {
        drainErrors();
        return;
    }
    std::vector<unsigned char> payload(static_cast<std::size_t>(len));
    GLsizei written = 0;
    GLenum format = 0;
    glGetProgramBinary(program, len, &written, &format, payload.data());
    if (written <= 0 || glGetError() != GL_NO_ERROR) {
        drainErrors();
        return;
    }
    if (!ensureDir(dir))
        return;
    static u64 seq = 0;
    const std::string tmp = path + ".tmp." + std::to_string(static_cast<long>(getpid())) + "." + std::to_string(++seq);
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
        return;
    BinaryHeader hdr{};
    hdr.format = static_cast<u32>(format);
    hdr.size = static_cast<u32>(written);
    hdr.keyHi = keyHi;
    hdr.keyLo = keyLo;
    const auto writeAll = [fd](const void* data, std::size_t bytes) noexcept {
        const auto* p = static_cast<const unsigned char*>(data);
        std::size_t done = 0;
        while (done < bytes) {
            const ssize_t n = write(fd, p + done, bytes - done);
            if (n <= 0)
                return false;
            done += static_cast<std::size_t>(n);
        }
        return true;
    };
    const bool ok = writeAll(&hdr, sizeof(hdr)) && writeAll(payload.data(), static_cast<std::size_t>(written));
    const int closed = close(fd);
    if (!ok || closed != 0 || rename(tmp.c_str(), path.c_str()) != 0)
        (void)unlink(tmp.c_str());
} catch (...) {}

float blurSigmaToLodCpu(float sigma, float blurBase) noexcept {
    if (sigma <= 0.0F)
        return std::max(0.0F, 0.5F * std::log2(blurBase));
    return 0.5F * std::log2(std::max(1.0F, blurBase + (12.0F / 11.0F) * sigma * sigma));
}

// Conservative integer rectangle strictly deeper than corner radii, inner/outer refraction, the ramp of
// the blur, dispersion, ring shadow, rim/key/fill highlights, and bevel catchlight.
Rect interiorRect(const FinishBlock& b, Rect paint) noexcept {
    const auto& shape0 = b.v[FinishBlock::shape0];
    const auto& shape1 = b.v[FinishBlock::shape1];
    const auto& refr = b.v[FinishBlock::refraction];
    const auto& outer = b.v[FinishBlock::outerAndBlur];
    const auto& disp = b.v[FinishBlock::dispersion];
    const auto& rimGeo = b.v[FinishBlock::rimGeometry];
    const auto& rimSt = b.v[FinishBlock::rimStyle];
    const auto& ringGeo = b.v[FinishBlock::ringGeometry];
    const auto& keyL = b.v[FinishBlock::keyLight];
    const auto& diffL = b.v[FinishBlock::diffuseLight];
    const auto& catchL = b.v[FinishBlock::catchlight];
    const float scale = b.v[FinishBlock::frame][3];
    if (!(scale > 0.0F))
        return {};
    const float r = std::min(shape1[0], std::min(shape0[2], shape0[3])) * (shape1[1] == 0.0F ? 1.516390F : 1.0F);
    float inset = r + 1.5F;
    if (refr[0] != 0.0F)
        inset = std::max(inset, std::max(0.0F, refr[1]) * scale + 1.5F);
    inset = std::max(inset, b.v[FinishBlock::contour][1] * scale + 1.5F); // from here on the blur has one width
    if (disp[0] != 0.0F)
        inset = std::max(inset, std::max(0.0F, disp[1] + disp[2]) * scale + 1.5F);
    if (outer[2] > 0.0F) {
        if (outer[1] < outer[0])
            return {};
        inset = std::max(inset, std::max(0.0F, -outer[0]) * scale + 1.5F);
    }
    inset = std::max(inset, std::max(0.0F, rimGeo[0] + rimGeo[1]) * scale + 2.0F);
    inset = std::max(inset, std::max(keyL[0], diffL[0]) * scale + 2.0F);
    if (catchL[0] > 0.0F)
        inset = std::max(inset, 16.0F * catchL[3] + 1.5F);
    if (rimSt[2] > 0.0F) {
        const float ringShift = std::max(std::abs(ringGeo[0]), std::abs(ringGeo[1]));
        inset = std::max(inset, r + ringShift * scale + 1.5F);
        const float ringReach = 2.8284272F * std::max(ringGeo[3], 1e-6F) + std::max(ringGeo[2], 0.0F) + ringShift;
        inset = std::max(inset, ringReach * scale + 1.5F);
    }
    const double cx = static_cast<double>(paint.x0) + shape0[0], cy = static_cast<double>(paint.y0) + shape0[1];
    const auto bound = [](double v) {
        constexpr double limit = maxExtent * 2.0;
        return static_cast<i32>(std::clamp(v, -limit, limit));
    };
    return Rect{bound(std::ceil(cx - shape0[2] + inset)), bound(std::ceil(cy - shape0[3] + inset)),
                bound(std::floor(cx + shape0[2] - inset)), bound(std::floor(cy + shape0[3] - inset))}
        .clip(paint);
}
} // namespace

bool auditErrors = false;

StateGuard::StateGuard() noexcept {
    if (auditErrors)
        drainErrors(); // earlier foreign errors are not ours
    glGetIntegerv(GL_CURRENT_PROGRAM, &program_);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao_);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_);
    glGetIntegerv(GL_VIEWPORT, viewport_.data());
    glGetIntegerv(GL_BLEND_SRC_RGB, &blend_[0]);
    glGetIntegerv(GL_BLEND_DST_RGB, &blend_[1]);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &blend_[2]);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &blend_[3]);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &equation_[0]);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &equation_[1]);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask_.data());
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit_);
    for (u32 i = 0; i < texture_.size(); ++i) {
        glActiveTexture(GL_TEXTURE0 + i);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture_[i]);
        glGetIntegerv(GL_SAMPLER_BINDING, &sampler_[i]);
    }
    for (std::size_t i = 0; i < caps.size(); ++i) {
        caps_[i] = glIsEnabled(caps[i]);
        if (caps_[i])
            glDisable(caps[i]);
    }
    maskModified_ = !(mask_[0] && mask_[1] && mask_[2] && mask_[3]);
    if (maskModified_)
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

StateGuard::~StateGuard() {
    for (u32 i = static_cast<u32>(texture_.size()); i-- > 0;) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture_[i]));
        glBindSampler(i, static_cast<GLuint>(sampler_[i]));
    }
    if (unit_ != GL_TEXTURE0)
        glActiveTexture(static_cast<GLenum>(unit_));
    glUseProgram(static_cast<GLuint>(program_));
    glBindVertexArray(static_cast<GLuint>(vao_));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw_));
    glViewport(viewport_[0], viewport_[1], viewport_[2], viewport_[3]);
    if (equation_[0] != GL_FUNC_ADD || equation_[1] != GL_FUNC_ADD)
        glBlendEquationSeparate(static_cast<GLenum>(equation_[0]), static_cast<GLenum>(equation_[1]));
    if (blend_[0] != GL_ONE || blend_[1] != GL_ONE_MINUS_SRC_ALPHA ||
        blend_[2] != GL_ONE || blend_[3] != GL_ONE_MINUS_SRC_ALPHA)
        glBlendFuncSeparate(static_cast<GLenum>(blend_[0]), static_cast<GLenum>(blend_[1]), static_cast<GLenum>(blend_[2]),
                            static_cast<GLenum>(blend_[3]));
    if (maskModified_)
        glColorMask(mask_[0], mask_[1], mask_[2], mask_[3]);
    for (std::size_t i = 0; i < caps.size(); ++i) {
        if (caps_[i])
            glEnable(caps[i]);
        else if (caps[i] == GL_BLEND)
            glDisable(GL_BLEND);
    }
}

constexpr std::array<GLenum, 4> packStore{GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS};

PackGuard::PackGuard() noexcept {
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &buffer_);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_);
    for (std::size_t i = 0; i < packStore.size(); ++i) {
        glGetIntegerv(packStore[i], &store_[i]);
        glPixelStorei(packStore[i], i ? 0 : 4);
    }
}

PackGuard::~PackGuard() {
    for (std::size_t i = 0; i < packStore.size(); ++i)
        glPixelStorei(packStore[i], store_[i]);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read_));
    glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(buffer_));
}

GlesPipeline::~GlesPipeline() {
    pool.clear();
    for (auto& r : readbacks_) {
        discard(r);
        glDeleteBuffers(1, &r.buffer);
    }
    dropAtlas();
    for (const auto& programs : {finish_, cut_})
        for (const auto& p : programs)
            if (p.id)
                glDeleteProgram(p.id);
    for (const u32 id : {interior_.id, interiorCoarse_.id, interiorPlain_.id, capture_.id, captureLayer_.id, binomial_.id, luma_.id, defocus_.id, fade_.id, accent_.id, accentTone_.id})
        if (id)
            glDeleteProgram(id);
    for (const u32 id : {linear_, trilinear_})
        if (id)
            glDeleteSamplers(1, &id);
    if (vao_)
        glDeleteVertexArrays(1, &vao_);
}

void GlesPipeline::loseContext() noexcept {
    pool.forget();
    finish_ = cut_ = {};
    interior_ = interiorCoarse_ = interiorPlain_ = capture_ = captureLayer_ = binomial_ = luma_ = defocus_ = fade_ = accent_ = accentTone_ = {};
    vao_ = linear_ = trilinear_ = atlas_ = atlasFbo_ = 0;
    binaryCacheInit_ = binaryCacheReady_ = false;
    binaryCacheDir_.clear();
    binaryCacheKeyPrefix_.clear();
    cells_.clear();
    readbacks_.clear();
}

void GlesPipeline::initBinaryCache() noexcept try {
    if (binaryCacheInit_)
        return;
    binaryCacheInit_ = true;
    binaryCacheReady_ = false;
    const char* disabled = std::getenv("LUMEN_GLASS_NO_SHADER_CACHE");
    if (disabled && disabled[0] != '\0' && std::strcmp(disabled, "0") != 0)
        return;
    GLint numFormats = 0;
    glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &numFormats);
    if (numFormats <= 0)
        return;
    const char* xdg = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    if (xdg && xdg[0] != '\0')
        binaryCacheDir_ = std::string(xdg) + "/lumen-glass/shaders";
    else if (home && home[0] != '\0')
        binaryCacheDir_ = std::string(home) + "/.cache/lumen-glass/shaders";
    else
        return;
    const auto glStr = [](GLenum name) -> std::string_view {
        const auto* s = reinterpret_cast<const char*>(glGetString(name));
        return s ? std::string_view(s) : std::string_view{};
    };
    binaryCacheKeyPrefix_.clear();
    binaryCacheKeyPrefix_.append(glStr(GL_VENDOR));
    binaryCacheKeyPrefix_.push_back('\0');
    binaryCacheKeyPrefix_.append(glStr(GL_RENDERER));
    binaryCacheKeyPrefix_.push_back('\0');
    binaryCacheKeyPrefix_.append(glStr(GL_VERSION));
    binaryCacheReady_ = !binaryCacheKeyPrefix_.empty();
} catch (...) {
    binaryCacheReady_ = false;
}

Result GlesPipeline::check() noexcept {
    const GLenum e = glGetError();
    if (e == GL_NO_ERROR)
        return Result::ok;
    ++counters.errors;
    drainErrors();
    return Result::unavailable;
}

bool GlesPipeline::build(Program& out, const char* fragment, const std::string& defines, const char* vertex) noexcept try {
    initBinaryCache();
    const std::string vsSrc = vertex ? ("#version 320 es\n" + defines + vertex) : std::string(shaders::vertex);
    const std::string fsSrc = "#version 320 es\n" + defines + fragment;
    Program p;
    std::string cachePath;
    u64 keyHi = 0, keyLo = 0;
    bool loadedFromCache = false;
    if (binaryCacheReady_) {
        std::tie(keyHi, keyLo) = hashShaderKey(binaryCacheKeyPrefix_, vsSrc, fsSrc);
        cachePath = binaryCacheDir_ + "/" + hexKey(keyHi, keyLo) + ".bin";
        GLuint cachedId = 0;
        if (loadProgramBinary(cachePath, keyHi, keyLo, cachedId)) {
            p.id = cachedId;
            loadedFromCache = true;
        }
    }
    if (!loadedFromCache) {
        const auto compile = [&](GLenum type, const std::string& text) -> GLuint {
            const GLuint shader = glCreateShader(type);
            const char* source = text.c_str();
            glShaderSource(shader, 1, &source, nullptr);
            glCompileShader(shader);
            GLint ok = 0;
            glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
            if (ok)
                return shader;
            std::array<char, 1024> log{};
            glGetShaderInfoLog(shader, log.size(), nullptr, log.data());
            error_ = log.data();
            glDeleteShader(shader);
            return 0;
        };
        const GLuint vs = compile(GL_VERTEX_SHADER, vsSrc);
        const GLuint fs = vs ? compile(GL_FRAGMENT_SHADER, fsSrc) : 0;
        if (fs) {
            p.id = glCreateProgram();
            if (binaryCacheReady_)
                glProgramParameteri(p.id, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
            glAttachShader(p.id, vs);
            glAttachShader(p.id, fs);
            glLinkProgram(p.id);
            GLint ok = 0;
            glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
            if (!ok) {
                std::array<char, 1024> log{};
                glGetProgramInfoLog(p.id, log.size(), nullptr, log.data());
                error_ = log.data();
                glDeleteProgram(p.id);
                p.id = 0;
            }
        }
        glDeleteShader(vs);
        glDeleteShader(fs);
        if (!p.id)
            return false;
        if (binaryCacheReady_)
            saveProgramBinary(binaryCacheDir_, cachePath, keyHi, keyLo, p.id);
    }
    p.rect = glGetUniformLocation(p.id, "rect");
    p.extent = glGetUniformLocation(p.id, "extent");
    p.window = glGetUniformLocation(p.id, "window");
    p.origin = glGetUniformLocation(p.id, "origin");
    p.block = glGetUniformLocation(p.id, "u");
    p.aux = glGetUniformLocation(p.id, "aux");
    p.lod = glGetUniformLocation(p.id, "lod");
    p.accent = glGetUniformLocation(p.id, "a");
    glUseProgram(p.id);
    glUniform1i(glGetUniformLocation(p.id, "source"), 0);
    glUniform1i(glGetUniformLocation(p.id, "fineLevel"), 0);
    glUniform1i(glGetUniformLocation(p.id, "coarseLevel"), 1);
    glUniform1i(glGetUniformLocation(p.id, "glassTexture"), 1);
    glUniform1i(glGetUniformLocation(p.id, "covered"), 1);
    glUniform1i(glGetUniformLocation(p.id, "sharp"), 2);
    if (out.id) // compiled once more, after another one of its set had failed
        glDeleteProgram(out.id);
    out = p;
    return true;
} catch (...) {
    return false;
}

bool GlesPipeline::objects() noexcept {
    if (!vao_)
        glGenVertexArrays(1, &vao_);
    for (auto* sampler : {&linear_, &trilinear_})
        if (!*sampler) {
            glGenSamplers(1, sampler);
            glSamplerParameteri(*sampler, GL_TEXTURE_MIN_FILTER, sampler == &trilinear_ ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
            glSamplerParameteri(*sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glSamplerParameteri(*sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glSamplerParameteri(*sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
    return vao_ && linear_ && trilinear_ && (capture_.id || build(capture_, shaders::down, "#define LG_CAPTURE 1\n")) &&
        (binomial_.id || build(binomial_, shaders::down, "#define LG_CAPTURE 0\n")) &&
        (interior_.id || build(interior_, shaders::interior, "#define LG_COARSE_ONLY 0\n#define LG_PLAIN_INTERIOR 0\n")) &&
        (interiorCoarse_.id || build(interiorCoarse_, shaders::interior, "#define LG_COARSE_ONLY 1\n#define LG_PLAIN_INTERIOR 0\n")) &&
        (interiorPlain_.id || build(interiorPlain_, shaders::interior, "#define LG_COARSE_ONLY 0\n#define LG_PLAIN_INTERIOR 1\n")) &&
        lumaObjects();
}

// One 4 x 4 cell for each card of a surface, four rows of sixteen.
constexpr i32 lumaCell = 4, lumaColumns = 16, atlasWidth = lumaColumns * lumaCell,
              atlasHeight = static_cast<i32>(maxCards) / lumaColumns * lumaCell;
constexpr GLsizeiptr atlasBytes = atlasWidth * atlasHeight * 4;

bool GlesPipeline::lumaObjects() noexcept {
    if (!luma_.id && !build(luma_, shaders::luma, ""))
        return false;
    if (atlasFbo_)
        return true;
    glGenTextures(1, &atlas_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, atlas_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, atlasWidth, atlasHeight);
    glGenFramebuffers(1, &atlasFbo_);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, atlasFbo_);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, atlas_, 0);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
        return true;
    dropAtlas(); // or the next call would take it for a good one
    return false;
}

void GlesPipeline::dropAtlas() noexcept {
    if (atlasFbo_) {
        glDeleteFramebuffers(1, &atlasFbo_);
        if (deleted_)
            deleted_(atlasFbo_);
    }
    if (atlas_)
        glDeleteTextures(1, &atlas_);
    atlas_ = atlasFbo_ = 0;
}

bool GlesPipeline::prepare(u32 variant) noexcept {
    if (variant >= variantCount || !objects())
        return false;
    if (finish_[variant].id)
        return true;
    drainErrors();
    if (!defocus_.id || !fade_.id) // the glass does without
        (void)(build(captureLayer_, shaders::down, "#define LG_CAPTURE 2\n") && build(fade_, shaders::fade, "") && build(defocus_, shaders::defocus, ""));
    return build(finish_[variant], shaders::finish, "#define LG_CUT 0\n" + powerOf(variant)) && check() == Result::ok;
}

bool GlesPipeline::prepareCut(u32 variant) noexcept {
    if (!prepare(variant))
        return false;
    if (cut_[variant].id)
        return true;
    drainErrors();
    return build(cut_[variant], shaders::finish, "#define LG_CUT 1\n" + powerOf(variant)) && check() == Result::ok && prepareCut(2);
}

bool GlesPipeline::create(u32 width, u32 height, Pyramid& out) noexcept {
    drainErrors();
    const u32 mips = Pool::coarseMips(width, height);
    const auto attach = [](u32& fbo, u32 texture, u32 mip) {
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, static_cast<GLint>(mip));
        return glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    };
    for (auto* level : {&out.fine, &out.coarse}) {
        const u32 shift = level == &out.fine ? 0 : 1;
        level->width = width >> shift;
        level->height = height >> shift;
        glGenTextures(1, &level->texture);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, level->texture);
        // Ten bits: a wide blur of a dark wallpaper would band in eight.
        glTexStorage2D(GL_TEXTURE_2D, level == &out.fine ? 1 : static_cast<GLsizei>(mips), out.layer ? GL_RGBA16F : GL_RGB10_A2,
                       static_cast<GLsizei>(level->width), static_cast<GLsizei>(level->height));
        if (!attach(level->fbo, level->texture, 0))
            return false;
    }
    for (u32 mip = 1; mip < mips; ++mip)
        if (!attach(out.coarse.mipFbos[mip - 1], out.coarse.texture, mip))
            return false;
    return check() == Result::ok;
}

void GlesPipeline::destroy(Pyramid& levels) noexcept {
    for (auto* level : {&levels.fine, &levels.coarse}) {
        const auto remove = [this](u32 fbo) {
            if (!fbo)
                return;
            glDeleteFramebuffers(1, &fbo);
            if (deleted_)
                deleted_(fbo);
        };
        remove(level->fbo);
        for (const u32 fbo : level->mipFbos)
            remove(fbo);
        if (level->texture)
            glDeleteTextures(1, &level->texture);
    }
    levels = {};
}

Result GlesPipeline::reserve(const SampleKey& key, Pyramid& out) noexcept {
    if (key.tile.empty())
        return Result::invalid;
    return pool.reserve(static_cast<u32>(key.tile.x1 - key.tile.x0), static_cast<u32>(key.tile.y1 - key.tile.y0), out);
}

bool GlesPipeline::refillable(const SampleKey& key, const Pyramid& levels) const noexcept {
    return capture_.id && binomial_.id && pool.valid(levels.lease) && key.tile.x1 - key.tile.x0 == static_cast<i32>(levels.fine.width) &&
        key.tile.y1 - key.tile.y0 == static_cast<i32>(levels.fine.height);
}

void GlesPipeline::release(Pyramid& levels) noexcept { pool.release(levels); }

// Covers the bound framebuffer with one filter pass.
void GlesPipeline::draw(const Program& p, u32 texture, u32 width, u32 height) noexcept {
    const auto w = static_cast<float>(width), h = static_cast<float>(height);
    const GLenum attachment = GL_COLOR_ATTACHMENT0;
    glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, &attachment); // every texel is written
    glViewport(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glBindVertexArray(vao_);
    glUseProgram(p.id);
    glUniform4f(p.rect, 0, 0, w, h);
    glUniform2f(p.extent, w, h);
}

Result GlesPipeline::capture(const Target& target, const SampleKey& key, const Level& fine) noexcept {
    if (target.fbo == fine.fbo || target.texture == fine.texture)
        return Result::invalid;
    if (!capture_.id || !target.texture || !fine.fbo || key.read.empty())
        return Result::unavailable;
    const auto& p = capture_;
    ++counters.d1;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fine.fbo);
    glBindSampler(0, linear_);
    draw(p, target.texture, fine.width, fine.height);
    glUniform4f(p.window, static_cast<float>(key.read.x0), static_cast<float>(key.read.y0),
                static_cast<float>(key.read.x1), static_cast<float>(key.read.y1));
    glUniform2f(p.origin, static_cast<float>(key.tile.x0), static_cast<float>(key.tile.y0));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    return passed();
}

// The coarse level and then its own mips, each from the level above it.
Result GlesPipeline::reduce(const Level& fine, const Level& coarse) noexcept {
    return reduceTo(fine, coarse, Pool::coarseMips(fine.width, fine.height));
}

Result GlesPipeline::reduceTo(const Level& fine, const Level& coarse, u32 needMips) noexcept {
    if (!binomial_.id || !fine.texture || !coarse.fbo)
        return Result::unavailable;
    if (needMips == 0)
        return passed();
    ++counters.d2;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, coarse.fbo);
    glBindSampler(0, linear_);
    draw(binomial_, fine.texture, coarse.width, coarse.height);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    const u32 totalMips = Pool::coarseMips(fine.width, fine.height);
    const u32 mips = std::min(needMips, totalMips);
    if (mips > 1) {
        const GLenum attachment = GL_COLOR_ATTACHMENT0;
        glBindTexture(GL_TEXTURE_2D, coarse.texture);
        for (u32 mip = 1; mip < mips; ++mip) {
            // Reading level n - 1 while drawing to n is defined only with n out of the sampler's reach,
            // whatever framebuffer holds it. Mesa also turns compression off for an overlap.
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, static_cast<GLint>(mip - 1));
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(mip - 1));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, coarse.mipFbos[mip - 1]);
            const u32 mw = coarse.width >> mip, mh = coarse.height >> mip;
            const auto fw = static_cast<float>(mw), fh = static_cast<float>(mh);
            glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, &attachment);
            glViewport(0, 0, static_cast<GLsizei>(mw), static_cast<GLsizei>(mh));
            glUniform4f(binomial_.rect, 0, 0, fw, fh);
            glUniform2f(binomial_.extent, fw, fh);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(totalMips - 1));
    }
    return passed();
}

void GlesPipeline::paste(const Target& target, u32 picture, float over) noexcept {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.fbo);
    glViewport(0, 0, target.width, target.height);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, picture);
    glBindSampler(0, linear_);
    glBindVertexArray(vao_);
    glUseProgram(fade_.id);
    glUniform2f(fade_.extent, static_cast<float>(target.width), static_cast<float>(target.height));
    glUniform1f(fade_.lod, over);
    for (const auto& r : target.repaint) {
        glUniform4f(fade_.rect, static_cast<float>(r.x0), static_cast<float>(r.y0), static_cast<float>(r.x1), static_cast<float>(r.y1));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // what a StateGuard expects to find
}

Result GlesPipeline::layer(const Target& layer, u32 below) noexcept {
    if (!defocus_.id || !fade_.id || !captureLayer_.id || !layer.fbo || !below || below == layer.texture)
        return Result::unavailable;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, layer.fbo);
    GLint bits = 0;
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE, &bits);
    if (bits < 8)
        return Result::unavailable;
    glBlendFuncSeparate(GL_ONE, GL_ZERO, GL_ZERO, GL_ZERO);
    paste(layer, below, 1.0F);
    return passed();
}

Result GlesPipeline::fade(const Target& layer, u32 below, float over, bool first) noexcept {
    if (!fade_.id || !layer.fbo || !below || below == layer.texture)
        return Result::unavailable;
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, first ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE);
    paste(layer, below, over);
    return passed();
}

Result GlesPipeline::defocus(const Target& screen, u32 layer, float sigma) noexcept {
    constexpr float fineLevel = 1.95F * 1.95F; // variance
    constexpr i32 step = 64;                   // so that every level is half of the one above
    if (!defocus_.id || !fade_.id || !captureLayer_.id || !screen.fbo || !screen.texture || !layer || layer == screen.texture || screen.width <= 0 ||
        screen.height <= 0)
        return Result::unavailable;
    const Rect all{0, 0, screen.width, screen.height};
    const i32 width = (screen.width + step - 1) / step * step, height = (screen.height + step - 1) / step * step;
    Pyramid levels;
    // What is out of focus needs no single pixels: it starts at half the size
    auto result = sigma > 0.0F ? pool.reserve(static_cast<u32>(width / 2), static_cast<u32>(height / 2), levels, true) : Result::ok;
    const float vLod = sigma * sigma / fineLevel;
    float level = 0.0F, next = 0.0F;
    u32 totalMips = 1, lastMip = 0, needMips = 0;
    if (levels.lease) {
        totalMips = Pool::coarseMips(levels.fine.width, levels.fine.height);
        lastMip = totalMips - 1;
        level = std::min(std::floor(0.5F * std::log2(std::max(vLod, 1.0F))), static_cast<float>(lastMip));
        next = std::clamp((vLod / std::exp2(2.0F * level) - 1.0F) / 3.0F, 0.0F, 1.0F);
        const u32 lvl = static_cast<u32>(level);
        needMips = (lvl == 0 && next <= 0.0F) ? 0u : std::min(lvl + (next > 0.0F ? 1u : 0u), totalMips);

        ++counters.d1;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, levels.fine.fbo);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, screen.texture); // nothing was drawn on it since layer()
        glBindSampler(1, linear_);
        glBindSampler(0, linear_);
        draw(captureLayer_, layer, levels.fine.width, levels.fine.height);
        glUniform4f(captureLayer_.window, static_cast<float>(all.x0), static_cast<float>(all.y0), static_cast<float>(all.x1), static_cast<float>(all.y1));
        glUniform2f(captureLayer_.origin, 0, 0);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        result = reduceTo(levels.fine, levels.coarse, needMips);
    }
    if (levels.lease && result == Result::ok) {
        // One unit more than a StateGuard keeps, for the few frames that need it
        GLint texture = 0, sampler = 0;
        glActiveTexture(GL_TEXTURE2);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
        glGetIntegerv(GL_SAMPLER_BINDING, &sampler);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, screen.fbo);
        glViewport(0, 0, screen.width, screen.height);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        const std::array<u32, 3> textures{levels.fine.texture, levels.coarse.texture, layer};
        for (u32 i = 0; i < textures.size(); ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            glBindSampler(i, i == 1 ? trilinear_ : linear_);
        }
        const u32 lvl = static_cast<u32>(level);
        const u32 w0 = lvl == 0 ? levels.fine.width : std::max(1u, levels.coarse.width >> (lvl - 1));
        const u32 h0 = lvl == 0 ? levels.fine.height : std::max(1u, levels.coarse.height >> (lvl - 1));
        const u32 mip1 = std::min(lvl, lastMip);
        const u32 w1 = std::max(1u, levels.coarse.width >> mip1);
        const u32 h1 = std::max(1u, levels.coarse.height >> mip1);
        glBindVertexArray(vao_);
        glUseProgram(defocus_.id);
        glUniform2f(defocus_.extent, static_cast<float>(screen.width), static_cast<float>(screen.height));
        glUniform4f(defocus_.window, 1.0F / static_cast<float>(width), 1.0F / static_cast<float>(height), level, next);
        glUniform4f(defocus_.aux, static_cast<float>(w0), static_cast<float>(h0), static_cast<float>(w1), static_cast<float>(h1));
        glUniform1f(defocus_.lod, std::min(vLod, 1.0F));
        for (const auto& r : screen.repaint) {
            glUniform4f(defocus_.rect, static_cast<float>(r.x0), static_cast<float>(r.y0), static_cast<float>(r.x1), static_cast<float>(r.y1));
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture));
        glBindSampler(2, static_cast<GLuint>(sampler));
        result = passed();
    } else {
        glBlendFunc(GL_ONE, GL_ZERO);
        paste(screen, layer, 1.0F);
        if (const auto pasted = passed(); result == Result::ok)
            result = pasted;
    }
    release(levels);
    return result;
}

// ---- backdrop luminance --------------------------------------------------

std::optional<std::array<i32, 2>> GlesPipeline::lumaSlot(u32 card) noexcept try {
    if (!atlasFbo_ || cells_.size() >= maxCards)
        return std::nullopt;
    const i32 slot = static_cast<i32>(cells_.size());
    cells_.push_back({card, 0});
    return std::array{slot % lumaColumns * lumaCell, slot / lumaColumns * lumaCell};
} catch (...) {
    return std::nullopt;
}

// Nobody submits a cell that failed. It would be read as a card of the next surface, and samplePicture() waits for an empty atlas.
bool GlesPipeline::sampled() noexcept {
    if (passed() == Result::ok)
        return true;
    cells_.pop_back();
    return false;
}

bool GlesPipeline::sampleLuma(const SampleKey& key, Rect paint, const Level& coarse) noexcept {
    const Rect under = paint.clip(key.read);
    if (!luma_.id || !coarse.texture || under.empty() || key.tile.empty())
        return false;
    const auto cell = lumaSlot(key.card);
    if (!cell)
        return false;
    const auto x = static_cast<float>((*cell)[0]), y = static_cast<float>((*cell)[1]);
    const auto w = static_cast<float>(key.tile.x1 - key.tile.x0), h = static_cast<float>(key.tile.y1 - key.tile.y0);
    const float across = static_cast<float>(std::min(under.x1 - under.x0, under.y1 - under.y0)), along = static_cast<float>(std::max(under.x1 - under.x0, under.y1 - under.y0));
    // What lies beside a thin bar must not count for it. The levels they read spread ten pixels, so
    // the taps keep that far inside, and their texels are as wide as they lie apart (32 on a side) but
    // no wider than an eighth of the short side, and four pixels at least.
    const float inset = std::min(10.0F, across / 8), texel = std::min(along / 32, across / 8) / 4;
    const float left = static_cast<float>(under.x0 - key.tile.x0) + inset, top = static_cast<float>(under.y0 - key.tile.y0) + inset;
    const float width = static_cast<float>(under.x1 - under.x0) - 2 * inset, height = static_cast<float>(under.y1 - under.y0) - 2 * inset;

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, atlasFbo_);
    glViewport(0, 0, atlasWidth, atlasHeight);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, coarse.texture);
    glBindSampler(0, trilinear_);
    glBindVertexArray(vao_);
    glUseProgram(luma_.id);
    glUniform4f(luma_.rect, x, y, x + lumaCell, y + lumaCell);
    glUniform2f(luma_.extent, atlasWidth, atlasHeight);
    glUniform2f(luma_.origin, x, y);
    glUniform4f(luma_.window, left / w, top / h, width / w, height / h);
    glUniform1f(luma_.lod, 1 + std::log2(std::max(texel, 1.0F)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    return sampled();
}

bool GlesPipeline::samplePicture(u32 texture, u32 side) noexcept {
    if (!lumaObjects() || !texture || !cells_.empty() || side * side > maxCards)
        return false;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, atlasFbo_);
    glViewport(0, 0, atlasWidth, atlasHeight);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    glBindSampler(0, linear_);
    glBindVertexArray(vao_);
    glUseProgram(luma_.id);
    glUniform2f(luma_.extent, atlasWidth, atlasHeight);
    glUniform1f(luma_.lod, 0);
    const float part = 1.0F / static_cast<float>(side);
    for (u32 i = 0; i < side * side; ++i) {
        const auto cell = lumaSlot(i);
        if (!cell) {
            cells_.clear();
            return false;
        }
        const auto x = static_cast<float>((*cell)[0]), y = static_cast<float>((*cell)[1]);
        glUniform4f(luma_.rect, x, y, x + lumaCell, y + lumaCell);
        glUniform2f(luma_.origin, x, y);
        glUniform4f(luma_.window, static_cast<float>(i % side) * part, static_cast<float>(i / side) * part, part, part);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    if (passed() == Result::ok)
        return true;
    cells_.clear();
    return false;
}

bool GlesPipeline::submitLuma(u64 owner, std::int64_t output) noexcept try {
    if (cells_.empty())
        return false;
    // Two on the way for one surface are enough, a third replaces the older: the newest backdrop always comes back.
    Readback *free = nullptr, *oldest = nullptr;
    std::size_t mine = 0;
    for (auto& r : readbacks_)
        if (!r.fence)
            free = &r;
        else if (r.what.owner == owner) {
            ++mine;
            if (!oldest || r.order < oldest->order)
                oldest = &r;
        }
    auto* slot = mine >= 2 ? oldest : free ? free : &readbacks_.emplace_back();
    discard(*slot);
    const PackGuard guard;
    if (!slot->buffer) {
        glGenBuffers(1, &slot->buffer);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, slot->buffer);
        glBufferData(GL_PIXEL_PACK_BUFFER, atlasBytes, nullptr, GL_STREAM_READ);
    } else
        glBindBuffer(GL_PIXEL_PACK_BUFFER, slot->buffer);
    const auto count = static_cast<i32>(cells_.size());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, atlasFbo_);
    glReadPixels(0, 0, std::min(count, lumaColumns) * lumaCell, (count + lumaColumns - 1) / lumaColumns * lumaCell, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    slot->what = {owner, output, std::exchange(cells_, {})};
    slot->order = ++readbackOrder_;
    slot->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    return passed() == Result::ok && slot->fence;
} catch (...) {
    cells_.clear();
    return false;
}

std::vector<LumaRead> GlesPipeline::collectLuma(u64 patience) noexcept try {
    std::vector<LumaRead> out;
    if (!lumaPending())
        return out;
    const PackGuard guard;
    for (;;) {
        Readback* next = nullptr;
        for (auto& r : readbacks_)
            if (r.fence && (!next || r.order < next->order))
                next = &r;
        if (!next)
            break;
        const GLenum state = glClientWaitSync(next->fence, patience ? GL_SYNC_FLUSH_COMMANDS_BIT : 0, patience);
        if (state == GL_TIMEOUT_EXPIRED)
            break; // and so are all younger ones
        auto what = std::move(next->what);
        discard(*next);
        if (state != GL_ALREADY_SIGNALED && state != GL_CONDITION_SATISFIED) {
            ++counters.errors;
            continue;
        }
        const auto count = static_cast<i32>(what.cells.size());
        const i32 stride = std::min(count, lumaColumns) * lumaCell, rows = (count + lumaColumns - 1) / lumaColumns * lumaCell;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, next->buffer);
        const auto* texels = static_cast<const unsigned char*>(glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, GLsizeiptr{stride} * rows * 4, GL_MAP_READ_BIT));
        if (!texels) {
            ++counters.errors;
            continue;
        }
        for (i32 i = 0; i < count; ++i) {
            float sum = 0;
            for (i32 k = 0; k < lumaCell * lumaCell; ++k) {
                const i32 x = i % lumaColumns * lumaCell + k % lumaCell, y = i / lumaColumns * lumaCell + k / lumaCell;
                const auto* texel = texels + static_cast<std::size_t>((y * stride + x) * 4);
                const float r = static_cast<float>(texel[0]) / 255, g = static_cast<float>(texel[1]) / 255, b = static_cast<float>(texel[2]) / 255;
                // As bright as the eye takes it: Rec. 709 weighs light, not display values, or a vivid red counts as dark. Any gray is itself.
                sum += std::sqrt(0.2126F * r * r + 0.7152F * g * g + 0.0722F * b * b);
            }
            what.cells[static_cast<std::size_t>(i)].luma = std::clamp(sum / (lumaCell * lumaCell), 0.0F, 1.0F);
        }
        if (!glUnmapBuffer(GL_PIXEL_PACK_BUFFER))
            continue; // the contents were lost
        ++counters.lumaReads;
        out.push_back(std::move(what));
    }
    (void)passed();
    return out;
} catch (...) {
    return {};
}

bool GlesPipeline::lumaPending() const noexcept {
    return std::ranges::any_of(readbacks_, [](const Readback& r) { return r.fence != nullptr; });
}

void GlesPipeline::discard(Readback& r) noexcept {
    if (r.fence)
        glDeleteSync(r.fence);
    r.fence = nullptr;
}

void GlesPipeline::forgetLuma(u64 owner) noexcept {
    for (auto& r : readbacks_)
        if (r.what.owner == owner)
            r.what.owner = 0;
}

// ---- finish --------------------------------------------------------------

Result GlesPipeline::finish(const Target& target, const Island& island, const Pyramid& levels) noexcept {
    return finishWithBlock(target, island, levels,
                           finishBlock(island.lens, palettes_.get(island.lens.paletteRevision), island.paint, island.key.tile, view));
}

Result GlesPipeline::finishWithBlock(const Target& target, const Island& island, const Pyramid& levels, FinishBlock block) noexcept {
    return finishImpl(target, island, levels, std::move(block), false, false);
}

Result GlesPipeline::finishImpl(const Target& target, const Island& island, const Pyramid& levels, FinishBlock block, bool replace, bool invalidateWhole) noexcept {
    const auto& shape = block.v[FinishBlock::windowBox];
    const auto& cut = block.v[FinishBlock::windowCut];
    const bool ofWindow = cut[3] > 0;
    const auto& p = (ofWindow ? cut_ : finish_)[block.variant];
    if (!p.id || !target.fbo || target.width <= 0 || target.height <= 0)
        return Result::unavailable;
    bool any = false;
    for (const auto& r : target.repaint)
        if (!r.clip(island.paint).empty()) {
            any = true;
            break;
        }
    if (!any)
        return passed();
    const bool plate = !levels.lease;
    if (plate)
        block = plateBlock(block);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.fbo);
    if (invalidateWhole) {
        const GLenum attachment = GL_COLOR_ATTACHMENT0;
        glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, &attachment);
    }
    glViewport(0, 0, target.width, target.height);
    if (replace) {
        glDisable(GL_BLEND);
    } else {
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    const std::array<u32, 2> textures{plate ? 0 : levels.fine.texture, plate ? 0 : levels.coarse.texture};
    for (u32 i = 0; i < textures.size(); ++i) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glBindSampler(i, i ? trilinear_ : linear_);
    }
    glBindVertexArray(vao_);

    const float blurBase = block.v[FinishBlock::faceAndClamp][2];
    const float fillLod = blurSigmaToLodCpu(block.v[FinishBlock::blurFill][0], blurBase);
    const float bleedLod = blurSigmaToLodCpu(block.v[FinishBlock::bleedParams][2], blurBase);
    const float invFineW = !plate && levels.fine.width > 0 ? 1.0F / static_cast<float>(levels.fine.width) : 1.0F;
    const float invFineH = !plate && levels.fine.height > 0 ? 1.0F / static_cast<float>(levels.fine.height) : 1.0F;

    Rect inner = interior_.id && (!plate ? (levels.fine.width > 0 && levels.fine.height > 0) : true)
        ? interiorRect(block, island.paint)
        : Rect{};
    if (ofWindow) { // the slim shader knows no corners and no dimming
        const auto px = [](float v) { return static_cast<i32>(std::lround(v)); };
        const Rect window{island.paint.x0 + px(shape[0] - shape[2]), island.paint.y0 + px(shape[1] - shape[3]),
                          island.paint.x0 + px(shape[0] + shape[2]), island.paint.y0 + px(shape[1] + shape[3])};
        const i32 corner = cut[0] > 0 ? static_cast<i32>(std::ceil(cut[0])) + 2 : 0;
        const Rect across = inner.clip({window.x0, window.y0 + corner, window.x1, window.y1 - corner}),
                   along = inner.clip({window.x0 + corner, window.y0, window.x1 - corner, window.y1});
        inner = cut[2] < 1 ? Rect{} : across.area() >= along.area() ? across : along;
    }
    bool useInterior = false;
    if (!inner.empty()) {
        for (const auto& r : target.repaint)
            if (r.clip(island.paint).clip(inner).area() >= 4096) {
                useInterior = true;
                break;
            }
    }

    const auto emitQuad = [](const Program& prog, const Rect& b) noexcept {
        glUniform4f(prog.rect, static_cast<float>(b.x0), static_cast<float>(b.y0), static_cast<float>(b.x1), static_cast<float>(b.y1));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    };

    bool drawn = false;
    if (!useInterior) {
        glUseProgram(p.id);
        glUniform2f(p.extent, static_cast<float>(target.width), static_cast<float>(target.height));
        glUniform4fv(p.block, static_cast<GLsizei>(block.v.size()), block.v[0].data());
        glUniform4f(p.aux, fillLod, bleedLod, invFineW, invFineH);
        for (const auto& r : target.repaint) {
            const Rect b = r.clip(island.paint);
            if (b.empty())
                continue;
            emitQuad(p, b);
            drawn = true;
            counters.pixels += b.area();
        }
    } else {
        // Pass 1: border strips (anything outside `inner`) with full finish shader.
        bool boundFinish = false;
        const auto drawFinish = [&](const Rect& s) noexcept {
            if (s.empty())
                return;
            if (!boundFinish) {
                glUseProgram(p.id);
                glUniform2f(p.extent, static_cast<float>(target.width), static_cast<float>(target.height));
                glUniform4fv(p.block, static_cast<GLsizei>(block.v.size()), block.v[0].data());
                glUniform4f(p.aux, fillLod, bleedLod, invFineW, invFineH);
                boundFinish = true;
            }
            emitQuad(p, s);
            drawn = true;
            counters.pixels += s.area();
        };
        for (const auto& r : target.repaint) {
            const Rect b = r.clip(island.paint);
            if (b.empty())
                continue;
            const Rect ic = b.clip(inner);
            if (ic.area() < 4096) {
                drawFinish(b);
            } else {
                drawFinish({b.x0, b.y0, b.x1, ic.y0});
                drawFinish({b.x0, ic.y1, b.x1, b.y1});
                drawFinish({b.x0, ic.y0, ic.x0, ic.y1});
                drawFinish({ic.x1, ic.y0, b.x1, ic.y1});
            }
        }
        // Pass 2: flat interior rectangles with the slim interior shader.
        const auto lodAtLeast1 = [blurBase](float sigma) noexcept {
            if (sigma <= 0.0F)
                return blurBase >= 4.0F;
            return blurBase + (12.0F / 11.0F) * sigma * sigma >= 4.0F;
        };
        const auto& bW = block.v[FinishBlock::blurWidths];
        const float minW = std::min({bW[0], bW[1], bW[2], bW[3]});
        const bool hasFill = block.v[FinishBlock::blurFill][1] + block.v[FinishBlock::blurFill][2] + block.v[FinishBlock::blurFill][3] > 0.0F;
        const bool hasBleed = block.v[FinishBlock::bleedParams][3] > 0.0F;
        const bool plain = !hasFill && !hasBleed && interiorPlain_.id;
        const bool coarseOnly = !plain && !plate && interiorCoarse_.id &&
            lodAtLeast1(block.v[FinishBlock::outerAndBlur][3] * minW) &&
            (!hasFill || lodAtLeast1(block.v[FinishBlock::blurFill][0])) &&
            (!hasBleed || lodAtLeast1(block.v[FinishBlock::bleedParams][2]));
        const auto& ip = plain ? interiorPlain_ : coarseOnly ? interiorCoarse_ : interior_;
        glUseProgram(ip.id);
        glUniform2f(ip.extent, static_cast<float>(target.width), static_cast<float>(target.height));
        glUniform4fv(ip.block, static_cast<GLsizei>(block.v.size()), block.v[0].data());
        glUniform4f(ip.aux, coarseOnly ? fillLod - 1.0F : fillLod, coarseOnly ? bleedLod - 1.0F : bleedLod, invFineW, invFineH);
        for (const auto& r : target.repaint) {
            const Rect ic = r.clip(island.paint).clip(inner);
            if (ic.area() < 4096)
                continue;
            emitQuad(ip, ic);
            drawn = true;
            counters.pixels += ic.area();
        }
    }
    counters.finish += drawn;
    counters.plates += drawn && plate;
    return passed();
}

// ---- window accents ------------------------------------------------------

bool GlesPipeline::prepareAccent() noexcept {
    if (accent_.id && accentTone_.id)
        return true;
    if (!prepare(1))
        return false;
    drainErrors();
    return build(accent_, shaders::windowAccent, "#define LG_ACCENT_TONE 0\n", shaders::accentVertex) &&
        build(accentTone_, shaders::accentTone, "#define LG_ACCENT_TONE 1\n", shaders::accentVertex) &&
        check() == Result::ok;
}

void GlesPipeline::release(AccentGlass& glass) noexcept {
    if (glass.fbo) {
        glDeleteFramebuffers(1, &glass.fbo);
        if (deleted_)
            deleted_(glass.fbo);
    }
    if (glass.texture) {
        glDeleteTextures(1, &glass.texture);
        pool.refund(glass.bytes());
    }
    glass = {};
}

Result GlesPipeline::renderAccent(AccentGlass& glass, const Island& island, const Pyramid& levels, const FinishBlock& block, Region parts) noexcept {
    const auto at = island.paint;
    if (at.empty() || !levels.lease || !finish_[block.variant].id)
        return Result::unavailable;
    const i32 w = at.x1 - at.x0, h = at.y1 - at.y0;
    constexpr i32 grid = 64; // a window that is being resized does not need a new one every frame
    const i32 width = (w + grid - 1) / grid * grid, height = (h + grid - 1) / grid * grid;
    const Rect whole{0, 0, w, h};
    const bool fresh = glass.width != width || glass.height != height;
    if (fresh) {
        release(glass);
        if (!pool.charge(AccentGlass::cost(width, height)))
            return Result::overBudget;
        drainErrors();
        glass.width = width;
        glass.height = height;
        glGenTextures(1, &glass.texture);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, glass.texture);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
        glGenFramebuffers(1, &glass.fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, glass.fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, glass.texture, 0);
        if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE || check() != Result::ok) {
            release(glass);
            return Result::unavailable;
        }
        parts = std::span{&whole, 1};
    }
    // Without window-corner discards, every pixel in `parts` is overwritten directly with blending disabled,
    // avoiding scissor queries, clear passes, and read-modify-write blend bandwidth on the private texture.
    const auto& cut = block.v[FinishBlock::windowCut];
    const bool canReplace = !(cut[3] > 0.0F && cut[0] > 0.0F);
    if (!canReplace) {
        std::array<i32, 4> scissor{};
        glGetIntegerv(GL_SCISSOR_BOX, scissor.data());
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, glass.fbo);
        glEnable(GL_SCISSOR_TEST);
        constexpr std::array<float, 4> nothing{};
        for (const auto& part : parts)
            if (const auto r = part.clip(whole); !r.empty()) {
                glScissor(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
                glClearBufferfv(GL_COLOR, 0, nothing.data());
            }
        glDisable(GL_SCISSOR_TEST);
        glScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
    }
    const bool coversWhole = parts.size() == 1 && parts[0].clip(whole) == whole;

    auto here = block;
    here.v[FinishBlock::frame][0] -= static_cast<float>(at.x0);
    here.v[FinishBlock::frame][1] -= static_cast<float>(at.y0);
    Island moved = island;
    moved.paint = whole;
    ++counters.glasses;
    return finishImpl({glass.fbo, glass.texture, width, height, {}, parts}, moved, levels, here, canReplace, canReplace && coversWhole);
}

Result GlesPipeline::drawAccent(const Target& target, Region parts, u32 window, const AccentGlass& glass, const AccentBlock& block) noexcept {
    if (!accent_.id || !target.fbo || !window || !glass.texture || target.width <= 0 || target.height <= 0)
        return Result::unavailable;
    bool any = false;
    for (const auto& part : parts) {
        for (const auto& r : target.repaint)
            if (!r.clip(part).empty()) {
                any = true;
                break;
            }
        if (any)
            break;
    }
    if (!any)
        return passed();
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.fbo);
    glViewport(0, 0, target.width, target.height);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    for (u32 i = 0; i < 2; ++i) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, i ? glass.texture : window);
        glBindSampler(i, linear_);
    }
    glBindVertexArray(vao_);
    glUseProgram(accent_.id);
    glUniform2f(accent_.extent, static_cast<float>(target.width), static_cast<float>(target.height));
    glUniform4fv(accent_.accent, static_cast<GLsizei>(block.v.size()), block.v[0].data());
    bool drawn = false;
    for (const auto& part : parts)
        for (const auto& r : target.repaint)
            if (const auto b = r.clip(part); !b.empty()) {
                glUniform4f(accent_.rect, static_cast<float>(b.x0), static_cast<float>(b.y0), static_cast<float>(b.x1), static_cast<float>(b.y1));
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                drawn = true;
            }
    counters.accents += drawn;
    return passed();
}

bool GlesPipeline::sampleAccent(u32 card, u32 window, const AccentBlock& block) noexcept {
    if (!accentTone_.id || !window)
        return false;
    const auto cell = lumaSlot(card);
    if (!cell)
        return false;
    const auto x = static_cast<float>((*cell)[0]), y = static_cast<float>((*cell)[1]);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, atlasFbo_);
    glViewport(0, 0, atlasWidth, atlasHeight);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, window);
    glBindSampler(0, linear_);
    glBindVertexArray(vao_);
    glUseProgram(accentTone_.id);
    glUniform4f(accentTone_.rect, x, y, x + lumaCell, y + lumaCell);
    glUniform2f(accentTone_.extent, atlasWidth, atlasHeight);
    glUniform4fv(accentTone_.accent, static_cast<GLsizei>(block.v.size()), block.v[0].data());
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    return sampled();
}

} // namespace lumen::glass
