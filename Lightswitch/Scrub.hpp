// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef SCRUB_HPP_
#define SCRUB_HPP_

#include <string>
#include <utility>
#include <vector>

/**
 * The one filter every line of a self-test report goes through, so the report can be attached
 * to a public issue. Per line, in this order:
 *  1. control characters become '?';
 *  2. the user's own folders (profile, AppData, Local AppData, Temp; long and 8.3 forms, any
 *     case) become <profile>, <appdata>, <localappdata>, <temp>;
 *  3. any other "\Users\<name>" becomes "\Users\<user>" (other accounts, 8.3 forms left over);
 *  4. device paths ("\\?\HID#VID_1532&PID_0083&MI_00#7&...#{...}", "\\?\DISPLAY#DELA1CE#...")
 *     become <device VID_xxxx&PID_xxxx> or <display XXXnnnn> or <device path>; plain GDI names
 *     (\\.\DISPLAY1) and file paths stay;
 *  5. device instance ids ("USB\VID_1CBE&PID_A088\<instance>") keep bus and hardware id, the
 *     instance becomes <id>; USB port locations ("9&10364D03&0&4") become <port>;
 *  6. account SIDs (S-1-5-21-...) become <sid>;
 *  7. MAC addresses (aa:bb:cc:dd:ee:ff or with '-') become <mac xxxx> (a short hash);
 *  8. a serial number after the word "serial" becomes <serial> (a "#code" is already a hash and
 *     stays);
 *  9. the user name, the account name, the computer name and the domain, of any length, become
 *     <user>, <pc>, <domain> wherever they stand as a word of their own.
 * Pure: everything it knows about this PC comes in a Context, so it can be tested.
 */
namespace scrub {

struct Context
{
    /// Folders to replace, longest first: (path in UTF-8, replacement)
    std::vector<std::pair<std::string, std::string>> paths;
    /// Words to replace where they stand alone: (word in UTF-8, replacement)
    std::vector<std::pair<std::string, std::string>> words;
};

/// This PC's and this user's: from the environment, the long and short forms of the folders
Context FromSystem();

/// One line (without its line break)
std::string Line(const std::string& line, const Context& context);
/// Many lines: each through Line, line breaks kept as '\n'
std::string Text(const std::string& text, const Context& context);

} // namespace scrub

#endif // SCRUB_HPP_
