#pragma once

// Wspolne dla podpowiedzi Lua (ApiDocs.cpp) i GLSL (ShaderDocs.cpp): ocena dopasowania i sortowanie.

#include "kaput/scripting/ApiDocs.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>
#include <vector>

namespace kaput::scripting::detail {

inline int matchScore(std::string_view label, std::string_view prefix) {
    if (prefix.empty()) return 3;
    if (label.rfind(prefix, 0) == 0) return 0;
    auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
    if (label.size() >= prefix.size() &&
        std::equal(prefix.begin(), prefix.end(), label.begin(), [&](char a, char b) { return lower(a) == lower(b); }))
        return 1;
    // podciag zaczynajacy sie od tej samej litery: "fA" -> "findAll"
    if (label.empty() || lower(label.front()) != lower(prefix.front())) return -1;
    std::size_t j = 0;
    for (char c : label) {
        if (j < prefix.size() && lower(c) == lower(prefix[j])) ++j;
    }
    return j == prefix.size() ? 4 : -1;
}

inline void sortAndTrim(std::vector<CompletionItem>& items, std::string_view prefix) {
    std::vector<std::pair<int, CompletionItem>> scored;
    for (auto& item : items) {
        const int s = matchScore(item.label, prefix);
        if (s >= 0 && item.label != prefix) scored.emplace_back(s, std::move(item));
    }
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first < b.first;
        // API przed identyfikatorami z dokumentu
        if ((a.second.entry != nullptr) != (b.second.entry != nullptr)) return a.second.entry != nullptr;
        return a.second.label < b.second.label;
    });
    items.clear();
    for (auto& [score, item] : scored) {
        if (items.size() >= 60) break;
        items.push_back(std::move(item));
    }
}

} // namespace kaput::scripting::detail
