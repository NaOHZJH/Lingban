#include "include/graphic.hpp"
#include "include/pixel_readback.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <memory>
#include <thread>
#include <vector>
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include "include/host_message.hpp"
#include "include/shader.hpp"
#include "resource.h"

namespace
{
    Log *errorLog = nullptr;

    UINT shutdownMessage = 0;
    WNDPROC windowProcOld = nullptr;
    GLFWwindow *shutdownWindow = nullptr;

    // 宿主(platform)用注册消息请求退出: 让主循环走正常收尾, 收敛到 Esc 同一条路径
    LRESULT CALLBACK petWindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
    {
        if (msg != 0 && msg == shutdownMessage)
        {
            if (errorLog != nullptr)
                errorLog->info("Graphic", "Shutdown requested by host");
            glfwSetWindowShouldClose(shutdownWindow, GLFW_TRUE);
            return 0;
        }
        return CallWindowProcW(windowProcOld, hwnd, msg, wparam, lparam); // 链回 GLFW 的窗口过程
    }

    // 日志按 UTF-8 落盘: 中文素材目录名不乱码
    std::string utf8(const std::filesystem::path &path)
    {
        const auto text = path.u8string();
        return std::string(text.begin(), text.end());
    }

    // 素材里重复帧很常见: 用内容哈希去重, 同一张图只占一份纹理
    std::uint64_t contentHash(const std::vector<unsigned char> &bytes)
    {
        std::uint64_t hash = 14695981039346656037ull;
        for (const unsigned char byte : bytes)
        {
            hash ^= byte;
            hash *= 1099511628211ull;
        }
        return hash;
    }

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

    bool createLayeredSurface(HWND window, int width, int height)
    {
        destroyLayeredSurface();
        if (width <= 0 || height <= 0) return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = height; // 正数 = 自底向上, 行序与 GL 回读一致, 不用翻转
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        layered.window = window;
        layered.dc = CreateCompatibleDC(nullptr);
        if (!layered.dc) return false;
        layered.bitmap = CreateDIBSection(layered.dc, &info, DIB_RGB_COLORS, (void **)&layered.bits, nullptr, 0);
        if (!layered.bitmap || !layered.bits) { destroyLayeredSurface(); return false; }
        layered.oldBitmap = SelectObject(layered.dc, layered.bitmap);
        if (!layered.oldBitmap || layered.oldBitmap == HGDI_ERROR) { destroyLayeredSurface(); return false; }
        layered.width = width;
        layered.height = height;
        return true;
    }
} // namespace

// 一个未完成的回读即可覆盖两次 tick 之间的 GPU 工作。GPU 忙时保留已提交帧，
// 不排队积压过期动画。所有 GL 操作都在窗口线程执行。
struct Graphic::Readback
{
    struct Frame
    {
        GLuint texture, next;
        float mix;
        bool flip;
        bool operator==(const Frame &) const = default;
    };
    Frame submitted{};
    bool valid = false;
    bool disabled = false;
    PixelReadback pixels;
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                           TIMER_MODIFY_STATE | SYNCHRONIZE);

    // 只改变本线程的等待精度，不调整系统时钟粒度。
    void waitUntil(std::chrono::steady_clock::time_point deadline) const
    {
        using TimerUnits = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>;
        const auto delay = std::chrono::duration_cast<TimerUnits>(deadline - std::chrono::steady_clock::now());
        if (delay.count() <= 0)
            return;
        LARGE_INTEGER due{};
        due.QuadPart = -delay.count();
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) &&
            WaitForSingleObject(timer, INFINITE) == WAIT_OBJECT_0)
            return;
        std::this_thread::sleep_until(deadline);
    }

    ~Readback()
    {
        if (timer)
            CloseHandle(timer);
    }
};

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
    if (monitor)
        glfwGetMonitorWorkarea(monitor, &areaX, &areaY, &areaW, &areaH);
    if (areaW <= 0 || areaH <= 0)
    {
        logger.error("Graphic", "No usable primary monitor");
        status = false;
        return;
    }
    const int side = std::max(1, areaH / 5);
    width = height = side;
    window = glfwCreateWindow(width, height, title, nullptr, nullptr);
    if (window == nullptr)
    {
        logger.error("Graphic", "Failed to create GLFW window");
        glfwTerminate();
        status = false;
        return;
    }
    glfwSetWindowPos(window, areaX + areaW - width - 20, areaY + areaH - height - 20); // 初始右下角
    // 桌宠只在托盘留入口: 去掉 GLFW 默认的 WS_EX_APPWINDOW 换成 WS_EX_TOOLWINDOW,
    // 任务栏和 Alt+Tab 都不再出现图标
    HWND hwnd = glfwGetWin32Window(window);
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    ShowWindow(hwnd, SW_HIDE); // 夹一次隐藏/显示, 让 shell 立刻重算任务栏按钮
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, (exStyle & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    // 嵌入图标给 GLFW 窗口用 (工具窗口不占比任务栏, 但窗口类仍可能显示它)
    const auto appIcon = [](int size) {
        return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON1),
                                             IMAGE_ICON, size, size, LR_DEFAULTCOLOR | LR_SHARED));
    };
    if (HICON big = appIcon(GetSystemMetrics(SM_CXICON)))
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
    if (HICON small = appIcon(GetSystemMetrics(SM_CXSMICON)))
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small));
    // 宿主关闭请求走注册消息: 子类化窗口过程, 收到后让主循环自然收尾
    shutdownMessage = RegisterWindowMessageW(kShutdownMessage);
    shutdownWindow = window;
    if (shutdownMessage != 0)
        windowProcOld = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)petWindowProc);
    glfwMakeContextCurrent(window);
    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress))
    {
        logger.error("Graphic", "Failed to initialize GLAD.");
        status = false;
        return;
    }
    glReady = true;
    readback = std::make_unique<Readback>();

    // 透明由 layered 窗口自己合成: 窗口在创建时已带 WS_EX_LAYERED(third_party/glfw 补丁),
    // 这里只需把回读的预乘 BGRA 交给 DWM
    int frameWidth = 0, frameHeight = 0;
    glfwGetFramebufferSize(window, &frameWidth, &frameHeight);
    if (!createLayeredSurface(hwnd, frameWidth, frameHeight))
    {
        logger.error("Graphic", "Failed to create layered surface");
        status = false;
        return;
    }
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
    glUniform1i(glGetUniformLocation(program, "uNext"), 1);
    mixLocation = glGetUniformLocation(program, "uMix");
    flipLocation = glGetUniformLocation(program, "uFlip");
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
    readback.reset(); // 必须先于 GLFW 上下文销毁
    destroyLayeredSurface();
    if (window != nullptr)
        glfwDestroyWindow(window);
    glfwTerminate();
}

void Graphic::resize(int logicalWidth, int logicalHeight, double scale)
{
    if (window == nullptr || logicalWidth <= 0 || logicalHeight <= 0 || scale <= 0.0)
        return;

    float xscale = 1.0f;
    float yscale = 1.0f;
    glfwGetWindowContentScale(window, &xscale, &yscale); // 高 DPI: 逻辑像素 * scale * dpi
    const int nextWidth =
        std::max(1, static_cast<int>(std::lround(logicalWidth * scale * xscale)));
    const int nextHeight =
        std::max(1, static_cast<int>(std::lround(logicalHeight * scale * yscale)));
    glfwSetWindowSize(window, nextWidth, nextHeight);
    width = nextWidth;
    height = nextHeight; // shortcut: 不做 letterbox, 宽高比需与素材帧一致; 需要混合比例时再改 draw

    GLFWmonitor *monitor = glfwGetPrimaryMonitor();
    int areaX = 0, areaY = 0, areaW = 0, areaH = 0;
    if (monitor != nullptr)
        glfwGetMonitorWorkarea(monitor, &areaX, &areaY, &areaW, &areaH);
    if (areaW > 0 && areaH > 0)
    {
        int winX = 0, winY = 0;
        glfwGetWindowPos(window, &winX, &winY);
        glfwSetWindowPos(window, std::clamp(winX, areaX, std::max(areaX, areaX + areaW - width)),
                         std::clamp(winY, areaY, std::max(areaY, areaY + areaH - height)));
    }
    logger.info("Graphic", "Window " + std::to_string(width) + "x" + std::to_string(height));
}

void Graphic::present(unsigned int texture, unsigned int next, float mix, bool flip)
{
    auto &r = *readback;
    int w = 0, h = 0;
    glfwGetFramebufferSize(window, &w, &h);
    if (w != layered.width || h != layered.height)
    {
        r.pixels.reset();
        r.valid = false;
        if (!createLayeredSurface(glfwGetWin32Window(window), w, h))
            return;
    }
    if (!layered.bits || !collect())
        return;

    const Readback::Frame frame{texture, next, mix, flip};
    if (r.valid && frame == r.submitted)
        return;
    if (!r.valid)
        glViewport(0, 0, w, h);
    clear();
    draw(texture, next, mix, flip);
    const bool first = !r.valid;
    r.submitted = frame;
    r.valid = true;
    if (first || r.disabled)
    {
        readDirect(); // 首帧和尺寸变化不延迟呈现
        return;
    }

    if (!r.pixels.submit(w, h))
        fallback();
}

bool Graphic::collect()
{
    auto &pixels = readback->pixels;
    if (!pixels.pending())
        return true;
    const auto count = static_cast<std::size_t>(layered.width) * static_cast<std::size_t>(layered.height);
    const auto result = pixels.collect({layered.bits, count});
    if (result == PixelReadback::Result::Pending)
        return false;
    if (result == PixelReadback::Result::Ready)
        updateLayer();
    else
        fallback();
    return true;
}

void Graphic::waitForNextTick(std::chrono::steady_clock::time_point deadline)
{
    using namespace std::chrono;
    auto &r = *readback;
    if (r.pixels.pending())
    {
        int w = 0, h = 0;
        glfwGetFramebufferSize(window, &w, &h);
        // 消息处理期间可能已完成回读，或 DPI 已发生变化。
        if (w == layered.width && h == layered.height && !collect() && r.timer)
        {
            // 小图通常第一次唤醒即可呈现，GPU 忙时再给一次机会。
            // 不循环忙等，也不为迟到的 GPU 工作推迟下一个 tick。
            for (auto delay : {microseconds(500), microseconds(1000)})
            {
                const auto now = steady_clock::now();
                if (deadline - now <= delay + milliseconds(1))
                    break;
                r.waitUntil(now + delay);
                if (collect())
                    break;
            }
        }
    }
    r.waitUntil(deadline);
}

void Graphic::fallback()
{
    // 任何失败都停止异步读回。没有提交后续绘制，默认帧缓冲中仍是这帧。
    logger.warning("Graphic", "Asynchronous readback failed; using direct BGRA readback");
    readback->disabled = true;
    readback->pixels.reset();
    readDirect();
}

void Graphic::readDirect()
{
    glReadPixels(0, 0, layered.width, layered.height, GL_BGRA, GL_UNSIGNED_BYTE, layered.bits);
    updateLayer();
}

void Graphic::updateLayer()
{
    POINT source{0, 0};
    SIZE size{layered.width, layered.height};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (UpdateLayeredWindow(layered.window, nullptr, nullptr, &size, layered.dc, &source, 0, &blend, ULW_ALPHA) == FALSE)
    {
        readback->valid = false;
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

// 只做读盘/解码/预乘, 不碰 GL: 供后台线程预取
bool decodeImageFile(const std::filesystem::path &path, DecodedImage &image)
try
{
    image = DecodedImage{};
    // 用 ifstream 读盘: stbi_load 的窄路径走 ACP, 中文素材目录会打不开
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const std::streamoff length = file.tellg();
    if (length <= 0 || length > (std::numeric_limits<int>::max)())
        return false;
    std::vector<unsigned char> bytes(static_cast<std::size_t>(length));
    if (!file.seekg(0).read(reinterpret_cast<char *>(bytes.data()), length))
        return false;
    int components = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(bytes.data(), static_cast<int>(length), &image.width, &image.height,
                              &components, 4), stbi_image_free);
    if (pixels == nullptr)
        return false;
    image.hash = contentHash(bytes);
    const auto size = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4;
    image.pixels.assign(pixels.get(), pixels.get() + size);
    pixels.reset();
    for (std::size_t i = 0; i + 3 < image.pixels.size(); i += 4) // 预乘 alpha, 配合 GL_ONE 混合
    {
        const int alpha = image.pixels[i + 3];
        image.pixels[i] = (unsigned char)(image.pixels[i] * alpha / 255);
        image.pixels[i + 1] = (unsigned char)(image.pixels[i + 1] * alpha / 255);
        image.pixels[i + 2] = (unsigned char)(image.pixels[i + 2] * alpha / 255);
    }
    return true;
}
catch (const std::bad_alloc &)
{
    image = {};
    return false;
}

unsigned int Graphic::uploadTexture(const DecodedImage &image)
{
    if (!glReady || image.width <= 0 || image.height <= 0 || image.pixels.empty())
        return 0;
    unsigned int texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, image.width, image.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 image.pixels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); // 100px 要放大, 必须线性过滤
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return texture;
}

unsigned int Graphic::loadTexture(const std::filesystem::path &path, std::uint64_t *hash)
{
    if (!glReady)
        return 0;
    DecodedImage image;
    if (decodeImageFile(path, image) == false)
    {
        logger.error("Graphic", "Failed to load texture: " + utf8(path));
        status = false;
        return 0;
    }
    if (hash != nullptr)
        *hash = image.hash;
    return uploadTexture(image);
}

void Graphic::releaseTexture(unsigned int texture)
{
    if (!glReady || texture == 0)
        return;
    if (texture == readback->submitted.texture || texture == readback->submitted.next)
        readback->valid = false; // GL 可能把同一编号重新分配给不同内容
    glDeleteTextures(1, &texture);
}

void Graphic::draw(unsigned int texture, unsigned int next, float mix, bool flip)
{
    if (texture == 0)
        return;
    glUseProgram(program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture); // 四边形铺满窗口, 贴图直接拉伸到窗口大小
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, next != 0 ? next : texture); // 没有下一帧就重复当前帧, mix=0 时结果相同
    glUniform1f(mixLocation, mix);
    glUniform1f(flipLocation, flip ? 1.0f : 0.0f); // 1 = 左右镜像
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}

unsigned int Graphic::blendTexture(unsigned int a, unsigned int b, float mix)
{
    if (a == 0 || b == 0)
        return a;
    int textureWidth = 0, textureHeight = 0;
    glBindTexture(GL_TEXTURE_2D, a);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &textureWidth);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &textureHeight);
    if (textureWidth <= 0 || textureHeight <= 0)
        return a;

    unsigned int texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, textureWidth, textureHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    unsigned int framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    int viewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, viewport);
    if (complete)
    {
        glViewport(0, 0, textureWidth, textureHeight);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f); // 预乘 alpha: 全透明必须是 0,0,0,0
        glClear(GL_COLOR_BUFFER_BIT);
        draw(a, b, mix);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glDeleteFramebuffers(1, &framebuffer);
    glActiveTexture(GL_TEXTURE0);
    if (complete == false) // 烘焙不出就用关键帧本身, 画面退回硬切但不会坏
    {
        glDeleteTextures(1, &texture);
        return a;
    }
    return texture;
}
