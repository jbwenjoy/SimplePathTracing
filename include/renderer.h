#pragma once
#include "shader.h"
#include "camera.h"
#include <glm/gtc/type_ptr.hpp>
#include <stb_image_write.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

inline void checkGL() {
    if (const auto error = glGetError())
        throw std::runtime_error("OpenGL error " + std::to_string(error));
}

class Renderer {
    enum Target { History, Guide, Ping, Pong, Display, Count };
    const int width, height;
    Program trace, filter, display;
    std::array<GLuint, Count> textures{};
    GLuint vao = 0, fbo = 0;
    unsigned samples = 0;

    void bind(int unit, Target target) const {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, textures[target]);
    }
    void dispatch() const {
        glDispatchCompute((width + 7) / 8, (height + 7) / 8, 1);
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    }

    Target denoise() const {
        filter.use();
        bind(1, Guide);
        Target source = History;
        const float strength = 0.08f + 1.25f / std::sqrt(float(samples));
        glUniform1f(1, strength);
        for (int step = 1; step <= 4; step *= 2) {
            Target dest = source == Ping ? Pong : Ping;
            bind(0, source);
            glBindImageTexture(2, textures[dest], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
            glUniform1i(0, step);
            dispatch();
            source = dest;
        }
        return source;
    }

public:
    Renderer(const std::filesystem::path& dir, int w, int h)
        : width(w), height(h),
          trace(dir, {{GL_COMPUTE_SHADER, "pathtracing.comp"}}),
          filter(dir, {{GL_COMPUTE_SHADER, "denoise.comp"}}),
          display(dir, {{GL_VERTEX_SHADER, "pathtracing.vert"}, {GL_FRAGMENT_SHADER, "pathtracing.frag"}}) {
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenTextures(Count, textures.data());
        for (int i = 0; i < Count; ++i) {
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            GLenum format = i == History ? GL_RGBA32F : (i == Display ? GL_RGBA8 : GL_RGBA16F);
            glTexStorage2D(GL_TEXTURE_2D, 1, format, width, height);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glBindImageTexture(0, textures[History], 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA32F);
        glBindImageTexture(1, textures[Guide], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA16F);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[Display], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("Incomplete output framebuffer");
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        checkGL();
    }
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer() {
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(Count, textures.data());
        glDeleteVertexArrays(1, &vao);
    }

    unsigned spp() const { return samples; }
    void reset() { samples = 0; }

    void accumulate(const Camera& camera, int depth, bool direct, int count) {
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        trace.use();
        glUniform1i(1, depth);
        glUniform3fv(2, 1, glm::value_ptr(camera.position));
        glUniformMatrix3fv(3, 1, GL_FALSE, glm::value_ptr(camera.basis(float(width) / height)));
        glUniform1i(6, direct);
        for (int i = 0; i < count; ++i) {
            glUniform1ui(0, samples++);
            dispatch();
        }
    }

    void compose(bool filtered, float exposure) const {
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        bind(0, filtered ? denoise() : History);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, width, height);
        display.use();
        glUniform1f(0, exposure);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        checkGL();
    }

    void present(int w, int h) const {
        const double scale = std::min(double(w) / width, double(h) / height);
        const int x = (w - int(width * scale)) / 2;
        const int y = (h - int(height * scale)) / 2;
        glClear(GL_COLOR_BUFFER_BIT);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        glBlitFramebuffer(0, 0, width, height, x, y, w - x, h - y, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    }

    void save(const std::string& path) const {
        std::vector<unsigned char> pixels(size_t(width) * height * 4);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        checkGL();
        stbi_flip_vertically_on_write(1);
        if (!stbi_write_png(path.c_str(), width, height, 4, pixels.data(), width * 4))
            throw std::runtime_error("Cannot write " + path);
        std::cout << "Saved " << path << '\n';
    }

    // Validate the actual HDR history before tone mapping can hide invalid values.
    double meanRadiance() const {
        std::vector<float> rgb(size_t(width) * height * 3);
        bind(0, History);
        glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGB, GL_FLOAT, rgb.data());
        checkGL();
        double sum = 0;
        for (float value : rgb) {
            if (!std::isfinite(value) || value < 0)
                throw std::runtime_error("Invalid HDR pixel");
            sum += value;
        }
        return sum / rgb.size();
    }
};
