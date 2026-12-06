#include "kaput/core/Log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>

namespace kaput::log {
namespace {

std::atomic<Level> g_minLevel{Level::Info};
std::mutex g_mutex;
const auto g_start = std::chrono::steady_clock::now();

const char* tag(Level level) {
    switch (level) {
    case Level::Trace: return "TRACE";
    case Level::Info:  return "INFO ";
    case Level::Warn:  return "WARN ";
    case Level::Error: return "ERROR";
    }
    return "?????";
}

} // namespace

void setMinLevel(Level level) { g_minLevel.store(level); }

void write(Level level, std::string_view message) {
    if (level < g_minLevel.load()) return;

    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();

    std::lock_guard lock(g_mutex);
    std::FILE* out = level >= Level::Warn ? stderr : stdout;
    std::fprintf(out, "[%9.3f] [%s] %.*s\n", seconds, tag(level), static_cast<int>(message.size()),
                 message.data());
    std::fflush(out);
}

} // namespace kaput::log
