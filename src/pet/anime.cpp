#include "include/anime.hpp"
#include "include/config.hpp"
#include <algorithm>
#include <exception>
#include <filesystem>

namespace
{
    // 日志是 UTF-8 文本: 宽路径转 UTF-8, 中文目录名才不会在日志里变乱码
    std::string utf8(const std::filesystem::path &path)
    {
        const auto text = path.u8string();
        return std::string(text.begin(), text.end());
    }
} // namespace

bool framePathLess(const std::filesystem::path &left, const std::filesystem::path &right)
{
    const std::wstring a = left.filename().native();
    const std::wstring b = right.filename().native();
    const auto digit = [](wchar_t c) { return c >= L'0' && c <= L'9'; };
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size())
    {
        if (digit(a[i]) && digit(b[j]))
        {
            std::size_t iEnd = i, jEnd = j;
            while (iEnd < a.size() && digit(a[iEnd]))
                ++iEnd;
            while (jEnd < b.size() && digit(b[jEnd]))
                ++jEnd;
            std::size_t iNum = i, jNum = j;
            while (iNum + 1 < iEnd && a[iNum] == L'0') // 007 与 7 数值相同
                ++iNum;
            while (jNum + 1 < jEnd && b[jNum] == L'0')
                ++jNum;
            const std::size_t iLen = iEnd - iNum, jLen = jEnd - jNum;
            if (iLen != jLen)
                return iLen < jLen; // 位数多的数值大
            if (const int cmp = a.compare(iNum, iLen, b, jNum, jLen); cmp != 0)
                return cmp < 0;
            if (iEnd - i != jEnd - j)
                return iEnd - i < jEnd - j; // 数值相同 (007 / 7): 前导零少的在前
            i = iEnd, j = jEnd;
            continue;
        }
        if (a[i] != b[j])
            return a[i] < b[j];
        ++i, ++j;
    }
    return i == a.size() && j != b.size();
}

Anime::Anime(Graphic &graphic, Log &logger, const std::filesystem::path &directory)
    : graphic(graphic), logger(logger)
{
    const auto appearance = directory / L"appearance"; // 角色目录下固定一层动画素材
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(appearance, ec))
    {
        if (entry.is_directory() == false)
            continue;

        std::error_code inner;
        std::vector<Frame> frames;
        for (const auto &file : std::filesystem::directory_iterator(entry.path(), inner))
        {
            if (file.path().extension() == ".png")
                frames.push_back(Frame{file.path()});
        }
        if (frames.empty())
            continue;
        // frame_00 / frame-01 都按帧号排
        std::sort(frames.begin(), frames.end(),
                  [](const Frame &left, const Frame &right) { return framePathLess(left.file, right.file); });
        clips[entry.path().filename().string()] = Clip{std::move(frames)};
    }
    if (ec)
    {
        logger.error("Anime", "Failed to read " + utf8(appearance) + ": " + ec.message());
        return;
    }
    if (clips.empty())
    {
        logger.error("Anime", "No frames under " + utf8(appearance));
        return;
    }

    if (clips.count("idle") == 0) // fish 这类素材没有 idle, 借休息/走动的帧当待机
    {
        for (const char *fallback : {"rest", "walk", "drag"})
        {
            if (clips.count(fallback) != 0)
            {
                clips["idle"] = clips[fallback];
                logger.warning("Anime", std::string("No idle frames, using ") + fallback);
                break;
            }
        }
    }

    std::vector<Config::Action> actions;
    for (const auto& [name, clip] : clips)
        actions.push_back({name, clip.frames.size()});
    config = std::make_unique<Config>(logger, directory, actions);
    steps = config->getSteps();
    textureCapacity = static_cast<std::size_t>(std::max(4, config->getCacheFrames()));
    if (config->getBake())
        logger.warning("Anime", "bake is ignored: frames are decoded on demand into the bounded cache");
    if (config->getWidth() > 0 && config->getHeight() > 0)
        graphic.resize(config->getWidth(), config->getHeight(), config->getScale());
    for (auto& [name, clip] : clips)
        durations[name] = config->frameMs(name);
    std::string summary;
    for (const auto &clip : clips)
        summary += " " + clip.first + "=" + std::to_string(clip.second.frames.size());
    logger.info("Anime", utf8(directory) + summary);
    logger.info("Anime", "texture cache: " + std::to_string(textureCapacity) + " frames");
    status = true;
    try
    {
        loader = std::thread([this] { loaderLoop(); }); // 后台解码, 主线程只上传
    }
    catch (const std::exception &error)
    {
        logger.warning("Anime", std::string("Prefetch thread unavailable; decoding inline: ") + error.what());
    }
}

namespace
{
    constexpr std::size_t kPrefetchFrames = 4;  // 后台预取深度: 约 40~80ms 的余量
    constexpr std::size_t kMaxLoaderQueue = 64; // 动作乱切时丢掉最老的请求
} // namespace

// 命中缓存就返回贴图; 缺帧交给后台解码, 本帧保持上一帧
unsigned int Anime::textureAt(Clip &clip, std::size_t index)
{
    Frame &frame = clip.frames[index];
    if (frame.failed)
        return 0;
    if (frame.hash != 0)
    {
        if (const auto it = textures.find(frame.hash); it != textures.end())
        {
            it->second.lastUsed = ++textureClock;
            return it->second.texture;
        }
    }
    requestTexture(frame);
    return 0;
}

void Anime::requestTexture(Frame &frame)
{
    if (loader.joinable() == false) // 线程没起来: 退回同步解码, 别让动画停住
    {
        DecodedFrame decoded;
        decoded.frame = &frame;
        decoded.ok = decodeImageFile(frame.file, decoded.image);
        applyDecoded(decoded);
        return;
    }
    std::lock_guard<std::mutex> lock(loaderMutex);
    if (loaderPending.insert(&frame).second == false)
        return;
    if (loaderQueue.size() >= kMaxLoaderQueue)
    {
        loaderPending.erase(loaderQueue.front());
        loaderQueue.pop_front();
    }
    loaderQueue.push_back(&frame);
    loaderWake.notify_one();
}

// 只排队不等待: 缺的帧由后台解码, 主线程下一 tick 再来取
void Anime::prefetchFrom(Clip &clip, std::size_t index)
{
    if (clip.frames.empty())
        return;
    for (std::size_t i = 0; i < kPrefetchFrames; ++i)
    {
        Frame &frame = clip.frames[(index + i) % clip.frames.size()];
        if (frame.failed)
            continue;
        if (frame.hash != 0 && textures.count(frame.hash) != 0)
            continue;
        requestTexture(frame);
    }
}

void Anime::loaderLoop()
{
    for (;;)
    {
        Frame *frame = nullptr;
        {
            std::unique_lock<std::mutex> lock(loaderMutex);
            loaderWake.wait(lock, [this] { return loaderStop || loaderQueue.empty() == false; });
            if (loaderStop)
                return;
            frame = loaderQueue.front();
            loaderQueue.pop_front();
        }
        DecodedFrame decoded;
        decoded.frame = frame;
        decoded.ok = decodeImageFile(frame->file, decoded.image);
        std::lock_guard<std::mutex> lock(loaderMutex);
        if (loaderStop) // 退出中: 结果丢弃, 纹理由析构清理
            return;
        loaderReady.push_back(std::move(decoded));
    }
}

// 主线程: 上传后台解好的帧; 淘汰跳过本帧要画的贴图
void Anime::drainDecoded()
{
    for (;;)
    {
        DecodedFrame decoded;
        {
            std::lock_guard<std::mutex> lock(loaderMutex);
            if (loaderReady.empty())
                return;
            decoded = std::move(loaderReady.front());
            loaderReady.pop_front();
            loaderPending.erase(decoded.frame);
        }
        applyDecoded(decoded);
    }
}

void Anime::applyDecoded(DecodedFrame &decoded)
{
    Frame &frame = *decoded.frame;
    if (decoded.ok == false)
    {
        frame.failed = true;
        logger.error("Anime", "Failed to load " + utf8(frame.file));
        return;
    }
    frame.hash = decoded.image.hash;
    if (const auto it = textures.find(frame.hash); it != textures.end()) // 重复内容已在缓存里
    {
        it->second.lastUsed = ++textureClock;
        return;
    }
    const unsigned int texture = graphic.uploadTexture(decoded.image);
    if (texture == 0)
    {
        frame.failed = true;
        logger.error("Anime", "Failed to upload " + utf8(frame.file));
        return;
    }
    textures.emplace(frame.hash, CachedTexture{texture, 0}); // 0: 预取还没播过, 淘汰时优先
    evictTextures();
}

bool Anime::isPinned(unsigned int texture) const
{
    return texture != 0 && (texture == pinned[0] || texture == pinned[1]);
}

void Anime::evictTextures()
{
    while (textures.size() > textureCapacity)
    {
        auto victim = textures.end();
        // 先淘汰已经播过的, 把预取但还没播的留到下一帧
        for (auto it = textures.begin(); it != textures.end(); ++it)
        {
            if (isPinned(it->second.texture) || it->second.lastUsed == 0)
                continue;
            if (victim == textures.end() || it->second.lastUsed < victim->second.lastUsed)
                victim = it;
        }
        if (victim == textures.end()) // 全是预取帧: 丢最老的一个
            for (auto it = textures.begin(); it != textures.end(); ++it)
            {
                if (isPinned(it->second.texture))
                    continue;
                if (victim == textures.end() || it->second.lastUsed < victim->second.lastUsed)
                    victim = it;
            }
        if (victim == textures.end())
            return; // 全被钉住: 不淘汰
        graphic.releaseTexture(victim->second.texture);
        textures.erase(victim);
    }
}

void Anime::stopLoader()
{
    {
        std::lock_guard<std::mutex> lock(loaderMutex);
        loaderStop = true;
        loaderQueue.clear();
        loaderPending.clear();
        loaderReady.clear();
    }
    loaderWake.notify_all();
    if (loader.joinable())
        loader.join();
}

Anime::~Anime()
{
    stopLoader();
    for (const auto &[hash, entry] : textures)
        graphic.releaseTexture(entry.texture);
    textures.clear();
}

bool Anime::reloadConfig()
{
    if (config == nullptr)
        return true;

    const int oldWidth = config->getWidth();
    const int oldHeight = config->getHeight();
    const double oldScale = config->getScale();
    const auto result = config->poll();
    if (result.changed == false)
        return true;
    if (result.success == false)
        return false;

    const auto nextCapacity = static_cast<std::size_t>(std::max(4, config->getCacheFrames()));
    if (nextCapacity != textureCapacity)
    {
        textureCapacity = nextCapacity; // 缩容立即生效
        evictTextures();
    }

    steps = config->getSteps(); // bake 已被忽略, steps 始终热生效

    if (oldWidth != config->getWidth() || oldHeight != config->getHeight() ||
        oldScale != config->getScale())
        logger.warning("Config", "window change requires restart");

    for (auto& [name, clip] : clips)
        durations[name] = config->frameMs(name);
    if (auto it = durations.find(currentAction); it != durations.end())
        frameMs = it->second;
    return true;
}

bool Anime::has(const std::string &action) const
{
    return clips.find(action) != clips.end();
}

std::vector<std::string> Anime::actions() const
{
    std::vector<std::string> result;
    result.reserve(clips.size());
    for (const auto &[name, frames] : clips)
        result.push_back(name);
    return result;
}

void Anime::play(const std::string &action)
{
    auto it = clips.find(action);
    if (it == clips.end())
        return; // 未知动作: 保持当前动作
    if (current == &it->second)
        return;
    current = &it->second;
    currentAction = action;
    frameMs = durations.at(action);
    clipStart = std::chrono::steady_clock::now();
    pinned[0] = pinned[1] = 0;
    prefetchFrom(*current, 0); // 新动作先把前几帧排上队
}

unsigned int Anime::update()
{
    if (current == nullptr)
        return 0;
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - clipStart);
    return update(static_cast<double>(elapsed.count()));
}

unsigned int Anime::update(double elapsedMs)
{
    if (current == nullptr)
        return 0;

    const std::size_t count = current->frames.size();
    const interpolation::Phase p = interpolation::phase(elapsedMs, frameMs, count, steps);
    const unsigned int a = textureAt(*current, p.index);
    if (a == 0) // 后台还没解好: 保持上一帧, 下一 tick 再取
    {
        prefetchFrom(*current, p.index);
        drainDecoded();
        return sample.a;
    }
    const unsigned int b = steps > 0 && count > 1 ? textureAt(*current, p.next) : 0;
    pinned[0] = a;
    pinned[1] = b;
    sample = {a, b, b != 0 ? p.mix : 0.0f};
    prefetchFrom(*current, p.index);
    drainDecoded(); // 上传放到取帧之后, 淘汰不会碰到正在画的贴图
    return sample.a;
}

double Anime::actionMs(const std::string &action) const
{
    const auto clip = clips.find(action);
    const auto duration = durations.find(action);
    if (clip == clips.end() || duration == durations.end())
        return 0.0;
    return duration->second * static_cast<double>(clip->second.frames.size()); // 烘焙后帧多、单帧短, 总长不变
}

std::string Anime::emotionAction(const std::string &emotion) const
{
    return config ? config->emotionAction(emotion) : std::string{};
}
