#pragma once

#include <cstdint>
#include <functional>

namespace kaput {

// 64-bitowy, losowy identyfikator obiektu. Trwaly: zapisywany w plikach scen,
// wiec referencje miedzy obiektami przetrwaja zapis/odczyt. 0 = brak.
class UUID {
public:
    UUID(); // nowy, losowy
    constexpr explicit UUID(std::uint64_t value) : m_value(value) {}

    [[nodiscard]] constexpr std::uint64_t value() const { return m_value; }
    [[nodiscard]] constexpr bool valid() const { return m_value != 0; }

    friend constexpr bool operator==(UUID, UUID) = default;

private:
    std::uint64_t m_value;
};

} // namespace kaput

template <>
struct std::hash<kaput::UUID> {
    std::size_t operator()(kaput::UUID id) const noexcept { return std::hash<std::uint64_t>{}(id.value()); }
};
