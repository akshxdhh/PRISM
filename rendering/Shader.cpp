#include "rendering/Shader.hpp"

#include "utils/Log.hpp"

#include <glad/gl.h>

#include <fstream>
#include <sstream>
#include <utility>

namespace prism::rendering {

namespace {

utils::Result<std::string> readTextFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::in);
    if (!file.is_open()) {
        return utils::Error{
            .code = utils::ErrorCode::FileNotFound,
            .message = "Unable to open shader file: " + path.string(),
            .context = "Shader::loadFromFiles"
        };
    }
    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

utils::Result<std::uint32_t> compileStage(GLenum type, const std::string& source, const char* label) {
    const GLuint shader = glCreateShader(type);
    if (shader == 0) {
        return utils::Error{
            .code = utils::ErrorCode::ShaderCompileError,
            .message = std::string("glCreateShader failed for ") + label,
            .context = "Shader::compileStage"
        };
    }

    const char* srcPtr = source.c_str();
    glShaderSource(shader, 1, &srcPtr, nullptr);
    glCompileShader(shader);

    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled != GL_TRUE) {
        GLint logLen = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &logLen);
        std::string infoLog(static_cast<std::size_t>(logLen > 1 ? logLen : 1), '\0');
        glGetShaderInfoLog(shader, logLen, nullptr, infoLog.data());
        glDeleteShader(shader);
        return utils::Error{
            .code = utils::ErrorCode::ShaderCompileError,
            .message = std::string(label) + " compile failed: " + infoLog,
            .context = "Shader::compileStage"
        };
    }

    return static_cast<std::uint32_t>(shader);
}

}  // namespace

Shader::~Shader() {
    destroy();
}

Shader::Shader(Shader&& other) noexcept
    : programId_(std::exchange(other.programId_, 0)),
      uniformCache_(std::move(other.uniformCache_)) {}

Shader& Shader::operator=(Shader&& other) noexcept {
    if (this != &other) {
        destroy();
        programId_ = std::exchange(other.programId_, 0);
        uniformCache_ = std::move(other.uniformCache_);
    }
    return *this;
}

utils::Result<void> Shader::loadFromFiles(
    const std::filesystem::path& vertexPath,
    const std::filesystem::path& fragmentPath
) {
    auto vertSrc = readTextFile(vertexPath);
    if (!vertSrc) {
        return vertSrc.error();
    }
    auto fragSrc = readTextFile(fragmentPath);
    if (!fragSrc) {
        return fragSrc.error();
    }
    return loadFromSource(vertSrc.value(), fragSrc.value());
}

utils::Result<void> Shader::loadFromSource(
    const std::string& vertexSource,
    const std::string& fragmentSource
) {
    auto vert = compileStage(GL_VERTEX_SHADER, vertexSource, "vertex");
    if (!vert) {
        return vert.error();
    }

    auto frag = compileStage(GL_FRAGMENT_SHADER, fragmentSource, "fragment");
    if (!frag) {
        glDeleteShader(vert.value());
        return frag.error();
    }

    const GLuint program = glCreateProgram();
    glAttachShader(program, vert.value());
    glAttachShader(program, frag.value());
    glLinkProgram(program);

    glDeleteShader(vert.value());
    glDeleteShader(frag.value());

    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        GLint logLen = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &logLen);
        std::string infoLog(static_cast<std::size_t>(logLen > 1 ? logLen : 1), '\0');
        glGetProgramInfoLog(program, logLen, nullptr, infoLog.data());
        glDeleteProgram(program);
        return utils::Error{
            .code = utils::ErrorCode::ShaderCompileError,
            .message = "Shader link failed: " + infoLog,
            .context = "Shader::loadFromSource"
        };
    }

    destroy();
    programId_ = static_cast<std::uint32_t>(program);
    return utils::Result<void>::ok();
}

void Shader::destroy() noexcept {
    if (programId_ != 0) {
        glDeleteProgram(programId_);
        programId_ = 0;
    }
    uniformCache_.clear();
}

void Shader::bind() const noexcept {
    glUseProgram(programId_);
}

void Shader::unbind() noexcept {
    glUseProgram(0);
}

int Shader::resolveUniformLocation(const char* name) const noexcept {
    if (programId_ == 0 || name == nullptr) {
        return -1;
    }
    const auto it = uniformCache_.find(name);
    if (it != uniformCache_.end()) {
        return it->second;
    }
    const GLint loc = glGetUniformLocation(programId_, name);
    uniformCache_.emplace(name, static_cast<int>(loc));
    return static_cast<int>(loc);
}

void Shader::setInt(const char* name, int value) const noexcept {
    const int loc = resolveUniformLocation(name);
    if (loc >= 0) {
        glUniform1i(loc, value);
    }
}

void Shader::setFloat(const char* name, float value) const noexcept {
    const int loc = resolveUniformLocation(name);
    if (loc >= 0) {
        glUniform1f(loc, value);
    }
}

void Shader::setVec2(const char* name, float x, float y) const noexcept {
    const int loc = resolveUniformLocation(name);
    if (loc >= 0) {
        glUniform2f(loc, x, y);
    }
}

void Shader::setVec4(const char* name, const std::array<float, 4>& v) const noexcept {
    const int loc = resolveUniformLocation(name);
    if (loc >= 0) {
        glUniform4f(loc, v[0], v[1], v[2], v[3]);
    }
}

}  // namespace prism::rendering
