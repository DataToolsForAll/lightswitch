// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Json.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace net::json {

static const Value& Nothing()
{
    static const Value nothing;
    return nothing;
}

const Value& Value::operator[](std::string_view name) const
{
    if (type == Type::Object)
        for (const auto& [key, value] : members)
            if (key == name)
                return value;
    return Nothing();
}

const Value& Value::At(size_t index) const
{
    return type == Type::Array && index < items.size() ? items[index] : Nothing();
}

std::optional<int> Value::Int(int low, int high) const
{
    if (type != Type::Number || number != std::floor(number) || number < low || number > high)
        return std::nullopt;
    return int(number);
}

const std::string& Value::Text() const
{
    return type == Type::String ? text : Nothing().text;
}

bool ValidUtf8(std::string_view s)
{
    for (size_t i = 0; i < s.size();) {
        auto c = uint8_t(s[i]);
        size_t more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 99;
        if (more == 99 || s.size() - i <= more)
            return false;
        uint32_t code = more == 0 ? c : c & (0x3F >> more);
        for (size_t k = 1; k <= more; k++) {
            auto next = uint8_t(s[i + k]);
            if ((next & 0xC0) != 0x80)
                return false;
            code = code << 6 | (next & 0x3F);
        }
        constexpr uint32_t least[] = { 0, 0x80, 0x800, 0x10000 };
        if (code < least[more] || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
            return false;
        i += more + 1;
    }
    return true;
}

class Reader
{
public:
    explicit Reader(std::string_view text) : s(text) {}

    std::optional<Value> Whole()
    {
        Value v;
        if (!ReadValue(v, 0))
            return std::nullopt;
        Space();
        return at == s.size() ? std::optional<Value>(std::move(v)) : std::nullopt;
    }

private:
    std::string_view s;
    size_t at = 0;
    size_t values = 0;

    void Space()
    {
        while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '\n' || s[at] == '\r'))
            at++;
    }

    bool Word(std::string_view word)
    {
        if (s.substr(at, word.size()) != word)
            return false;
        at += word.size();
        return true;
    }

    bool ReadValue(Value& v, size_t depth)
    {
        Space();
        if (at >= s.size() || ++values > kMaxValues)
            return false;
        switch (s[at]) {
        case '{': return ReadObject(v, depth);
        case '[': return ReadArray(v, depth);
        case '"': v.type = Value::Type::String; return ReadString(v.text);
        case 't': v.type = Value::Type::Bool; v.truth = true; return Word("true");
        case 'f': v.type = Value::Type::Bool; v.truth = false; return Word("false");
        case 'n': return Word("null");
        default: return ReadNumber(v);
        }
    }

    bool ReadObject(Value& v, size_t depth)
    {
        if (depth >= kMaxDepth)
            return false;
        v.type = Value::Type::Object;
        at++;
        Space();
        if (at < s.size() && s[at] == '}')
            return at++, true;
        for (;;) {
            Space();
            std::string name;
            if (at >= s.size() || s[at] != '"' || !ReadString(name))
                return false;
            Space();
            if (at >= s.size() || s[at++] != ':')
                return false;
            Value member;
            if (!ReadValue(member, depth + 1))
                return false;
            v.members.emplace_back(std::move(name), std::move(member));
            Space();
            if (at >= s.size())
                return false;
            char c = s[at++];
            if (c == '}')
                return true;
            if (c != ',')
                return false;
        }
    }

    bool ReadArray(Value& v, size_t depth)
    {
        if (depth >= kMaxDepth)
            return false;
        v.type = Value::Type::Array;
        at++;
        Space();
        if (at < s.size() && s[at] == ']')
            return at++, true;
        for (;;) {
            Value item;
            if (!ReadValue(item, depth + 1))
                return false;
            v.items.push_back(std::move(item));
            Space();
            if (at >= s.size())
                return false;
            char c = s[at++];
            if (c == ']')
                return true;
            if (c != ',')
                return false;
        }
    }

    bool Hex4(uint32_t& code)
    {
        if (s.size() - at < 4)
            return false;
        auto [end, error] = std::from_chars(s.data() + at, s.data() + at + 4, code, 16);
        if (error != std::errc() || end != s.data() + at + 4)
            return false;
        at += 4;
        return true;
    }

    static void Append(std::string& out, uint32_t code)
    {
        if (code < 0x80) {
            out += char(code);
        } else if (code < 0x800) {
            out += char(0xC0 | code >> 6);
            out += char(0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
            out += char(0xE0 | code >> 12);
            out += char(0x80 | (code >> 6 & 0x3F));
            out += char(0x80 | (code & 0x3F));
        } else {
            out += char(0xF0 | code >> 18);
            out += char(0x80 | (code >> 12 & 0x3F));
            out += char(0x80 | (code >> 6 & 0x3F));
            out += char(0x80 | (code & 0x3F));
        }
    }

    bool ReadString(std::string& out)
    {
        for (at++; at < s.size();) {
            char c = s[at++];
            if (c == '"')
                return true; // (the bytes were checked as UTF-8 with the whole text)
            if (uint8_t(c) < 0x20)
                return false;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (at >= s.size())
                return false;
            switch (s[at++]) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t code = 0, low = 0;
                if (!Hex4(code) || (code >= 0xDC00 && code <= 0xDFFF))
                    return false;
                if (code >= 0xD800 && code <= 0xDBFF) {
                    if (!Word("\\u") || !Hex4(low) || low < 0xDC00 || low > 0xDFFF)
                        return false;
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                }
                Append(out, code);
                break;
            }
            default: return false;
            }
        }
        return false;
    }

    bool ReadNumber(Value& v)
    {
        size_t from = at;
        auto digits = [this] {
            size_t start = at;
            while (at < s.size() && s[at] >= '0' && s[at] <= '9')
                at++;
            return at - start;
        };
        if (at < s.size() && s[at] == '-')
            at++;
        size_t whole = at, n = digits();
        if (n == 0 || (n > 1 && s[whole] == '0'))
            return false;
        if (at < s.size() && s[at] == '.') {
            at++;
            if (!digits())
                return false;
        }
        if (at < s.size() && (s[at] == 'e' || s[at] == 'E')) {
            at++;
            if (at < s.size() && (s[at] == '+' || s[at] == '-'))
                at++;
            if (!digits())
                return false;
        }
        v.type = Value::Type::Number;
        // (Windows' own function, and the program never sets a locale: the standard library's one
        // for doubles would bring tables of 200 KB into the program)
        std::string number(s.substr(from, at - from));
        char* end = nullptr;
        v.number = std::strtod(number.c_str(), &end);
        return end == number.c_str() + number.size() && std::isfinite(v.number);
    }
};

std::optional<Value> Read(std::string_view text)
{
    if (!ValidUtf8(text))
        return std::nullopt;
    return Reader(text).Whole();
}

std::string Quote(std::string_view text)
{
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (uint8_t(c) < 0x20 || uint8_t(c) == 0x7F) {
            char code[8];
            snprintf(code, sizeof(code), "\\u%04x", unsigned(uint8_t(c)));
            out += code;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

} // namespace net::json
