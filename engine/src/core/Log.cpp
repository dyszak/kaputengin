#include "kaput/core/Log.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace kaput::log {
namespace {

std::atomic<Level> g_minLevel{Level::Info};
std::mutex g_mutex; // chroni liste odbiornikow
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

struct Line {
    bool error;
    std::string text;
};

void print(const std::vector<Line>& lines) {
    bool out = false, err = false;
    for (const Line& l : lines) {
        std::fputs(l.text.c_str(), l.error ? stderr : stdout);
        (l.error ? err : out) = true;
    }
    if (out) std::fflush(stdout);
    if (err) std::fflush(stderr);
}

// Zapis na konsole w osobnym watku. Wypisanie linii do okna konsoli Windows trwa
// typowo 1-10 ms, wiec log z callbacku gry (np. obj:on("touch")) przycinal klatke.
// Watek wywolujacy tylko wrzuca gotowa linie do kolejki.
class ConsoleWriter {
public:
    ConsoleWriter() : m_thread([this] { run(); }) {}
    ~ConsoleWriter() {
        {
            std::lock_guard lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        m_thread.join(); // run() wypisuje wszystko, co zostalo w kolejce
    }
    ConsoleWriter(const ConsoleWriter&) = delete;
    ConsoleWriter& operator=(const ConsoleWriter&) = delete;

    void push(Line line) {
        {
            std::lock_guard lock(m_mutex);
            m_queue.push_back(std::move(line));
            ++m_pushed;
        }
        m_wake.notify_one();
    }

    void flush() {
        std::unique_lock lock(m_mutex);
        const std::uint64_t target = m_pushed;
        m_done.wait(lock, [&] { return m_written >= target; });
    }

private:
    void run() {
        std::vector<Line> batch;
        std::unique_lock lock(m_mutex);
        for (;;) {
            m_wake.wait(lock, [&] { return m_stop || !m_queue.empty(); });
            if (m_queue.empty()) return; // m_stop i nic do wypisania
            batch.swap(m_queue);
            lock.unlock();
            print(batch);
            const auto count = batch.size();
            batch.clear();
            lock.lock();
            m_written += count;
            m_done.notify_all();
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::condition_variable m_done;
    std::vector<Line> m_queue;
    std::uint64_t m_pushed = 0;
    std::uint64_t m_written = 0;
    bool m_stop = false;
    std::thread m_thread;
};

std::atomic<bool> g_writerAlive{false};

struct WriterHolder {
    ConsoleWriter writer;
    WriterHolder() { g_writerAlive.store(true); }
    ~WriterHolder() { g_writerAlive.store(false); }
};

ConsoleWriter* writer() {
    static WriterHolder holder; // tworzony przy pierwszym logu, zamykany przy wyjsciu z programu
    return g_writerAlive.load() ? &holder.writer : nullptr;
}

} // namespace

void setMinLevel(Level level) { g_minLevel.store(level); }

void write(Level level, std::string_view message) {
    if (level < g_minLevel.load()) return;

    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();

    char prefix[32];
    std::snprintf(prefix, sizeof(prefix), "[%9.3f] [%s] ", seconds, tag(level));
    Line line{level >= Level::Warn, std::string(prefix)};
    line.text.append(message);
    line.text += '\n';
    if (ConsoleWriter* w = writer()) {
        w->push(std::move(line));
        if (level == Level::Error) w->flush(); // bledy (rzadkie) maja byc widoczne, nawet gdy zaraz nastapi awaria
    } else { // logowanie w trakcie zamykania programu
        print({line});
    }

    std::lock_guard lock(g_mutex);
    for (const auto& s : g_sinks) s.sink(level, seconds, message);
}

void flush() {
    if (ConsoleWriter* w = writer()) w->flush();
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
