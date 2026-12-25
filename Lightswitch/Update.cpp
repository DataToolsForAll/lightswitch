// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Update.hpp"

namespace update {

namespace {
constexpr char program_name[] = "Lightswitch.exe";
} // namespace

Source& TheSource()
{
    static Source& source = *new Source; // (never destroyed: a worker may still read it while the program ends)
    return source;
}

Problem LookUp(const Source& source, const std::atomic<bool>& cancel, Release& release)
{
    std::string answer;
    if (Problem p = GetText(source.latest, source.rules, max_answer, std::nullopt, cancel, answer)) {
        // (in the words for a question: nothing was downloaded that could have a wrong size)
        if (p.error == Error::TooBig)
            p.error = Error::Malformed;
        else if (p.error == Error::Truncated)
            p.error = Error::Offline;
        return p;
    }
    std::optional<Release> parsed = ParseRelease(answer);
    if (!parsed || parsed->draft)
        return { Error::Malformed };
    release = std::move(*parsed);
    return {};
}

Problem Download(const Source& source, const Release& release, const Version& own, Copy copy, const std::wstring& base,
                 const std::atomic<bool>& cancel, Progress& progress, Held& held, const Signer& own_signer)
{
    if (release.version.Compare(own) <= 0)
        return { Error::OtherVersion };
    std::optional<Files> files = PickFiles(release, copy, source.rules.allowed);
    if (!files || copy == Copy::Scoop)
        return { Error::NoFiles };
    progress.done = 0;
    progress.total = files->package.size;

    std::string sums;
    if (Problem p = GetText(files->sums.url, source.rules, max_sums, files->sums.size, cancel, sums))
        return p;
    RemoveDownloads(base); // (what an earlier one left)
    std::wstring folder;
    Problem problem = MakeDownloadFolder(base, folder);
    if (!problem) {
        std::wstring path = folder + L"\\" + Wide(files->package.name);
        {
            Writer writer(path);
            problem = !writer.Open() ? Problem { Error::Disk, GetLastError() }
                                     : Get(files->package.url, source.rules, source.rules.download_ms, max_package, files->package.size, cancel,
                                           [&](const uint8_t* data, size_t size) {
                                               progress.done += size;
                                               return writer.Add(data, size);
                                           });
            if (!problem && !writer.Finish())
                problem = { Error::Disk, GetLastError() };
        }
        if (!problem)
            problem = Hold(path, held);
        if (!problem)
            problem = CheckPackage(held, *files, sums, release.version, copy == Copy::Installed, own_signer, cancel);
    }
    if (problem) {
        held = {};
        if (!folder.empty())
            RemoveDownload(folder); // (this one's only: another may have begun since it was cancelled)
    }
    return problem;
}

Problem ReplaceFiles(const Held& zip, const Release& release, const std::wstring& exe, Swap& swap, bool check_program,
                     const Signer& own_signer)
{
    std::vector<Unpacked> files = ReadZip(ReadHeld(zip));
    if (files.empty())
        return { Error::Archive };
    std::string own_name = Utf8(exe.substr(exe.find_last_of(L'\\') + 1));
    if (_stricmp(own_name.c_str(), program_name) != 0)
        for (Unpacked& f : files) {
            if (_stricmp(f.name.c_str(), own_name.c_str()) == 0)
                return { Error::Archive }; // (the name of another of its files)
            if (f.name == program_name)
                f.name = own_name;
        }
    else
        own_name = program_name;
    /* A signed copy takes no library it can't account for: one beside the program could be loaded into
     * it. libusb is another project's, built with the programs and not signed. */
    if (own_signer.state != Signer::State::Unsigned)
        for (const Unpacked& f : files)
            if (f.name.size() > 4 && _stricmp(f.name.c_str() + f.name.size() - 4, ".dll") == 0 && _stricmp(f.name.c_str(), "libusb-1.0.dll") != 0)
                return { Error::Signature };
    return swap.Do(files, own_name, [&](const std::wstring& program) -> Problem {
        if (!check_program)
            return {};
        Held held;
        if (Problem p = Hold(program, held))
            return p;
        if (own_signer.state != Signer::State::Unsigned && !SignedAlike(own_signer, SignerOf(held)))
            return { Error::Signature };
        std::optional<Version> version = Version::Parse(ProductVersion(held.path));
        if (!version || !version->SameRelease(release.version))
            return { Error::OtherVersion };
        return {};
    });
}

Problem StartNewCopy(const std::wstring& exe, const std::wstring& arguments, unsigned long moment_ms)
{
    std::wstring command = L"\"" + exe + L"\" " + arguments, folder = exe.substr(0, exe.find_last_of(L'\\'));
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi {};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, folder.c_str(), &si, &pi))
        return { Error::NotStarted, GetLastError() };
    CloseHandle(pi.hThread);
    Problem problem;
    if (WaitForSingleObject(pi.hProcess, moment_ms) == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        problem = { Error::NotStarted, code };
    }
    CloseHandle(pi.hProcess);
    return problem;
}

} // namespace update
