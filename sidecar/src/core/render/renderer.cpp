#include <cstring>

#include <png.h>

#include "../log.hpp"
#include "renderer.hpp"

namespace {
constexpr auto vs_src = R"(
attribute vec2 a_pos;
attribute vec4 a_color;
attribute vec2 a_uv;
uniform vec4 u_xf; // ndc = pos * xf.xy + xf.zw
varying vec4 v_color;
varying vec2 v_uv;
void main() {
    gl_Position = vec4(a_pos * u_xf.xy + u_xf.zw, 0.0, 1.0);
    v_color     = a_color;
    v_uv        = a_uv;
}
)";

// GL_ALPHA textures (glyph atlas, the 1x1 white): only alpha modulates.
// u_rgb = 1 (RGB images): the texture color is multiplied by the vertex color.
constexpr auto fs_src = R"(
precision mediump float;
uniform sampler2D u_tex;
uniform float u_alpha;
uniform float u_rgb;
varying vec4 v_color;
varying vec2 v_uv;
void main() {
    vec4 t = texture2D(u_tex, v_uv);
    gl_FragColor = vec4(v_color.rgb * mix(vec3(1.0), t.rgb, u_rgb), v_color.a * u_alpha * t.a);
}
)";

auto compile(const GLenum type, const char* const src) -> GLuint {
    const auto s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    auto ok = GLint(0);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if(!ok) {
        auto log = std::array<char, 1024>();
        glGetShaderInfoLog(s, log.size(), nullptr, log.data());
        LOG_ERROR(logger, "shader compile failed: {}", log.data());
        glDeleteShader(s);
        return 0;
    }
    return s;
}
} // namespace

auto Renderer::init(const int lw, const int lh) -> bool {
    logical_w = lw;
    logical_h = lh;

    const auto* const ext = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if(ext == nullptr || std::strstr(ext, "GL_OES_element_index_uint") == nullptr) {
        LOG_WARN(logger, "GL_OES_element_index_uint missing: indexed draws will fail");
    }

    const auto vs = compile(GL_VERTEX_SHADER, vs_src);
    const auto fs = compile(GL_FRAGMENT_SHADER, fs_src);
    if(vs == 0 || fs == 0) {
        return false;
    }
    program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glBindAttribLocation(program, 0, "a_pos");
    glBindAttribLocation(program, 1, "a_color");
    glBindAttribLocation(program, 2, "a_uv");
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    auto ok = GLint(0);
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if(!ok) {
        LOG_ERROR(logger, "shader link failed");
        return false;
    }
    glUseProgram(program);
    u_xf    = glGetUniformLocation(program, "u_xf");
    u_alpha = glGetUniformLocation(program, "u_alpha");
    u_rgb   = glGetUniformLocation(program, "u_rgb");
    glUniform1f(u_alpha, 1.f);
    glUniform1f(u_rgb, 0.f);
    glUniform1i(glGetUniformLocation(program, "u_tex"), 0);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);

    const auto px = uint8_t(255);
    glGenTextures(1, &white);
    glBindTexture(GL_TEXTURE_2D, white);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, 1, 1, 0, GL_ALPHA, GL_UNSIGNED_BYTE, &px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    // aa_rect: opaque 2x2 inside a transparent ring, filtered: sampled at the
    // texel centres it gives the 1px ramps of a box-filtered edge
    auto aa_px = std::array<uint8_t, 16>();
    for(auto i = 0; i < 16; i += 1) {
        aa_px[size_t(i)] = (i % 4 == 1 || i % 4 == 2) && (i / 4 == 1 || i / 4 == 2) ? 255 : 0;
    }
    glGenTextures(1, &aa_tex);
    glBindTexture(GL_TEXTURE_2D, aa_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, 4, 4, 0, GL_ALPHA, GL_UNSIGNED_BYTE, aa_px.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    return true;
}

auto Renderer::deinit() -> void {
    if(program != 0) {
        glDeleteProgram(program);
        glDeleteTextures(1, &white);
        glDeleteTextures(1, &aa_tex);
        program = 0;
    }
}

auto Renderer::begin_frame(const int w, const int h, const bool stretch) -> void {
    out_w = w;
    out_h = h;
    if(stretch) {
        vx = 0;
        vy = 0;
        vw = float(w);
        vh = float(h);
    } else {
        // fit, keeping the aspect ratio (letterboxed)
        const auto s = std::min(float(w) / logical_w, float(h) / logical_h);
        vw           = std::round(logical_w * s);
        vh           = std::round(logical_h * s);
        vx           = std::floor((w - vw) / 2);
        vy           = std::floor((h - vh) / 2);
    }
    glDisable(GL_SCISSOR_TEST);
    clip_rect.reset();
    glViewport(0, 0, w, h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport(GLint(vx), GLint(h - vy - vh), GLsizei(vw), GLsizei(vh));
    glUniform4f(u_xf, 2.f / logical_w, -2.f / logical_h, -1.f, 1.f);
    set_alpha(1);
}

auto Renderer::aa_rect(const float x, const float y, const float w, const float h, const Color c) const -> void {
    // 3x3 quads: 1px ramps centred on each edge, flat inside (w, h >= 1)
    const float xs[4] = {x - .5f, x + .5f, x + w - .5f, x + w + .5f};
    const float ys[4] = {y - .5f, y + .5f, y + h - .5f, y + h + .5f};
    const float uv[4] = {.125f, .375f, .625f, .875f}; // the texel centres
    const auto  fc    = c.fcolor();
    auto        v     = std::array<Vertex, 16>();
    for(auto j = 0; j < 4; j += 1) {
        for(auto i = 0; i < 4; i += 1) {
            v[size_t(j * 4 + i)] = Vertex{{xs[i], ys[j]}, fc, {uv[i], uv[j]}};
        }
    }
    auto idx = std::array<int, 54>();
    auto n   = size_t(0);
    for(auto j = 0; j < 3; j += 1) {
        for(auto i = 0; i < 3; i += 1) {
            const auto k = j * 4 + i;
            for(const auto d : {0, 1, 5, 0, 5, 4}) {
                idx[n++] = k + d;
            }
        }
    }
    geometry(v.data(), 16, idx.data(), 54, aa_tex);
}

auto Renderer::set_alpha(const float a) const -> void {
    if(a != alpha) {
        alpha = a;
        glUniform1f(u_alpha, a);
    }
}

auto Renderer::geometry(const Vertex* const v, const int nv, const int* const idx, const int ni, const GLuint tex, const bool rgb) const -> void {
    if(nv == 0) {
        return;
    }
    glBindTexture(GL_TEXTURE_2D, tex != 0 ? tex : white);
    if(rgb != rgb_on) {
        rgb_on = rgb;
        glUniform1f(u_rgb, rgb ? 1.f : 0.f);
    }
    constexpr auto stride = GLsizei(sizeof(Vertex));
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, stride, &v->position);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, &v->color);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, &v->tex_coord);
    if(idx == nullptr) {
        glDrawArrays(GL_TRIANGLES, 0, nv);
    } else {
        glDrawElements(GL_TRIANGLES, ni, GL_UNSIGNED_INT, idx);
    }
}

auto Renderer::upload_rgb(GLuint& tex, const int w, const int h, const uint8_t* const px, const GLenum format) const -> void {
    if(tex == 0) {
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); // NPOT on GLES2
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GLint(format), w, h, 0, format, GL_UNSIGNED_BYTE, px);
}

auto Renderer::clip(const Rect* const rect) const -> void {
    if(rect == nullptr) {
        clip_rect.reset();
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    clip_rect     = *rect;
    const auto sx = vw / logical_w;
    const auto sy = vh / logical_h;
    const auto x0 = std::lround(vx + rect->x * sx);
    const auto x1 = std::lround(vx + (rect->x + rect->w) * sx);
    const auto y0 = std::lround(vy + rect->y * sy);
    const auto y1 = std::lround(vy + (rect->y + rect->h) * sy);
    glEnable(GL_SCISSOR_TEST);
    glScissor(GLint(x0), GLint(out_h - y1), GLsizei(x1 - x0), GLsizei(y1 - y0));
}

auto Renderer::save_png(const std::string& path) const -> bool {
    auto px = std::vector<uint8_t>(size_t(out_w) * out_h * 4);
    glReadPixels(0, 0, out_w, out_h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    auto image    = png_image{};
    image.version = PNG_IMAGE_VERSION;
    image.width   = png_uint_32(out_w);
    image.height  = png_uint_32(out_h);
    image.format  = PNG_FORMAT_RGBA;
    for(auto i = size_t(3); i < px.size(); i += 4) {
        px[i] = 255; // the framebuffer may carry alpha; the PNG should not
    }
    // negative stride: GL rows are bottom-up
    if(png_image_write_to_file(&image, path.c_str(), 0, px.data(), -png_int_32(out_w * 4), nullptr) == 0) {
        LOG_WARN(logger, "save png {}: {}", path, image.message);
        return false;
    }
    return true;
}
