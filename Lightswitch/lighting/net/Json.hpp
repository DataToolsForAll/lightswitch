// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* A small, strict JSON reader for what smart lights answer over the network (RFC 8259), and the
 * quoting for what is sent to them.
 *
 * Everything read here comes from outside the PC, so it is taken as hostile: the text, the
 * depth and the number of values are limited, strings must be valid UTF-8, and one mistake
 * makes the whole answer count as unreadable. Asking for something that isn't there gives an
 * empty value, never an error, so the code that reads an answer can say what it wants and
 * check it once. */
#ifndef LIGHTING_NET_JSON_HPP_
#define LIGHTING_NET_JSON_HPP_

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace net::json {

inline constexpr size_t kMaxDepth = 24;      ///< arrays and objects inside each other
inline constexpr size_t kMaxValues = 60000;  ///< a Hue bridge with 60 lights sends about 6000

class Value
{
public:
    enum class Type
    {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    Type GetType() const { return type; }
    bool IsNull() const { return type == Type::Null; }
    bool IsObject() const { return type == Type::Object; }
    bool IsArray() const { return type == Type::Array; }
    bool IsString() const { return type == Type::String; }

    /// A member of an object (the first of that name), or the null value
    const Value& operator[](std::string_view name) const;
    /// An element of an array, or the null value
    const Value& At(size_t index) const;
    /// How many elements an array has (0 for anything else)
    size_t Size() const { return type == Type::Array ? items.size() : 0; }

    std::optional<bool> Bool() const { return type == Type::Bool ? std::optional<bool>(truth) : std::nullopt; }
    std::optional<double> Number() const { return type == Type::Number ? std::optional<double>(number) : std::nullopt; }
    /// A whole number from `low` to `high`; nothing for any other
    std::optional<int> Int(int low, int high) const;
    /// The text, or empty for anything that isn't a string
    const std::string& Text() const;

private:
    friend class Reader;
    Type type = Type::Null;
    bool truth = false;
    double number = 0;
    std::string text;
    std::vector<Value> items;
    std::vector<std::pair<std::string, Value>> members;
};

/// The one value the text holds, with nothing but white space around it; nothing when the text
/// isn't JSON or goes past the limits
std::optional<Value> Read(std::string_view text);

/// Whether this is well-formed UTF-8 (no overlong forms, no surrogates, nothing past U+10FFFF)
bool ValidUtf8(std::string_view text);

/// The text as a JSON string, quotes included
std::string Quote(std::string_view text);

} // namespace net::json

#endif // LIGHTING_NET_JSON_HPP_
