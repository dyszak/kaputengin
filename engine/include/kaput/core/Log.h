#pragma once

#include <format>
#include <functional>
#include <string_view>
#include <utility>

namespace kaput::log {

enum class Level { Trace, Info, Warn, Error };

void setMinLevel(Level level);
// Odbiorniki (addSink) dostaja wiadomosc od razu; na konsole linia trafia w osobnym
// watku, bo zapis do okna konsoli potrafi trwac kilka ms i przycinal gre.
void write(Level level, std::string_view message);
// Czeka, az wszystkie dotad zalogowane linie trafia na stdout/stderr.
void flush();

// Dodatkowe odbiorniki logow (np. panel "Konsola" w edytorze).
// Moga byc wywolywane z dowolnego watku; nie wolno w nich logowac.
using Sink = std::function<void(Level level, double timeSeconds, std::string_view message)>;
int addSink(Sink sink);
void removeSink(int id);

template <class... Args>
void trace(std::format_string<Args...> fmt, Args&&... args) {
    write(Level::Trace, std::format(fmt, std::forward<Args>(args)...));
}
template <class... Args>
void info(std::format_string<Args...> fmt, Args&&... args) {
    write(Level::Info, std::format(fmt, std::forward<Args>(args)...));
}
template <class... Args>
void warn(std::format_string<Args...> fmt, Args&&... args) {
    write(Level::Warn, std::format(fmt, std::forward<Args>(args)...));
}
template <class... Args>
void error(std::format_string<Args...> fmt, Args&&... args) {
    write(Level::Error, std::format(fmt, std::forward<Args>(args)...));
}

} // namespace kaput::log
