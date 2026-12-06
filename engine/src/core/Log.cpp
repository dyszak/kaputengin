#include "kaput/core/Log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <vector>

namespace kaput::log {
namespace {

std::atomic<Level> g_minLevel{Level::Info};
std::mutex g_mutex;
const auto g_start = std::chrono::steady_clock::now();

struct SinkEntry {
    int id;
    Sink sink;
};
std::vector<SinkEntry> g_sinks;
int g_nextSinkId = 1;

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

    for (const auto& s : g_sinks) s.sink(level, seconds, message);
}

int addSink(Sink sink) {
    std::lock_guard lock(g_mutex);
    const int id = g_nextSinkId++;
    g_sinks.push_back({id, std::move(sink)});
    return id;
}

void removeSink(int id) {
    std::lock_guard lock(g_mutex);
    std::erase_if(g_sinks, [id](const SinkEntry& s) { return s.id == id; });
}

} // namespace kaput::log
