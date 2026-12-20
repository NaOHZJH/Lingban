#include "include/pixel_readback.hpp"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
void check(bool ok, const char *what)
{
    if (!ok)
        throw std::runtime_error(what);
}

void checkReadback()
{
    PixelReadback pixels;
    check(!pixels.submit(0, 1), "zero width");
    for (const int w : {61, 61, 29})
    {
        const int h = w - 7;
        std::vector<unsigned> direct(static_cast<std::size_t>(w * h));
        auto queued = direct;
        // 不对称的半透明色块，能识别行序、通道、透明度错误。
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        glScissor(1, 2, w / 2, h / 3);
        glClearColor(.25f, .125f, .5f, .5f);
        glClear(GL_COLOR_BUFFER_BIT);
        glDisable(GL_SCISSOR_TEST);
        glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, direct.data());
        check(direct[0] != direct[static_cast<std::size_t>(2 * w + 1)], "empty reference");
        check(pixels.submit(w, h), "submit");
        check(!pixels.submit(w, h), "overwrote in-flight pixels");
        check(pixels.collect({}) == PixelReadback::Result::Failed, "short destination");
        glClearColor(1, 1, 1, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glFinish(); // 测试确定性，生产代码只用零超时轮询
        check(pixels.collect(queued) == PixelReadback::Result::Ready, "collect");
        check(queued == direct && !pixels.pending(), "BGRA mismatch");
        GLint binding = -1;
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &binding);
        check(binding == 0 && glGetError() == GL_NO_ERROR, "GL state");
    }
    check(pixels.submit(10, 10), "submit before resize");
    pixels.reset();
    check(!pixels.pending() && pixels.submit(4, 4), "discard and resize");
    // 析构时仍有一帧在途。
}
} // namespace

int main()
{
    if (!glfwInit())
        return 77;
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    auto *window = glfwCreateWindow(80, 80, "Readback test", nullptr, nullptr);
    if (!window)
    {
        glfwTerminate();
        return 77;
    }
    glfwMakeContextCurrent(window);
    int result = 0;
    try
    {
        check(gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress)) != 0, "GLAD");
        checkReadback();
        check(glGetError() == GL_NO_ERROR, "cleanup");
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        result = 1;
    }
    glfwDestroyWindow(window);
    glfwTerminate();
    return result;
}
