#include "gl.hpp"

#include "shaders.hpp"

#include <GLES3/gl32.h>

namespace lumen::glass {

namespace {
constexpr std::array<GLenum, 5> caps{GL_SCISSOR_TEST, GL_BLEND, GL_STENCIL_TEST, GL_DEPTH_TEST, GL_CULL_FACE};

void drainErrors() noexcept { // bounded: a lost context reports forever
    for (int i = 0; i < 8 && glGetError() != GL_NO_ERROR; ++i) {}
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
    glGetIntegerv(GL_SCISSOR_BOX, scissor_.data());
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
        glDisable(caps[i]);
    }
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

StateGuard::~StateGuard() {
    for (u32 i = 0; i < texture_.size(); ++i) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture_[i]));
        glBindSampler(i, static_cast<GLuint>(sampler_[i]));
    }
    glActiveTexture(static_cast<GLenum>(unit_));
    glUseProgram(static_cast<GLuint>(program_));
    glBindVertexArray(static_cast<GLuint>(vao_));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw_));
    glViewport(viewport_[0], viewport_[1], viewport_[2], viewport_[3]);
    glScissor(scissor_[0], scissor_[1], scissor_[2], scissor_[3]);
    glBlendEquationSeparate(static_cast<GLenum>(equation_[0]), static_cast<GLenum>(equation_[1]));
    glBlendFuncSeparate(static_cast<GLenum>(blend_[0]), static_cast<GLenum>(blend_[1]), static_cast<GLenum>(blend_[2]),
                        static_cast<GLenum>(blend_[3]));
    glColorMask(mask_[0], mask_[1], mask_[2], mask_[3]);
    for (std::size_t i = 0; i < caps.size(); ++i)
        if (caps_[i])
            glEnable(caps[i]);
        else
            glDisable(caps[i]);
}

GlesPipeline::~GlesPipeline() {
    pool.clear();
    for (auto& p : finish_)
        if (p.id)
            glDeleteProgram(p.id);
    for (const u32 id : {capture_.id, binomial_.id})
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
    finish_ = {};
    capture_ = binomial_ = {};
    vao_ = linear_ = trilinear_ = 0;
}

Result GlesPipeline::check() noexcept {
    const GLenum e = glGetError();
    if (e == GL_NO_ERROR)
        return Result::ok;
    ++counters.errors;
    drainErrors();
    return Result::unavailable;
}

bool GlesPipeline::build(Program& out, const char* fragment, const std::string& defines) noexcept try {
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
    const GLuint vs = compile(GL_VERTEX_SHADER, shaders::vertex);
    const GLuint fs = vs ? compile(GL_FRAGMENT_SHADER, "#version 320 es\n" + defines + fragment) : 0;
    Program p;
    if (fs) {
        p.id = glCreateProgram();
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
    p.rect = glGetUniformLocation(p.id, "rect");
    p.extent = glGetUniformLocation(p.id, "extent");
    p.window = glGetUniformLocation(p.id, "window");
    p.origin = glGetUniformLocation(p.id, "origin");
    p.block = glGetUniformLocation(p.id, "u");
    glUseProgram(p.id);
    glUniform1i(glGetUniformLocation(p.id, "source"), 0);
    glUniform1i(glGetUniformLocation(p.id, "halfLevel"), 0);
    glUniform1i(glGetUniformLocation(p.id, "quarterLevel"), 1);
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
        (binomial_.id || build(binomial_, shaders::down, "#define LG_CAPTURE 0\n"));
}

bool GlesPipeline::prepare(u32 variant) noexcept {
    if (variant >= variantCount || !objects())
        return false;
    if (finish_[variant].id)
        return true;
    drainErrors();
    const std::string defines = "#define LG_POWER " + std::to_string(variant == 2 ? 0 : 2 * (variant + 1)) + "\n";
    return build(finish_[variant], shaders::finish, defines) && check() == Result::ok;
}

bool GlesPipeline::create(u32 width, u32 height, Pyramid& out) noexcept {
    drainErrors();
    const u32 mips = Pool::quarterMips(width, height);
    const auto attach = [](u32& fbo, u32 texture, u32 mip) {
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, static_cast<GLint>(mip));
        return glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    };
    for (auto* level : {&out.half, &out.quarter}) {
        const u32 shift = level == &out.half ? 1 : 2;
        level->width = width >> shift;
        level->height = height >> shift;
        glGenTextures(1, &level->texture);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, level->texture);
        // Ten bits: a wide blur of a dark wallpaper would band in eight.
        glTexStorage2D(GL_TEXTURE_2D, level == &out.half ? 1 : static_cast<GLsizei>(mips), GL_RGB10_A2,
                       static_cast<GLsizei>(level->width), static_cast<GLsizei>(level->height));
        if (!attach(level->fbo, level->texture, 0))
            return false;
    }
    for (u32 mip = 1; mip < mips; ++mip)
        if (!attach(out.quarter.mipFbos[mip - 1], out.quarter.texture, mip))
            return false;
    return check() == Result::ok;
}

void GlesPipeline::destroy(Pyramid& levels) noexcept {
    for (auto* level : {&levels.half, &levels.quarter}) {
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
    return capture_.id && binomial_.id && pool.valid(levels.lease) && key.tile.x1 - key.tile.x0 == static_cast<i32>(levels.half.width * 2) &&
        key.tile.y1 - key.tile.y0 == static_cast<i32>(levels.half.height * 2);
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

Result GlesPipeline::downHalf(const Target& target, const SampleKey& key, const Level& half) noexcept {
    if (target.fbo == half.fbo || target.texture == half.texture)
        return Result::invalid;
    if (!capture_.id || !target.texture || !half.fbo || key.read.empty())
        return Result::unavailable;
    ++counters.d1;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, half.fbo);
    glBindSampler(0, linear_);
    draw(capture_, target.texture, half.width, half.height);
    glUniform4f(capture_.window, static_cast<float>(key.read.x0), static_cast<float>(key.read.y0),
                static_cast<float>(key.read.x1), static_cast<float>(key.read.y1));
    glUniform2f(capture_.origin, static_cast<float>(key.tile.x0), static_cast<float>(key.tile.y0));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    return passed();
}

// The quarter level and then its own mips, each from the level above it.
Result GlesPipeline::downQuarter(const Level& half, const Level& quarter) noexcept {
    if (!binomial_.id || !half.texture || !quarter.fbo)
        return Result::unavailable;
    ++counters.d2;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, quarter.fbo);
    glBindSampler(0, linear_);
    draw(binomial_, half.texture, quarter.width, quarter.height);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    const u32 mips = Pool::quarterMips(quarter.width * 4ULL, quarter.height * 4ULL);
    for (u32 mip = 1; mip < mips; ++mip) {
        glBindTexture(GL_TEXTURE_2D, quarter.texture);
        // Reading level n - 1 while drawing to n is defined only with n out of the sampler's reach,
        // whatever framebuffer holds it. Mesa also turns compression off for an overlap.
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, static_cast<GLint>(mip - 1));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(mip - 1));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, quarter.mipFbos[mip - 1]);
        draw(binomial_, quarter.texture, quarter.width >> mip, quarter.height >> mip);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glBindTexture(GL_TEXTURE_2D, quarter.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(mips - 1));
    return passed();
}

Result GlesPipeline::finish(const Target& target, const Island& island, const Pyramid& levels) noexcept {
    auto block = finishBlock(island.lens, palettes_.get(island.lens.paletteRevision), island.paint, island.key.tile, view);
    const auto& p = finish_[block.variant];
    if (!p.id || !target.fbo || target.width <= 0 || target.height <= 0)
        return Result::unavailable;
    const bool plate = !levels.lease;
    if (plate)
        block = plateBlock(block);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.fbo);
    glViewport(0, 0, target.width, target.height);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    const std::array<u32, 2> textures{plate ? 0 : levels.half.texture, plate ? 0 : levels.quarter.texture};
    for (u32 i = 0; i < textures.size(); ++i) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glBindSampler(i, i ? trilinear_ : linear_);
    }
    glBindVertexArray(vao_);
    glUseProgram(p.id);
    glUniform2f(p.extent, static_cast<float>(target.width), static_cast<float>(target.height));
    glUniform4fv(p.block, static_cast<GLsizei>(block.v.size()), block.v[0].data());
    bool drawn = false;
    for (const auto& r : target.repaint) {
        const Rect b = r.clip(island.paint);
        if (b.empty())
            continue;
        glUniform4f(p.rect, static_cast<float>(b.x0), static_cast<float>(b.y0), static_cast<float>(b.x1), static_cast<float>(b.y1));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        drawn = true;
        counters.pixels += b.area();
    }
    counters.finish += drawn;
    counters.plates += drawn && plate;
    return passed();
}

} // namespace lumen::glass
