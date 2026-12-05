#pragma once
#include <cmath>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>
namespace mmp::tests
{
struct Case
{
    std::string name;
    std::function<void()> run;
};
inline std::vector<Case> &Cases()
{
    static std::vector<Case> value;
    return value;
}
struct Register
{
    Register(std::string n, std::function<void()> f)
    {
        Cases().push_back({std::move(n), std::move(f)});
    }
};
inline void Check(bool value, const char *expression, int line)
{
    if (!value)
        throw std::runtime_error(std::string(expression) + " at line " + std::to_string(line));
}
} // namespace mmp::tests
#define RUNTIME_TEST(name)                                                                           \
    static void name();                                                                            \
    static mmp::tests::Register reg_##name(#name, name);                                         \
    static void name()
#define CHECK(value) mmp::tests::Check(bool(value), #value, __LINE__)
#define NEAR(actual, expected) CHECK(std::abs((actual) - (expected)) < 0.0001f)
