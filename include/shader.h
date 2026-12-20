#pragma once
#include <glad/glad.h>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>

class Program {
    GLuint id = glCreateProgram();

    void check(GLuint object, bool linking, const std::string& name) {
        auto status = linking ? glGetProgramiv : glGetShaderiv;
        GLint ok = 0;
        status(object, linking ? GL_LINK_STATUS : GL_COMPILE_STATUS, &ok);
        if (ok) return;
        GLint length = 0;
        status(object, GL_INFO_LOG_LENGTH, &length);
        std::string log(length + 1, '\0');
        (linking ? glGetProgramInfoLog : glGetShaderInfoLog)(object, length, nullptr, log.data());
        throw std::runtime_error(name + "\n" + log);
    }

public:
    Program(const std::filesystem::path& directory,
            std::initializer_list<std::pair<GLenum, const char*>> stages) {
        try {
            for (auto [type, file] : stages) {
                const auto path = directory / file;
                std::ifstream input(path);
                if (!input) throw std::runtime_error("Cannot open " + path.string());
                std::string source(std::istreambuf_iterator<char>{input}, {});
                const char* text = source.c_str();
                GLuint shader = glCreateShader(type);
                glAttachShader(id, shader);
                glDeleteShader(shader); // Defer deletion until program destruction.
                glShaderSource(shader, 1, &text, nullptr);
                glCompileShader(shader);
                check(shader, false, file);
            }
            glLinkProgram(id);
            check(id, true, "Link failed");
        } catch (...) {
            glDeleteProgram(id);
            throw;
        }
    }
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;
    ~Program() { glDeleteProgram(id); }
    void use() const { glUseProgram(id); }
};
