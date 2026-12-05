// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>
// Match the upstream Windows/MSVC shuffle and integer distributions regardless of STL.
// Upstream v143 uses the legacy modulo/rejection adapter for std::shuffle.
// Its uniform_int_distribution uses the v2 Lemire adapter; these must stay distinct.
namespace MikuMikuDesktopPerch::PortableRandom
{
template <class Engine> std::uint32_t bounded(Engine &engine, std::uint32_t range)
{
    if (!range)
        return static_cast<std::uint32_t>(engine());
    std::uint64_t product = std::uint64_t(static_cast<std::uint32_t>(engine())) * range;
    std::uint32_t low = static_cast<std::uint32_t>(product);
    if (low < range)
    {
        const auto threshold = std::uint32_t(0 - range) % range;
        while (low < threshold)
        {
            product = std::uint64_t(static_cast<std::uint32_t>(engine())) * range;
            low = static_cast<std::uint32_t>(product);
        }
    }
    return static_cast<std::uint32_t>(product >> 32);
}
template <class Engine> std::uint32_t shuffleBounded(Engine &engine, std::uint32_t range)
{
    if (range == 1)
        return 0;
    if (range == 0)
        return static_cast<std::uint32_t>(engine());
    constexpr std::uint32_t mask = 0xffffffffu;
    for (;;)
    {
        const auto value = static_cast<std::uint32_t>(engine());
        if (value / range < mask / range || mask % range == range - 1)
            return value % range;
    }
}
template <class Iterator, class Engine> void shuffle(Iterator first, Iterator last, Engine &engine)
{
    auto n = std::distance(first, last);
    for (decltype(n) i = 1; i < n; ++i)
    {
        auto at = shuffleBounded(engine, static_cast<std::uint32_t>(i + 1));
        if (at != i)
            std::iter_swap(first + i, first + at);
    }
}
template <class T> class uniform_int_distribution
{
    T low, high;

  public:
    uniform_int_distribution(T a, T b) : low(a), high(b)
    {
    }
    template <class Engine> T operator()(Engine &engine) const
    {
        return T(low + bounded(engine, std::uint32_t(high - low) + 1));
    }
};
} // namespace MikuMikuDesktopPerch::PortableRandom
