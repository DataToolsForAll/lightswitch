// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "UpdateCore.hpp"

#include "WinSdk.h"

#include <algorithm>

namespace update {

namespace {

bool Digit(char c) { return c >= '0' && c <= '9'; }

/// "12" at the start of `text`, taken off it: at most six digits, no leading zero
std::optional<uint32_t> TakeNumber(std::string_view& text)
{
    size_t n = 0;
    while (n < text.size() && Digit(text[n]))
        n++;
    if (n == 0 || n > 6 || (n > 1 && text[0] == '0'))
        return std::nullopt;
    uint32_t value = 0;
    for (size_t i = 0; i < n; i++)
        value = value * 10 + uint32_t(text[i] - '0');
    text.remove_prefix(n);
    return value;
}

/// "34-gabc1234" or "34-gabc1234-dirty", as git names a build after a release
std::optional<uint32_t> CommitsAfter(std::string_view text)
{
    std::optional<uint32_t> count = TakeNumber(text);
    if (!count || text.substr(0, 2) != "-g")
        return std::nullopt;
    text.remove_prefix(2);
    bool changed = text.size() > 6 && text.substr(text.size() - 6) == "-dirty";
    if (changed)
        text.remove_suffix(6);
    if (text.size() < 4)
        return std::nullopt;
    for (char c : text)
        if (!Digit(c) && !(c >= 'a' && c <= 'f'))
            return std::nullopt;
    return *count + (changed ? 1u : 0u);
}

bool ValidBeta(std::string_view text)
{
    size_t length = 0;
    for (size_t i = 0; i <= text.size(); i++) {
        if (i == text.size() || text[i] == '.') {
            if (length == 0)
                return false;
            length = 0;
            continue;
        }
        char c = text[i];
        if (!Digit(c) && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && c != '-')
            return false;
        length++;
    }
    return text.size() <= 40;
}

int Order(uint64_t a, uint64_t b) { return a < b ? -1 : a > b ? 1 : 0; }

/// Two betas of one release, part by part: numbers by their value and below words, words by
/// their letters, and the longer one above when all before it are alike (Semantic Versioning, 11)
int CompareBetas(std::string_view a, std::string_view b)
{
    if (a.empty() || b.empty())
        return Order(a.empty(), b.empty()); // the release itself is above its betas
    while (!a.empty() && !b.empty()) {
        std::string_view x = a.substr(0, a.find('.')), y = b.substr(0, b.find('.'));
        a.remove_prefix(std::min(a.size(), x.size() + 1));
        b.remove_prefix(std::min(b.size(), y.size() + 1));
        auto number = [](std::string_view s) { return std::all_of(s.begin(), s.end(), Digit); };
        bool nx = number(x), ny = number(y);
        int order = 0;
        if (nx && ny) {
            while (x.size() > 1 && x[0] == '0')
                x.remove_prefix(1);
            while (y.size() > 1 && y[0] == '0')
                y.remove_prefix(1);
            order = x.size() != y.size() ? Order(x.size(), y.size()) : x.compare(y);
        } else {
            order = nx != ny ? (nx ? -1 : 1) : x.compare(y);
        }
        if (order)
            return order < 0 ? -1 : 1;
    }
    return Order(!a.empty(), !b.empty());
}

} // namespace

std::optional<Version> Version::Parse(std::string_view text)
{
    Version v;
    if (!text.empty() && text[0] == 'v')
        text.remove_prefix(1);
    for (int i = 0; i < 3; i++) {
        if (i > 0) {
            if (text.empty() || text[0] != '.')
                return std::nullopt;
            text.remove_prefix(1);
        }
        std::optional<uint32_t> n = TakeNumber(text);
        if (!n)
            return std::nullopt;
        v.number[i] = *n;
    }
    if (text.empty())
        return v;
    if (text[0] != '-')
        return std::nullopt;
    text.remove_prefix(1);
    if (std::optional<uint32_t> commits = CommitsAfter(text)) {
        v.after = *commits;
        return v;
    }
    if (!ValidBeta(text))
        return std::nullopt;
    v.beta = text;
    return v;
}

int Version::Compare(const Version& other) const
{
    for (int i = 0; i < 3; i++)
        if (int order = Order(number[i], other.number[i]))
            return order;
    if (int order = CompareBetas(beta, other.beta))
        return order;
    return Order(after, other.after);
}

bool Version::SameRelease(const Version& other) const
{
    return std::equal(number, number + 3, other.number) && CompareBetas(beta, other.beta) == 0;
}

std::string Version::Text() const
{
    std::string text = std::to_string(number[0]) + "." + std::to_string(number[1]) + "." + std::to_string(number[2]);
    return beta.empty() ? text : text + "-" + beta;
}

//---------------------------------------------------------------------------------------------
// JSON: a small reader, for an answer of a size and form known beforehand

namespace {

struct Json
{
    enum class Kind
    {
        Null,
        Bool,
        Number,
        Text,
        List,
        Object,
    } kind = Kind::Null;
    bool yes = false;
    std::string text; ///< a text's bytes (UTF-8), or a number as written
    std::vector<std::pair<std::string, Json>> items; ///< an object's members; a list's have no name

    const Json* Get(std::string_view name) const
    {
        for (const auto& [key, value] : items)
            if (key == name)
                return &value;
        return nullptr;
    }
    /// The member's text; nothing when it is missing or something else
    std::optional<std::string> TextOf(std::string_view name) const
    {
        const Json* v = Get(name);
        return v && v->kind == Kind::Text ? std::optional(v->text) : std::nullopt;
    }
};

class Reader
{
public:
    explicit Reader(std::string_view text)
        : rest(text)
    {
    }

    bool Whole(Json& out)
    {
        if (!Value(out, 0))
            return false;
        Space();
        return rest.empty();
    }

private:
    std::string_view rest;
    size_t values = 0;
    static constexpr int deepest = 16;
    static constexpr size_t most_values = 20000;

    void Space()
    {
        while (!rest.empty() && (rest[0] == ' ' || rest[0] == '\t' || rest[0] == '\r' || rest[0] == '\n'))
            rest.remove_prefix(1);
    }
    bool Take(char c)
    {
        Space();
        if (rest.empty() || rest[0] != c)
            return false;
        rest.remove_prefix(1);
        return true;
    }
    bool Word(std::string_view word)
    {
        if (rest.substr(0, word.size()) != word)
            return false;
        rest.remove_prefix(word.size());
        return true;
    }

    bool Value(Json& out, int depth)
    {
        if (depth > deepest || ++values > most_values)
            return false;
        Space();
        if (rest.empty())
            return false;
        switch (rest[0]) {
        case '{':
        case '[': {
            bool object = rest[0] == '{';
            char end = object ? '}' : ']';
            out.kind = object ? Json::Kind::Object : Json::Kind::List;
            rest.remove_prefix(1);
            if (Take(end))
                return true;
            do {
                std::string name;
                if (object) {
                    Space();
                    if (!Text(name) || !Take(':'))
                        return false;
                }
                Json item;
                if (!Value(item, depth + 1))
                    return false;
                out.items.emplace_back(std::move(name), std::move(item));
            } while (Take(','));
            return Take(end);
        }
        case '"':
            out.kind = Json::Kind::Text;
            return Text(out.text);
        case 't':
            out.kind = Json::Kind::Bool;
            out.yes = true;
            return Word("true");
        case 'f':
            out.kind = Json::Kind::Bool;
            return Word("false");
        case 'n':
            return Word("null");
        default: {
            size_t n = 0;
            while (n < rest.size() && (Digit(rest[n]) || rest[n] == '-' || rest[n] == '+' || rest[n] == '.' || rest[n] == 'e' || rest[n] == 'E'))
                n++;
            if (n == 0 || n > 40)
                return false;
            out.kind = Json::Kind::Number;
            out.text = rest.substr(0, n);
            rest.remove_prefix(n);
            return true;
        }
        }
    }

    std::optional<uint32_t> Hex4()
    {
        if (rest.size() < 4)
            return std::nullopt;
        uint32_t value = 0;
        for (int i = 0; i < 4; i++) {
            char c = rest[size_t(i)];
            uint32_t digit = Digit(c) ? uint32_t(c - '0')
                : c >= 'a' && c <= 'f' ? uint32_t(c - 'a' + 10)
                : c >= 'A' && c <= 'F' ? uint32_t(c - 'A' + 10)
                                       : 16u;
            if (digit > 15)
                return std::nullopt;
            value = value * 16 + digit;
        }
        rest.remove_prefix(4);
        return value;
    }

    static void AppendUtf8(std::string& out, uint32_t c)
    {
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 63));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 63));
            out += char(0x80 | (c & 63));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 63));
            out += char(0x80 | ((c >> 6) & 63));
            out += char(0x80 | (c & 63));
        }
    }

    bool Text(std::string& out)
    {
        if (rest.empty() || rest[0] != '"')
            return false;
        rest.remove_prefix(1);
        while (!rest.empty()) {
            char c = rest[0];
            rest.remove_prefix(1);
            if (c == '"')
                return true;
            if (static_cast<unsigned char>(c) < 0x20)
                return false;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (rest.empty())
                return false;
            c = rest[0];
            rest.remove_prefix(1);
            switch (c) {
            case '"':
            case '\\':
            case '/':
                out += c;
                break;
            case 'b':
                out += '\b';
                break;
            case 'f':
                out += '\f';
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'u': {
                std::optional<uint32_t> unit = Hex4();
                if (!unit)
                    return false;
                uint32_t value = *unit;
                if (value >= 0xD800 && value < 0xDC00) {
                    std::string_view before = rest;
                    std::optional<uint32_t> low;
                    if (Word("\\u"))
                        low = Hex4();
                    if (low && *low >= 0xDC00 && *low < 0xE000) {
                        value = 0x10000 + ((value - 0xD800) << 10) + (*low - 0xDC00);
                    } else {
                        rest = before;
                        value = 0xFFFD; // half a character
                    }
                } else if (value >= 0xDC00 && value < 0xE000) {
                    value = 0xFFFD;
                }
                AppendUtf8(out, value);
                break;
            }
            default:
                return false;
            }
        }
        return false; // the text has no end
    }
};

/// A whole number of at most 15 digits
std::optional<uint64_t> WholeNumber(const Json* v)
{
    if (!v || v->kind != Json::Kind::Number || v->text.empty() || v->text.size() > 15)
        return std::nullopt;
    uint64_t n = 0;
    for (char c : v->text) {
        if (!Digit(c))
            return std::nullopt;
        n = n * 10 + uint64_t(c - '0');
    }
    return n;
}

/// A file name that is safe to compare, show and look up: letters, digits, "." "-" "_"
bool PlainName(std::string_view name)
{
    if (name.empty() || name.size() > 120)
        return false;
    return std::all_of(name.begin(), name.end(), [](char c) {
        return Digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_';
    });
}

} // namespace

std::string CleanDigest(std::string_view text)
{
    if (text.size() != 64)
        return {};
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'F')
            c = char(c - 'A' + 'a');
        if (!Digit(c) && !(c >= 'a' && c <= 'f'))
            return {};
    }
    return out;
}

std::optional<Release> ParseRelease(std::string_view json)
{
    Json root;
    if (json.size() > max_answer || !Reader(json).Whole(root) || root.kind != Json::Kind::Object)
        return std::nullopt;
    Release r;
    std::optional<std::string> tag = root.TextOf("tag_name");
    std::optional<Version> version = tag ? Version::Parse(*tag) : std::nullopt;
    const Json* draft = root.Get("draft");
    const Json* beta = root.Get("prerelease");
    const Json* assets = root.Get("assets");
    // (a tag of a build between two releases is no release)
    if (!version || version->after || !draft || draft->kind != Json::Kind::Bool || !beta || beta->kind != Json::Kind::Bool || !assets
        || assets->kind != Json::Kind::List)
        return std::nullopt;
    r.version = *version;
    r.tag = *tag;
    r.draft = draft->yes;
    r.beta = beta->yes;
    r.notes = PlainNotes(root.TextOf("body").value_or("")); // (null when the release has none)
    for (const auto& [none, item] : assets->items) {
        Asset a;
        std::optional<std::string> name = item.TextOf("name"), url = item.TextOf("browser_download_url");
        std::optional<uint64_t> size = WholeNumber(item.Get("size"));
        if (item.kind != Json::Kind::Object || !name || !url || !size)
            return std::nullopt;
        // A file still being uploaded is not there yet
        if (item.TextOf("state").value_or("") != "uploaded" || !PlainName(*name))
            continue;
        a.name = *name;
        a.url = *url;
        a.size = *size;
        std::string digest = item.TextOf("digest").value_or("");
        if (digest.rfind("sha256:", 0) == 0)
            a.sha256 = CleanDigest(std::string_view(digest).substr(7));
        r.assets.push_back(std::move(a));
    }
    return r;
}

std::optional<std::vector<std::pair<std::string, std::string>>> ParseSums(std::string_view text)
{
    std::vector<std::pair<std::string, std::string>> sums;
    while (!text.empty()) {
        std::string_view line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(text.size(), line.size() + 1));
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.empty())
            continue;
        // "<digest>  name", or "<digest> *name" for a file read as binary: both as sha256sum writes them
        if (line.size() < 67 || line[64] != ' ' || (line[65] != ' ' && line[65] != '*'))
            return std::nullopt;
        std::string digest = CleanDigest(line.substr(0, 64)), name(line.substr(66));
        if (digest.empty() || !PlainName(name) || sums.size() >= 100)
            return std::nullopt;
        for (const auto& other : sums)
            if (_stricmp(other.first.c_str(), name.c_str()) == 0)
                return std::nullopt;
        sums.emplace_back(std::move(name), std::move(digest));
    }
    if (sums.empty())
        return std::nullopt;
    return sums;
}

//---------------------------------------------------------------------------------------------
// The release's notes

namespace {

/// Marks inside a line: "**bold**", "`code`", "[words](address)", "<tag>", "\*"
std::wstring PlainLine(std::wstring_view line)
{
    std::wstring out;
    for (size_t i = 0; i < line.size(); i++) {
        wchar_t c = line[i];
        if (c == L'\\' && i + 1 < line.size() && wcschr(L"\\`*_[]()#+-.!<>|", line[i + 1])) {
            out += line[++i];
        } else if (c == L'*' || c == L'`') {
            // (a star with spaces around it is one to read, as in "2 * 3")
            bool alone = c == L'*' && i > 0 && line[i - 1] == L' ' && i + 1 < line.size() && line[i + 1] == L' ';
            if (alone)
                out += c;
        } else if (c == L'!' && i + 1 < line.size() && line[i + 1] == L'[') {
            size_t close = line.find(L"](", i), end = close == std::wstring_view::npos ? close : line.find(L')', close);
            if (end == std::wstring_view::npos)
                out += c;
            else
                i = end; // a picture
        } else if (c == L'[') {
            size_t close = line.find(L"](", i), end = close == std::wstring_view::npos ? close : line.find(L')', close);
            if (end == std::wstring_view::npos) {
                out += c;
            } else {
                out += PlainLine(line.substr(i + 1, close - i - 1));
                i = end;
            }
        } else if (c == L'<' && i + 1 < line.size() && (iswalpha(line[i + 1]) || line[i + 1] == L'/' || line[i + 1] == L'!')) {
            size_t end = line.find(L'>', i);
            if (end == std::wstring_view::npos)
                out += c;
            else
                i = end;
        } else {
            out += c;
        }
    }
    return out;
}

/// Control characters, and those that turn the direction of what follows (a text could show
/// something other than what it says)
bool Unwanted(wchar_t c)
{
    return (c < 0x20 && c != L'\t') || (c >= 0x7F && c < 0xA0) || (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E)
        || (c >= 0x2066 && c <= 0x2069) || c == 0xFEFF;
}

} // namespace

std::wstring PlainNotes(std::string_view markdown)
{
    constexpr size_t longest = 30000;
    std::wstring text = Wide(markdown.substr(0, longest * 2)), out;
    std::wstring_view rest = text;
    bool blank = true; // (none at the start, and never two in a row)
    bool open = false; // a line that a following one goes on from
    while (!rest.empty() && out.size() < longest) {
        std::wstring_view raw = rest.substr(0, rest.find(L'\n'));
        rest.remove_prefix(std::min(rest.size(), raw.size() + 1));
        std::wstring line;
        for (wchar_t c : raw)
            if (!Unwanted(c))
                line += c == L'\t' ? L' ' : c;
        size_t indent = line.find_first_not_of(L' ');
        if (indent == std::wstring::npos) {
            if (!blank)
                out += L"\r\n";
            if (open)
                out += L"\r\n";
            blank = true;
            open = false;
            continue;
        }
        std::wstring_view body = std::wstring_view(line).substr(indent);
        size_t hashes = body.find_first_not_of(L'#');
        bool heading = hashes != 0 && hashes != std::wstring_view::npos && hashes <= 6 && body[hashes] == L' ';
        bool item = body.size() > 2 && wcschr(L"-*+", body[0]) && body[1] == L' ';
        if (body.rfind(L"```", 0) == 0 || (body.size() >= 3 && body.find_first_not_of(L"-") == std::wstring_view::npos))
            continue; // a fence or a rule
        if (heading)
            body.remove_prefix(hashes + 1);
        else if (item)
            body.remove_prefix(2);
        std::wstring plain = PlainLine(body);
        plain.erase(plain.find_last_not_of(L' ') + 1);
        plain.erase(0, std::min(plain.find_first_not_of(L' '), plain.size()));
        if (plain.empty())
            continue;
        if (open && !heading && !item) {
            out += L' ' + plain; // the paragraph or list item goes on
        } else {
            if (open)
                out += L"\r\n";
            if (item)
                out += std::wstring(indent >= 2 ? 4 : 0, L' ') + L"\x2022 ";
            out += plain;
        }
        blank = false;
        open = !heading;
        if (heading)
            out += L"\r\n";
    }
    while (!out.empty() && (out.back() == L'\n' || out.back() == L'\r'))
        out.pop_back();
    if (out.size() > longest)
        out.resize(longest);
    return out;
}

//---------------------------------------------------------------------------------------------
// The files of a release, and this copy

std::string PackageName(const Release& release, Copy copy)
{
    return "Lightswitch-" + release.version.Text() + (copy == Copy::Installed ? "-Setup.exe" : "-portable.zip");
}

std::optional<Files> PickFiles(const Release& release, Copy copy, bool (*allowed)(const Url&))
{
    std::string package = PackageName(release, copy);
    Files files;
    int packages = 0, sums = 0;
    for (const Asset& a : release.assets) {
        if (a.name == package) {
            files.package = a;
            packages++;
        } else if (a.name == sums_name) {
            files.sums = a;
            sums++;
        }
    }
    if (packages != 1 || sums != 1)
        return std::nullopt;
    for (const Asset* a : { &files.package, &files.sums }) {
        uint64_t most = a == &files.package ? max_package : max_sums;
        std::optional<Url> url = ParseUrl(a->url);
        std::string end = "/releases/download/" + release.tag + "/" + a->name;
        if (a->sha256.empty() || a->size == 0 || a->size > most || !url || !allowed(*url) || url->path.size() <= end.size() || url->path.compare(url->path.size() - end.size(), end.size(), end) != 0)
            return std::nullopt;
    }
    return files;
}

std::wstring ScoopApp(std::wstring_view exe, bool record_there)
{
    if (!record_there)
        return {};
    // The last four parts of the path: apps, the app's name, its version ("current"), the program
    std::wstring part[4];
    for (int i = 3; i >= 0; i--) {
        size_t bar = exe.find_last_of(L"\\/");
        if (bar == std::wstring_view::npos)
            return {};
        part[i] = exe.substr(bar + 1);
        exe = exe.substr(0, bar);
    }
    if (_wcsicmp(part[0].c_str(), L"apps") != 0 || part[1].empty() || part[2].empty())
        return {};
    for (wchar_t c : part[1])
        if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'_' || c == L'.'))
            return {}; // (it goes into a command line someone copies)
    return part[1];
}

std::wstring ScoopCommand(const std::wstring& app, bool global)
{
    return L"scoop update " + app + (global ? L" --global" : L"");
}

//---------------------------------------------------------------------------------------------
// Addresses

std::optional<Url> ParseUrl(std::string_view text)
{
    Url url;
    if (text.size() > 8000)
        return std::nullopt;
    for (char c : text)
        if (c <= 0x20 || c >= 0x7F || c == '\\' || c == '"' || c == '<' || c == '>')
            return std::nullopt;
    if (text.rfind("https://", 0) == 0) {
        url.https = true;
        text.remove_prefix(8);
    } else if (text.rfind("http://", 0) == 0) {
        text.remove_prefix(7);
    } else {
        return std::nullopt;
    }
    size_t end = std::min(text.find_first_of("/?#"), text.size());
    std::string_view server = text.substr(0, end);
    url.path = text.substr(end);
    if (size_t mark = url.path.find('#'); mark != std::string::npos)
        url.path.erase(mark); // (never sent)
    if (url.path.empty() || url.path[0] != '/')
        url.path.insert(0, "/");
    url.port = url.https ? 443 : 80;
    if (size_t colon = server.find(':'); colon != std::string_view::npos) {
        std::string_view digits = server.substr(colon + 1);
        std::optional<uint32_t> port = TakeNumber(digits);
        if (!port || !digits.empty() || *port == 0 || *port > 65535)
            return std::nullopt;
        url.port = uint16_t(*port);
        server = server.substr(0, colon);
    }
    if (server.empty() || server.size() > 253 || server.front() == '.' || server.back() == '.')
        return std::nullopt;
    for (char c : server) {
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
        if (!Digit(c) && !(c >= 'a' && c <= 'z') && c != '-' && c != '.')
            return std::nullopt; // (a user name's "@", an address in brackets)
        url.host += c;
    }
    return url;
}

bool AllowedUrl(const Url& url)
{
    constexpr std::string_view files = ".githubusercontent.com";
    if (!url.https || url.port != 443)
        return false;
    if (url.host == "github.com" || url.host == "api.github.com")
        return true;
    return url.host.size() > files.size() && std::string_view(url.host).substr(url.host.size() - files.size()) == files;
}

//---------------------------------------------------------------------------------------------
// When to look

uint64_t LookIn(uint64_t now, uint64_t last, unsigned failures, uint32_t luck)
{
    constexpr uint64_t hour = 3600, day = 24 * hour;
    if (last == 0 || last > now + day)
        return 0; // never, or the clock was wrong then
    // A failed look is made again after 6 to 12 hours, then less and less often, up to a week
    uint64_t wait = failures == 0 ? 7 * day + luck % day
                                  : std::min<uint64_t>((6 * hour) << std::min(failures - 1, 5u), 7 * day) + luck % (6 * hour);
    uint64_t since = now > last ? now - last : 0;
    return since >= wait ? 0 : wait - since;
}

uint64_t FirstLookAfter(uint32_t luck)
{
    return 15 * 60 + luck % (15 * 60);
}

bool WorthTelling(const Version& own, const Version& found, std::string_view skipped, std::string_view told)
{
    if (found.Compare(own) <= 0)
        return false;
    for (std::string_view known : { skipped, told })
        if (std::optional<Version> v = Version::Parse(known); v && found.Compare(*v) <= 0)
            return false;
    return true;
}

std::wstring Wide(std::string_view utf8)
{
    if (utf8.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
    std::wstring out(size_t(std::max(n, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), out.data(), n);
    return out;
}

std::string Utf8(std::wstring_view text)
{
    if (text.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(std::max(n, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

} // namespace update
