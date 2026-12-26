#pragma once

#include <nlohmann/json.hpp>
#include <concepts>

#define DATACOE_SAVEABLE(Type, ...) NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Type, __VA_ARGS__)

namespace datacoe
{
    // Put DATACOE_SAVEABLE right after the struct, at namespace scope and in the same namespace as the struct,
    // so ADL can find what it defines.
    // Members must own their data (no std::string_view, pointers or other views), load builds the value from a
    // temporary json.
    template <typename T>
    concept saveable = std::semiregular<T> && requires(const T &value, const nlohmann::json &j) {
        nlohmann::json(value);
        { j.get<T>() } -> std::same_as<T>;
    };
} // namespace datacoe
