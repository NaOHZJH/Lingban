#include "../include/texture_cache.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>

int main()
{
    int failures = 0;
    const auto check = [&](bool ok) { failures += !ok; };
    TextureCache cache;
    std::vector<unsigned> freed;
    const auto release = [&](unsigned id) { freed.push_back(id); };

    int uploads = 0;
    const auto load = [&](unsigned id) {
        return cache.load(100 + id, [&] { ++uploads; return id; });
    };
    check(load(1) == 1 && load(1) == 1 && uploads == 1);
    check(cache.load(102, [] { return 0u; }) == 0);
    check(load(2) == 2);
    try
    {
        cache.load(103, []() -> unsigned { throw std::runtime_error("upload failed"); });
        check(false);
    }
    catch (const std::runtime_error &) {}
    check(load(3) == 3);
    load(4);
    check(cache.get(101) == 1);
    load(5);
    cache.trim(4, 0, 0, release);
    check(freed == std::vector<unsigned>{2});
    check(!cache.get(102));

    // 动作切换期间保留上一对，容量 4 仍能放入新动作的前两帧。
    check(TextureCache::prefetchDepth(32, 200, 3, 4) == 4);
    check(TextureCache::prefetchDepth(32, 1, 0, 0) == 1);
    check(TextureCache::prefetchDepth(4, 200, 3, 3) == 3);
    check(TextureCache::prefetchDepth(4, 200, 0, 0) == 4);
    const auto depth = TextureCache::prefetchDepth(4, 200, 3, 4);
    check(depth == 2);
    for (unsigned i = 0; i < depth; ++i)
    {
        load(6 + i);
        cache.trim(4, 3, 4, release);
    }
    check(freed == std::vector<unsigned>({2, 1, 5}));
    check(cache.get(106) == 6 && cache.get(107) == 7);
    load(8);
    load(9);
    cache.trim(4, 6, 7, release);
    check(freed == std::vector<unsigned>({2, 1, 5, 3, 4}));

    // 热重载缩容和析构清理，一张纹理只释放一次。
    for (unsigned id = 10; id <= 4096; ++id)
        load(id);
    cache.trim(4, 6, 7, release);
    check(freed.size() == 4092 && cache.get(106) == 6 && cache.get(107) == 7);
    check(cache.get(4195) == 4095 && cache.get(4196) == 4096);
    cache.trim(0, 0, 0, release);
    check(freed.size() == 4096 && !cache.get(106));
    std::cerr << failures << " texture cache failures\n";
    return failures ? 1 : 0;
}
