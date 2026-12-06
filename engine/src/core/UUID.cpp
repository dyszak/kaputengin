#include "kaput/core/UUID.h"

#include <random>

namespace kaput {
namespace {

std::uint64_t randomNonZero() {
    thread_local std::mt19937_64 rng{std::random_device{}()};
    std::uint64_t v = 0;
    while (v == 0) v = rng();
    return v;
}

} // namespace

UUID::UUID() : m_value(randomNonZero()) {}

} // namespace kaput
