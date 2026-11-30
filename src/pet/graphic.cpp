#include "include/graphic.hpp"
#include <glad/glad.h>
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>

namespace
{
    Log *errorLog = nullptr;

    const char *VERT_SRC = R"(#version 330 core
layout (location = 0) in vec2 aPos;
layout (location = 1) in vec2 aUv;
out vec2 vUv;
void main()
{
    vUv = aUv;
    gl_Position = vec4(aPos, 0.0, 1.0);
})";

    const char *FRAG_SRC = R"(#version 330 core
in vec2 vUv;
uniform sampler2D uTex;
out vec4 FragColor;
void main()
{
    FragColor = texture(uTex, vUv);
})";

    unsigned int compile(Log &logger, GLenum type, const char *src)
    {
        unsigned int shader = glCreateShader(type);
        glShaderSource(shader, 1, &src, nullptr);
        glCompileShader(shader);
        int ok = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (ok == 0)
        {
            char info[1024];
            glGetShaderInfoLog(shader, sizeof(info), nullptr, info);
            logger.error("Graphic", std::string("Failed to compile shader: ") + info);
        }
        return shader;
    }

    void onGlfwError(int code, const char *description)
    {
        if (errorLog != nullptr)
        {
            errorLog->error("Graphic", "GLFW error " + std::to_string(code) + ": " + description);
        }
    }

    // 本机驱动给出的像素格式没有 alpha 通道(GL_ALPHA_BITS=0), 交给 DWM 的窗口表面必然不透明,
    // 透明区只能显示成黑底。改为 layered 窗口: 自己回读预乘 BGRA 写进 DIB, 再交给 DWM 合成
    struct LayeredSurface
    {
        HWND window = nullptr;
        HDC dc = nullptr;
        HBITMAP bitmap = nullptr;
        HGDIOBJ oldBitmap = nullptr;
        unsigned int *bits = nullptr;
        int width = 0;
        int height = 0;
    };

    LayeredSurface layered; // 只有一个窗口, 与 errorLog 一样用文件作用域

    void destroyLayeredSurface()
    {
        if (layered.dc == nullptr)
            return;
        SelectObject(layered.dc, layered.oldBitmap);
        DeleteObject(layered.bitmap);
        DeleteDC(layered.dc);
        layered = LayeredSurface{};
    }

    void createLayeredSurface(HWND window, int width, int height)
    {
        destroyLayeredSurface();
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = height; // 正数 = 自底向上, 行序与 GL 回读一致, 不用翻转
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        layered.window = window;
        layered.dc = CreateCompatibleDC(nullptr);
        layered.bitmap = CreateDIBSection(layered.dc, &info, DIB_RGB_COLORS, (void **)&layered.bits, nullptr, 0);
        layered.oldBitmap = SelectObject(layered.dc, layered.bitmap);
        layered.width = width;
        layered.height = height;
    }
} // namespace

Graphic::Graphic(const char *title, Log &logger) : logger(logger)
{
    errorLog = &logger;
    glfwSetErrorCallback(onGlfwError);
    if (!glfwInit())
    {
        logger.error("Graphic", "Failed to initialize GLFW");
        status = false;
        return;
    }

    // hint 只在 glfwCreateWindow 时读一次, 必须全部放前面
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    // Set Window Hints for OpenGL context
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
    glfwWindowHint(GLFW_TRANSPARENT_FRAMEBUFFER, GLFW_TRUE); // 让 GLFW 创建 layered 窗口(见 third_party 补丁)
    glfwWindowHint(GLFW_FLOATING, GLFW_TRUE);
    glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);

    // 窗口只包住角色: 铺满显示器的无边框窗口会被 Windows 当作全屏应用,
    // DWM 合成的逐像素透明(GLFW_TRANSPARENT_FRAMEBUFFER 的 Win32 实现)随之失效, 整屏被清屏色盖住
    GLFWmonitor *monitor = glfwGetPrimaryMonitor();
    int areaX = 0, areaY = 0, areaW = 0, areaH = 0;
    glfwGetMonitorWorkarea(monitor, &areaX, &areaY, &areaW, &areaH);
    side = areaH * 0.20; // 与原先一致: 屏幕高度 20%
    window = glfwCreateWindow(side, side, title, nullptr, nullptr);
    if (window == nullptr)
    {
        logger.error("Graphic", "Failed to create GLFW window");
        glfwTerminate();
        status = false;
        return;
    }
    glfwSetWindowPos(window, areaX + areaW - side - 20, areaY + areaH - side - 20); // 初始右下角
    glfwMakeContextCurrent(window);
    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress))
    {
        logger.error("Graphic", "Failed to initialize GLAD.");
        status = false;
        return;
    }
    glReady = true;

    // 透明由 layered 窗口自己合成: 窗口在创建时已带 WS_EX_LAYERED(third_party/glfw 补丁),
    // 这里只需把回读的预乘 BGRA 交给 DWM
    HWND hwnd = glfwGetWin32Window(window);
    int frameWidth = 0, frameHeight = 0;
    glfwGetFramebufferSize(window, &frameWidth, &frameHeight);
    createLayeredSurface(hwnd, frameWidth, frameHeight);
    logger.info("Graphic", "Layered present " + std::to_string(frameWidth) + "x" + std::to_string(frameHeight));

    unsigned int vert = compile(logger, GL_VERTEX_SHADER, VERT_SRC);
    unsigned int frag = compile(logger, GL_FRAGMENT_SHADER, FRAG_SRC);
    program = glCreateProgram();
    glAttachShader(program, vert);
    glAttachShader(program, frag);
    glLinkProgram(program);
    glDeleteShader(vert);
    glDeleteShader(frag);
    int linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked == 0)
    {
        char info[1024];
        glGetProgramInfoLog(program, sizeof(info), nullptr, info);
        logger.error("Graphic", std::string("Failed to link program: ") + info);
        status = false;
        return;
    }

    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "uTex"), 0);
    glUseProgram(0);

    const float quad[] = {
        -1.0f,
        1.0f,
        0.0f,
        0.0f,
        1.0f,
        1.0f,
        1.0f,
        0.0f,
        -1.0f,
        -1.0f,
        0.0f,
        1.0f,
        1.0f,
        -1.0f,
        1.0f,
        1.0f,
    };
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));
    glEnableVertexAttribArray(1);
    glBindVertexArray(0);

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // 纹理已预乘 alpha
}

Graphic::~Graphic()
{
    destroyLayeredSurface();
    if (window != nullptr)
        glfwDestroyWindow(window);
    glfwTerminate();
}

void Graphic::swapBuffers()
{
    int width = 0, height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    if (width != layered.width || height != layered.height) // DPI 或尺寸变化: 重建 DIB
        createLayeredSurface(layered.window, width, height);

    glReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, layered.bits); // 预乘 BGRA

    POINT source{0, 0};
    SIZE size{width, height};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (UpdateLayeredWindow(layered.window, nullptr, nullptr, &size, layered.dc, &source, 0, &blend, ULW_ALPHA) == FALSE)
    {
        static bool warned = false; // 失败会表现为窗口不显示, 只报一次免得刷屏
        if (warned == false)
        {
            warned = true;
            logger.error("Graphic", "UpdateLayeredWindow failed: " + std::to_string(GetLastError()));
        }
    }
}

void Graphic::clear()
{
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f); // 预乘 alpha: 全透明必须是 0,0,0,0
    glClear(GL_COLOR_BUFFER_BIT);
}

unsigned int Graphic::loadTexture(const char *path)
{
    if (!glReady)
    {
        return 0;
    }
    int texWidth = 0, texHeight = 0, comp = 0;
    stbi_uc *pixels = stbi_load(path, &texWidth, &texHeight, &comp, 4); // 统一 RGBA, 透明底靠 alpha
    if (pixels == nullptr)
    {
        logger.error("Graphic", std::string("Failed to load texture: ") + path);
        status = false;
        return 0;
    }
    for (int i = 0; i < texWidth * texHeight * 4; i += 4) // 预乘 alpha, 配合 GL_ONE 混合
    {
        const int alpha = pixels[i + 3];
        pixels[i] = (stbi_uc)(pixels[i] * alpha / 255);
        pixels[i + 1] = (stbi_uc)(pixels[i + 1] * alpha / 255);
        pixels[i + 2] = (stbi_uc)(pixels[i + 2] * alpha / 255);
    }
    unsigned int texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, texWidth, texHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); // 100px 要放大, 必须线性过滤
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    stbi_image_free(pixels);
    return texture;
}

void Graphic::draw(unsigned int texture)
{
    if (texture == 0)
    {
        return;
    }
    glUseProgram(program);
    glBindTexture(GL_TEXTURE_2D, texture); // 四边形铺满窗口, 贴图直接拉伸到窗口大小
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}
