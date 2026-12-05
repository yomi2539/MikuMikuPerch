// Local adapter for Saba's MIT-licensed PMX engine.
#pragma once
#include <cassert>
#include <iostream>
namespace saba {
template<class... Args> inline void LogMessage(const char* message, const Args&... args) {
    std::clog << message; ((std::clog << ' ' << args), ...); std::clog << '\n';
}
}
#define SABA_INFO(...) ((void)0)
#define SABA_WARN(...) ::saba::LogMessage(__VA_ARGS__)
#define SABA_ERROR(...) ::saba::LogMessage(__VA_ARGS__)
#define SABA_ASSERT(expr) assert(expr)
