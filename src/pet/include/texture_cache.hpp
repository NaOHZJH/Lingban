#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <list>
#include <unordered_map>

// 仅渲染线程访问。按内容去重，最久未访问的纹理在队首。
class TextureCache
{
    struct Entry
    {
        std::uint64_t hash;
        unsigned texture;
    };
    std::list<Entry> order;
    std::unordered_map<std::uint64_t, std::list<Entry>::iterator> index;

public:
    TextureCache() = default;
    TextureCache(const TextureCache &) = delete;
    TextureCache &operator=(const TextureCache &) = delete;

    // 动作切换或跳帧时，旧画面最多占用两张纹理；预取不能将刚上传的首帧逐出。
    static std::size_t prefetchDepth(std::size_t capacity, std::size_t count, unsigned oldA, unsigned oldB)
    {
        constexpr std::size_t maxDepth = 4;
        const std::size_t reserved = (oldA != 0 ? 1u : 0u) + (oldB && oldB != oldA ? 1u : 0u);
        return capacity > reserved ? std::min({maxDepth, count, capacity - reserved}) : 0;
    }

    unsigned get(std::uint64_t hash)
    {
        auto it = index.find(hash);
        if (it == index.end())
            return 0;
        order.splice(order.end(), order, it->second);
        return it->second->texture;
    }

    // 先建立索引再分配 GL 资源，重复内容无需再次上传。
    template<class Upload>
    unsigned load(std::uint64_t hash, Upload upload)
    {
        auto [it, inserted] = index.try_emplace(hash, order.end());
        if (!inserted)
        {
            order.splice(order.end(), order, it->second);
            return it->second->texture;
        }
        try
        {
            it->second = order.insert(order.end(), {hash, 0});
            it->second->texture = upload();
            if (it->second->texture)
                return it->second->texture;
        }
        catch (...)
        {
            if (it->second != order.end())
                order.pop_back();
            index.erase(it);
            throw;
        }
        order.pop_back();
        index.erase(it);
        return 0;
    }

    // 最多跳过用于当前混合的两张贴图，缩容时也只走一遍。
    template<class Release>
    void trim(std::size_t capacity, unsigned a, unsigned b, Release release)
    {
        auto it = order.begin();
        while (order.size() > capacity && it != order.end())
        {
            if (it->texture == a || it->texture == b)
            {
                ++it;
                continue;
            }
            release(it->texture);
            index.erase(it->hash);
            it = order.erase(it);
        }
    }
};
