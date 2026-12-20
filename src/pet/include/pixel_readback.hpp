#pragma once

#include <glad/glad.h>
#include <chrono>
#include <cstring>
#include <limits>
#include <span>

// 窗口线程独占 GL_PIXEL_PACK_BUFFER。对象须在当前上下文销毁前释放。
class PixelReadback
{
    GLuint buffer = 0;
    GLsync fence = nullptr;
    GLsizeiptr bytes = 0;
    std::chrono::steady_clock::time_point started;

public:
    enum class Result { Pending, Ready, Failed };

    PixelReadback() = default;
    PixelReadback(const PixelReadback &) = delete;
    PixelReadback &operator=(const PixelReadback &) = delete;
    ~PixelReadback() { reset(); }

    bool pending() const { return fence != nullptr; }

    void reset()
    {
        if (fence)
            glDeleteSync(fence);
        if (buffer)
            glDeleteBuffers(1, &buffer);
        fence = nullptr;
        buffer = 0;
        bytes = 0;
    }

    bool submit(int width, int height)
    {
        if (pending() || width <= 0 || height <= 0 ||
            width > (std::numeric_limits<GLsizeiptr>::max)() / 4 / height)
            return false;
        if (!buffer)
            glGenBuffers(1, &buffer);
        if (!buffer)
            return false;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer);
        const auto size = static_cast<GLsizeiptr>(width) * height * 4;
        if (bytes != size)
        {
            glBufferData(GL_PIXEL_PACK_BUFFER, size, nullptr, GL_STREAM_READ);
            bytes = size;
        }
        if (glGetError() == GL_NO_ERROR)
        {
            glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
            if (glGetError() == GL_NO_ERROR)
                fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        if (!fence)
            return false;
        glFlush(); // 分层窗口没有 glfwSwapBuffers 帮忙提交命令
        started = std::chrono::steady_clock::now();
        return true;
    }

    Result collect(std::span<unsigned int> bgra)
    {
        if (!fence || bgra.size_bytes() != static_cast<std::size_t>(bytes))
            return Result::Failed;
        const GLenum state = glClientWaitSync(fence, 0, 0);
        if (state == GL_TIMEOUT_EXPIRED &&
            std::chrono::steady_clock::now() - started < std::chrono::milliseconds(100))
            return Result::Pending;
        glDeleteSync(fence);
        fence = nullptr;
        if (state != GL_ALREADY_SIGNALED && state != GL_CONDITION_SATISFIED)
            return Result::Failed;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer);
        const void *pixels = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, bytes, GL_MAP_READ_BIT);
        if (pixels)
            std::memcpy(bgra.data(), pixels, bgra.size_bytes());
        const bool copied = pixels && glUnmapBuffer(GL_PIXEL_PACK_BUFFER) == GL_TRUE;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        return copied ? Result::Ready : Result::Failed;
    }
};
