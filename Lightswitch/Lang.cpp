// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors

#include "LangUse.hpp"

#include "AppIds.h"
#include "Lang.hpp"
#include "LangFile.hpp"
#include "ResourceIds.h"
#include "Settings.hpp"
#include "UiText.h"
#include "lighting/Log.hpp"

#include <compressapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <memory>

namespace lang {

namespace {

/// The packed languages in the program's resources (lang/languages.rc.in)
constexpr int kResource = 60;
/// Automatic takes a language with at least this much translated: fewer would be a mixture nobody asked for
constexpr int kAutomaticPercent = 90;

/// (the audio, lighting and screen threads may ask for it)
std::atomic<const wchar_t*> locale { L"" };

lang_file::Container BuiltIn()
{
    static const lang_file::Container container = [] {
        HRSRC found = FindResourceW(g_module, MAKEINTRESOURCEW(kResource), RT_RCDATA);
        HGLOBAL loaded = found ? LoadResource(g_module, found) : nullptr;
        return lang_file::Open(loaded ? LockResource(loaded) : nullptr, found ? SizeofResource(g_module, found) : 0);
    }();
    return container;
}

/// Windows' own decompression (cabinet.dll, in every Windows since 8), loaded for this alone
bool Unpack(const uint8_t* packed, size_t packed_size, std::string& raw)
{
    if (packed_size == raw.size()) {
        std::memcpy(raw.data(), packed, packed_size);
        return true;
    }
    HMODULE cabinet = LoadLibraryExW(L"cabinet.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!cabinet)
        return false;
    auto create = reinterpret_cast<decltype(&CreateDecompressor)>(reinterpret_cast<void*>(GetProcAddress(cabinet, "CreateDecompressor")));
    auto decompress = reinterpret_cast<decltype(&Decompress)>(reinterpret_cast<void*>(GetProcAddress(cabinet, "Decompress")));
    auto close = reinterpret_cast<decltype(&CloseDecompressor)>(reinterpret_cast<void*>(GetProcAddress(cabinet, "CloseDecompressor")));
    bool ok = false;
    DECOMPRESSOR_HANDLE handle = nullptr;
    if (create && decompress && close && create(COMPRESS_ALGORITHM_LZMS, nullptr, &handle)) {
        SIZE_T size = 0;
        ok = decompress(handle, const_cast<uint8_t*>(packed), packed_size, raw.data(), raw.size(), &size) && size == raw.size();
        close(handle);
    }
    FreeLibrary(cabinet);
    return ok;
}

/// A table and the texts it points into. Never freed: someone may hold a text T() returned.
struct Loaded
{
    Table table;
    std::wstring packed;            ///< the program's own texts, one after the other
    std::deque<std::wstring> texts; ///< those of a translator's file
};

bool AddBuiltIn(const std::string& code, Loaded& out)
{
    lang_file::Container c = BuiltIn();
    for (uint32_t i = 0; i < c.count; i++) {
        const lang_file::Packed& p = c.languages[i];
        if (code != p.code)
            continue;
        std::string raw(p.raw, 0);
        if (raw.empty() || !Unpack(c.data + p.offset, p.packed, raw) || raw.back() != '\0') {
            hdrlog::Write("Language: %s could not be unpacked", p.code);
            return false;
        }
        int wide = MultiByteToWideChar(CP_UTF8, 0, raw.data(), int(raw.size()), nullptr, 0);
        out.packed.resize(size_t(std::max(wide, 0)));
        MultiByteToWideChar(CP_UTF8, 0, raw.data(), int(raw.size()), out.packed.data(), wide);
        const wchar_t* text = out.packed.data();
        const wchar_t* end = text + out.packed.size();
        out.table.entries.reserve(p.done);
        for (uint32_t k = 0; k < c.keys && text < end; k++, text += wcslen(text) + 1) {
            uint64_t key = 0;
            std::memcpy(&key, c.hashes + size_t(k) * 8, 8);
            if (*text)
                out.table.entries.push_back({ key, text });
        }
        return true;
    }
    return false;
}

/// The folders a translator's file may be in: beside the program, and the user's own
std::vector<std::wstring> Folders()
{
    std::vector<std::wstring> folders;
    std::wstring exe = settings::ExePath();
    folders.push_back(exe.substr(0, exe.find_last_of(L'\\')) + L"\\lang");
    PWSTR roaming = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DONT_VERIFY, nullptr, &roaming)) && roaming)
        folders.push_back(std::wstring(roaming) + L"\\" + app_ids::product + L"\\lang");
    CoTaskMemFree(roaming);
    return folders;
}

bool ReadFileWhole(const std::wstring& path, std::string& bytes, size_t most)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    bytes.assign(most, 0);
    DWORD read = 0;
    bool ok = GetFileType(file) == FILE_TYPE_DISK && ReadFile(file, bytes.data(), DWORD(bytes.size()), &read, nullptr);
    CloseHandle(file);
    bytes.resize(ok ? read : 0);
    return ok;
}

struct OutsideFile
{
    std::string code;
    std::wstring name, path;
};

/// The translators' files, "<code>.txt"; the user's own folder's win over the program's
std::vector<OutsideFile> OutsideFiles()
{
    std::vector<OutsideFile> files;
    for (const std::wstring& folder : Folders()) {
        WIN32_FIND_DATAW found {};
        HANDLE find = FindFirstFileW((folder + L"\\*.txt").c_str(), &found);
        if (find == INVALID_HANDLE_VALUE)
            continue;
        int looked = 0;
        do {
            std::wstring name = found.cFileName;
            std::string code;
            for (wchar_t c : name.substr(0, name.size() - std::min<size_t>(name.size(), 4)))
                code += c < 0x80 ? char(c) : '?';
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !lang_file::ValidCode(code) || lang_file::SameCode(code, "en"))
                continue;
            // (its first lines: the language it says it is, and that language's name)
            std::string head;
            if (!ReadFileWhole(folder + L"\\" + name, head, 4096))
                continue;
            size_t whole = head.rfind('\n');
            lang_file::File file = lang_file::Parse(std::string_view(head).substr(0, whole == std::string::npos ? head.size() : whole + 1));
            if (!lang_file::SameCode(file.code, code))
                continue;
            std::erase_if(files, [&](const OutsideFile& f) { return f.code == file.code; });
            files.push_back({ file.code, file.name, folder + L"\\" + name });
        } while (++looked < 200 && FindNextFileW(find, &found));
        FindClose(find);
    }
    return files;
}

void AddOutside(const OutsideFile& from, Loaded& out)
{
    std::string bytes;
    if (!ReadFileWhole(from.path, bytes, lang_file::kMaxBytes + 1))
        return;
    lang_file::File file = lang_file::Parse(bytes);
    std::vector<Table::Entry> entries;
    entries.reserve(file.pairs.size() + out.table.entries.size());
    for (auto& pair : file.pairs) {
        out.texts.push_back(std::move(pair.text));
        entries.push_back({ Hash(pair.english.c_str()), out.texts.back().c_str() });
    }
    // The file's texts first: of two with one key, the first is the one found
    entries.insert(entries.end(), out.table.entries.begin(), out.table.entries.end());
    out.table.entries = std::move(entries);
    hdrlog::Write("Language: %zu texts from a %s.txt outside the program, %zu problems in it", file.pairs.size(), from.code.c_str(),
                  file.problems.size());
    for (size_t i = 0; i < file.problems.size() && i < 20; i++)
        hdrlog::Write("Language: %s.txt line %zu: %s", from.code.c_str(), file.problems[i].line, file.problems[i].what.c_str());
}

/// For DirectWrite and the like
const wchar_t* LocaleOf(const std::string& code)
{
    static const struct
    {
        const char* code;
        const wchar_t* locale;
    } known[] = { { "de", L"de-DE" }, { "fr", L"fr-FR" }, { "es", L"es-ES" }, { "pt-BR", L"pt-BR" }, { "it", L"it-IT" },
                  { "nl", L"nl-NL" }, { "pl", L"pl-PL" }, { "tr", L"tr-TR" }, { "uk", L"uk-UA" }, { "ru", L"ru-RU" },
                  { "ja", L"ja-JP" }, { "ko", L"ko-KR" }, { "zh-Hans", L"zh-CN" }, { "zh-Hant", L"zh-TW" } };
    for (const auto& k : known)
        if (code == k.code)
            return k.locale;
    return L"";
}

int Percent(const lang_file::Packed& p, uint32_t keys)
{
    return keys ? int(uint64_t(p.done) * 100 / keys) : 0;
}

/// The strings of the program's resources, for ui_text: they are English there
std::wstring_view TranslateView(std::wstring_view english)
{
    const Table* table = current.load(std::memory_order_acquire);
    if (!table)
        return english;
    uint64_t h = kHashStart;
    for (wchar_t c : english)
        h = (h ^ uint16_t(c)) * 0x100000001b3u; // (as Hash: the text has no NUL after it)
    const wchar_t* text = table->Find(h);
    return text ? std::wstring_view(text) : english;
}

} // namespace

std::vector<Language> Languages(bool files)
{
    std::vector<Language> all; // by name
    auto add = [&all](Language&& language) {
        auto at = std::find_if(all.begin(), all.end(), [&](const Language& l) {
            return CompareStringEx(LOCALE_NAME_INVARIANT, LINGUISTIC_IGNORECASE, language.name.c_str(), -1, l.name.c_str(), -1, nullptr,
                                   nullptr, 0)
                == CSTR_LESS_THAN;
        });
        all.insert(at, std::move(language));
    };
    lang_file::Container c = BuiltIn();
    for (uint32_t i = 0; i < c.count; i++) {
        const auto& p = c.languages[i];
        add({ p.code, reinterpret_cast<const wchar_t*>(p.name), Percent(p, c.keys), false });
    }
    if (files)
        for (const OutsideFile& f : OutsideFiles()) {
            auto same = std::find_if(all.begin(), all.end(), [&](const Language& l) { return l.code == f.code; });
            if (same != all.end())
                same->from_file = true;
            else
                add({ f.code, f.name.empty() ? std::wstring(f.code.begin(), f.code.end()) : f.name, 100, true });
        }
    return all;
}

std::string Automatic()
{
    ULONG count = 0, size = 0;
    std::vector<std::string> wanted;
    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &size) && size && size < 4096) {
        std::vector<wchar_t> names(size + 2, L'\0');
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, names.data(), &size))
            for (const wchar_t* n = names.data(); *n; n += wcslen(n) + 1) {
                std::string code;
                for (const wchar_t* c = n; *c; c++)
                    code += *c < 0x80 ? char(*c) : '?';
                wanted.push_back(code);
            }
    }
    std::vector<lang_file::Known> known;
    for (const Language& l : Languages(false))
        known.push_back({ l.code, l.done >= kAutomaticPercent });
    return lang_file::Match(wanted, known);
}

void Use(const std::string& code)
{
    ui_text::SetTranslator(TranslateView);
    // Never emptied, see Loaded; nor destroyed when the program ends, as a thread may still ask then
    static auto& kept = *new std::vector<std::unique_ptr<Loaded>>;
    static const Table* plain[64] = {};               // the program's own languages, loaded once
    static size_t plains = 0;
    if (code.empty() || code == "en") {
        if (current.exchange(nullptr, std::memory_order_acq_rel))
            hdrlog::Write("Language: English");
        locale = L"";
        return;
    }
    const OutsideFile* outside = nullptr;
    std::vector<OutsideFile> files = OutsideFiles();
    for (const OutsideFile& f : files)
        if (f.code == code)
            outside = &f;
    const Table* table = nullptr;
    if (!outside)
        for (size_t i = 0; i < plains; i++)
            if (plain[i]->code == code)
                table = plain[i];
    if (!table) {
        auto loaded = std::make_unique<Loaded>();
        loaded->table.code = code;
        bool there = AddBuiltIn(code, *loaded);
        if (outside)
            AddOutside(*outside, *loaded);
        if ((there || outside) && !loaded->table.entries.empty()) {
            loaded->table.Sort();
            table = &loaded->table;
            kept.push_back(std::move(loaded));
            if (!outside && plains < std::size(plain))
                plain[plains++] = table;
        }
    }
    hdrlog::Write("Language: %s%s", code.c_str(), table ? "" : " isn't there; English instead");
    current.store(table, std::memory_order_release);
    locale = table ? LocaleOf(code) : L"";
}

void Init()
{
    std::string wanted = settings::GetLanguage();
    Use(wanted.empty() ? Automatic() : wanted);
}

std::string Code()
{
    const Table* table = current.load(std::memory_order_acquire);
    return table ? table->code : "en";
}

const wchar_t* Locale()
{
    return locale;
}

namespace {

struct FontFor
{
    const char* code;
    const wchar_t* face;
    BYTE charset;
};
const FontFor kFonts[] = { { "ja", L"Yu Gothic UI", SHIFTJIS_CHARSET },
                           { "ko", L"Malgun Gothic", HANGUL_CHARSET },
                           { "zh-Hans", L"Microsoft YaHei UI", GB2312_CHARSET },
                           { "zh-Hant", L"Microsoft JhengHei UI", CHINESEBIG5_CHARSET } };

bool FaceIsThere(const wchar_t* face)
{
    LOGFONTW look {};
    wcscpy_s(look.lfFaceName, face);
    look.lfCharSet = DEFAULT_CHARSET;
    bool there = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(
        dc, &look,
        [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM out) -> int {
            *reinterpret_cast<bool*>(out) = true;
            return 0;
        },
        reinterpret_cast<LPARAM>(&there), 0);
    ReleaseDC(nullptr, dc);
    return there;
}

/// The font for the language in use, where the one there is has no letters for it; else null
const FontFor* BetterFont(const wchar_t* face)
{
    std::string code = Code();
    for (const FontFor& f : kFonts)
        if (code == f.code)
            // (a Windows in that language has its own choice, which stays)
            return (_wcsicmp(face, L"Segoe UI") == 0 || _wcsicmp(face, L"Tahoma") == 0) && FaceIsThere(f.face) ? &f : nullptr;
    return nullptr;
}

} // namespace

HFONT UiFont(LOGFONTW font)
{
    if (const FontFor* better = BetterFont(font.lfFaceName)) {
        wcscpy_s(font.lfFaceName, better->face);
        font.lfCharSet = better->charset;
    }
    return CreateFontIndirectW(&font);
}

const wchar_t* DialogFace()
{
    const FontFor* better = BetterFont(L"Segoe UI");
    return better ? better->face : L"Segoe UI";
}

void TranslateMenu(HMENU menu)
{
    if (!current.load(std::memory_order_acquire))
        return;
    for (int i = 0, n = GetMenuItemCount(menu); i < n; i++) {
        wchar_t text[256] = {};
        MENUITEMINFOW item {};
        item.cbSize = sizeof(item);
        item.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_SUBMENU;
        item.dwTypeData = text;
        item.cch = UINT(std::size(text));
        if (!GetMenuItemInfoW(menu, UINT(i), TRUE, &item))
            continue;
        if (item.hSubMenu)
            TranslateMenu(item.hSubMenu);
        const wchar_t* shown = Text(text);
        if (!text[0] || shown == text)
            continue;
        item.fMask = MIIM_STRING;
        item.dwTypeData = const_cast<wchar_t*>(shown);
        SetMenuItemInfoW(menu, UINT(i), TRUE, &item);
    }
}

} // namespace lang

//---------------------------------------------------------------------------------------------

namespace lang_menu {

namespace {

/// The items' languages, in order, from CMD_LANGUAGE_FIRST on: "" automatic, "en", then the others
std::vector<std::string> codes;

/// "&" in a language's name is no access key
std::wstring Plain(const std::wstring& name)
{
    std::wstring out;
    for (wchar_t c : name)
        out += c == L'&' ? std::wstring(L"&&") : std::wstring(1, c);
    return out;
}

} // namespace

void Add(HMENU settings)
{
    // Out with the one of the last time; its place is kept
    int at = -1, before = -1;
    for (int i = 0, n = GetMenuItemCount(settings); i < n; i++) {
        HMENU sub = GetSubMenu(settings, i);
        if (sub && GetMenuState(sub, CMD_LANGUAGE_FIRST, MF_BYCOMMAND) != UINT(-1))
            at = i;
        if (GetMenuItemID(settings, i) == CMD_EXPORT_SETTINGS || (sub && GetMenuState(sub, CMD_EXPORT_SETTINGS, MF_BYCOMMAND) != UINT(-1)))
            before = i;
    }
    if (at >= 0)
        DeleteMenu(settings, UINT(at), MF_BYPOSITION);
    else
        at = before; // (after the switches, before "Export and import")
    if (at < 0)
        return;

    // Nothing to choose from: English is the only one here, and nobody is trying a translation
    std::vector<lang::Language> languages = lang::Languages(true);
    if (languages.empty())
        return;
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    auto name_of = [&](const std::string& code) {
        for (const auto& l : languages)
            if (l.code == code)
                return Plain(l.name);
        return std::wstring(L"English");
    };
    codes = { "", "en" };
    AppendMenuW(menu, MF_STRING, CMD_LANGUAGE_FIRST, lang::Fill(T(L"&Automatic (%1)"), { name_of(lang::Automatic()) }).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_LANGUAGE_FIRST + 1, L"English");
    for (const auto& l : languages) {
        if (codes.size() > CMD_LANGUAGE_LAST - CMD_LANGUAGE_FIRST)
            break;
        std::wstring text = Plain(l.name);
        if (l.from_file)
            text = lang::Fill(T(L"%1 (from your file)"), { text });
        else if (l.done < 98)
            text = lang::Fill(T(L"%1 (%2 translated)"), { text, lang::Percent(std::max(l.done, 1)) });
        AppendMenuW(menu, MF_STRING, CMD_LANGUAGE_FIRST + UINT(codes.size()), text.c_str());
        codes.push_back(l.code);
    }
    std::string chosen = settings::GetLanguage();
    auto it = std::find(codes.begin(), codes.end(), chosen);
    if (it != codes.end())
        CheckMenuRadioItem(menu, CMD_LANGUAGE_FIRST, CMD_LANGUAGE_LAST, CMD_LANGUAGE_FIRST + UINT(it - codes.begin()), MF_BYCOMMAND);
    // The English word stays with it: whoever chose a language by mistake finds the way back
    const wchar_t* label = T(L"Lang&uage"); // lang: menu settings
    std::wstring text = label;
    if (lang::Code() != "en" && text.find(L"Language") == std::wstring::npos)
        text += L" (Language)";
    if (!InsertMenuW(settings, UINT(at), MF_BYPOSITION | MF_POPUP, reinterpret_cast<UINT_PTR>(menu), text.c_str()))
        DestroyMenu(menu);
}

bool Chosen(UINT command)
{
    if (command < CMD_LANGUAGE_FIRST || command > CMD_LANGUAGE_LAST)
        return false;
    size_t i = command - CMD_LANGUAGE_FIRST;
    if (i < codes.size()) {
        settings::SetLanguage(codes[i]);
        lang::Init();
    }
    return true;
}

} // namespace lang_menu
