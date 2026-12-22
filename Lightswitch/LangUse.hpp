// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LANGUSE_HPP_
#define LANGUSE_HPP_

#include "WinSdk.h"

#include <string>
#include <vector>

/**
 * Choosing the language (Lang.hpp is what shows it). The languages are packed into the program; a
 * translator's file in the folder "lang" beside the program or in %APPDATA%\Lightswitch\lang is used
 * on top of the program's own, or as another language. Nothing is unpacked, and no such file is
 * read, while the texts are English.
 *
 * On the UI thread. A change shows at once: what is drawn asks T() again, menus and windows are made
 * again by their owners (Controller::LanguageChanged).
 */
namespace lang {

struct Language
{
    std::string code;
    std::wstring name;      ///< by its own name: "Deutsch"
    int done = 100;         ///< percent of the texts translated
    bool from_file = false; ///< a translator's file
};

/// The languages there are, by name; English isn't among them. `files`: look for translators' too
std::vector<Language> Languages(bool files);

/// Uses the language of the settings, or Windows' (at the start, and when the setting has changed).
/// A translator's file is read again.
void Init();
/// Uses this language ("" English), whatever the settings say
void Use(const std::string& code);
/// The one Windows' own display languages lead to; "" English
std::string Automatic();

/// The language's code; "en" while the texts are English
std::string Code();
/// ... as Windows' locale name, for DirectWrite (which picks a script's fonts by it); "" for English
const wchar_t* Locale();

/// The settings windows' font, made from Windows' message font. For Chinese, Japanese and Korean
/// it has the face made for them, where Windows' own is a Latin one and that one is there (Windows
/// would take the letters from any font that has them, another country's forms among them).
HFONT UiFont(LOGFONTW font);
/// The face for a dialog template, by the same rule
const wchar_t* DialogFace();

/// A menu's texts, and its submenus', from English into the language in use
void TranslateMenu(HMENU menu);

} // namespace lang

/// The Language submenu of the Settings menu
namespace lang_menu {
/// Puts it into the menu that has the settings (made again when it is there already)
void Add(HMENU settings);
/// One of its items: stores the choice and uses it. False: not one of its commands
bool Chosen(UINT command);
} // namespace lang_menu

#endif // LANGUSE_HPP_
