// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Tests of updating from inside the program (Lightswitch/Update*.cpp). The server is one of this
 * file's own on 127.0.0.1; nothing here can reach GitHub (the rules used allow that one address
 * only). Files are written to a folder of this run's own below %TEMP%, deleted at the end. */

#include <winsock2.h>
#include <ws2tcpip.h>

#include "Modal.hpp"
#include "Update.hpp"
#include "ran-clock.hpp"

#include <aclapi.h>
#include <sddl.h>
#include <softpub.h>
#include <wintrust.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace {

/* The tests of a program file in use start a second copy of this very program, which only sleeps
 * for as long as it is told, and never gets to the tests. With "until-told" after that it ends as
 * soon as the event of the test's process is set (SleepersEnd), so that its time can be long: a
 * short one is over on a busy PC before the test has looked. */
std::wstring SleepersEnd(DWORD test) { return L"Local\\lsw-update-test-end-" + std::to_wstring(test); }
std::wstring SleepArguments()
{
    return L"--lsw-update-test-sleep 600000 until-told " + std::to_wstring(GetCurrentProcessId());
}
struct SleepingCopy
{
    SleepingCopy()
    {
        const wchar_t* line = wcsstr(GetCommandLineW(), L"--lsw-update-test-sleep ");
        if (!line)
            return;
        const DWORD ms = DWORD(_wtoi(line + 24));
        if (const wchar_t* told = wcsstr(line, L"until-told ")) {
            const DWORD test = DWORD(_wtoi(told + 11));
            // (or when the test itself is gone)
            HANDLE ends[] = { OpenEventW(SYNCHRONIZE, FALSE, SleepersEnd(test).c_str()), OpenProcess(SYNCHRONIZE, FALSE, test) };
            if (ends[0] && ends[1])
                WaitForMultipleObjects(2, ends, FALSE, ms);
            ExitProcess(7);
        }
        Sleep(ms);
        ExitProcess(7);
    }
} sleeping_copy;

int failed = 0;

void Expect(bool ok, const char* what, long long detail = 0)
{
    if (ok)
        return;
    failed++;
    std::printf("FAIL: update: %s (%lld)\n", what, detail);
}

using namespace update;

//---------------------------------------------------------------------------------------------

void VersionTests()
{
    // In rising order, each below all that follow
    const char* order[] = { "0.9.2", "0.11.1", "0.11.1-3-gabc1234", "0.11.1-50-gabc1234", "0.12.0-beta.1", "0.12.0-beta.2",
                            "0.12.0-beta.11", "0.12.0-rc.1", "0.12.0", "0.12.0-0-gabc1234-dirty", "0.12.0-7-g00ff00aa", "v0.12.1",
                            "1.0.0-1", "1.0.0-alpha", "1.0.0-alpha.1", "1.0.0-alpha.beta", "1.0.0", "1.2.0", "1.10.0" };
    for (size_t i = 0; i < std::size(order); i++)
        for (size_t j = 0; j < std::size(order); j++) {
            auto a = Version::Parse(order[i]), b = Version::Parse(order[j]);
            Expect(a && b, "a version reads", (long long)i);
            if (a && b)
                Expect(a->Compare(*b) == (i < j ? -1 : i > j ? 1 : 0), "versions in order", (long long)(i * 100 + j));
        }
    for (const char* wrong : { "", "v", "1", "1.2", "1.2.3.4", "1.2.x", "01.2.3", "1.2.3-", "1.2.3-a..b", "1.2.3 ", " 1.2.3", "1.2.3+x",
                               "1234567.0.0", "-1.0.0", "1.2.3-b\xC3\xA9", "vv1.2.3", "V1.2.3", "1.2.3-a/b" })
        Expect(!Version::Parse(wrong), wrong);
    Expect(Version::Parse("0.12.0-3-gabcd")->SameRelease(*Version::Parse("v0.12.0")), "a build after a release is of it");
    Expect(!Version::Parse("0.12.0-beta.1")->SameRelease(*Version::Parse("0.12.0")), "a beta is not the release");
    Expect(Version::Parse("v1.0.0-beta.2")->Text() == "1.0.0-beta.2", "a version as text");

    Version own = *Version::Parse("0.12.0");
    Expect(WorthTelling(own, *Version::Parse("0.12.1"), "", ""), "a newer version is told");
    Expect(!WorthTelling(own, own, "", "") && !WorthTelling(own, *Version::Parse("0.11.9"), "", ""), "the same or an older one is not");
    Expect(!WorthTelling(own, *Version::Parse("0.12.1"), "0.12.1", ""), "nor a skipped one");
    Expect(!WorthTelling(own, *Version::Parse("0.12.1"), "", "0.12.1"), "nor one told before");
    Expect(WorthTelling(own, *Version::Parse("0.12.2"), "0.12.1", "0.12.1"), "but the next one is");
    Expect(WorthTelling(own, *Version::Parse("0.12.1"), "nonsense", "?"), "a damaged note keeps nothing back");
    Expect(WorthTelling(own, *Version::Parse("0.12.1"), "999999.0.0", ""), "nor does skipping a version there never was");
}

const std::string kDigest(64, 'a');

/// GitHub's answer, in the form it has (documented; checked by hand once), with made-up values
std::string Answer(const std::string& base, const std::string& tag, uint64_t setup_size, const std::string& setup_digest,
                   uint64_t zip_size, const std::string& zip_digest, uint64_t sums_size, const std::string& sums_digest)
{
    std::string v = tag.substr(1), at = base + "/OverbuiltWorks/lightswitch/releases/download/" + tag + "/";
    auto asset = [&](const std::string& name, uint64_t size, const std::string& digest) {
        return "{\"url\":\"https://api.example/1\",\"id\":1,\"name\":\"" + name
            + "\",\"label\":null,\"uploader\":{\"login\":\"x\",\"site_admin\":false},\"content_type\":\"application/zip\",\"state\":"
              "\"uploaded\",\"size\":"
            + std::to_string(size) + ",\"digest\":\"sha256:" + digest + "\",\"download_count\":3,\"browser_download_url\":\"" + at + name + "\"}";
    };
    return "{\"url\":\"https://api.example/9\",\"id\":9,\"author\":{\"login\":\"x\",\"id\":2},\"tag_name\":\"" + tag
        + "\",\"target_commitish\":\"main\",\"name\":\"Lightswitch " + v
        + " (beta)\",\"draft\":false,\"immutable\":false,\"prerelease\":false,\"created_at\":\"2027-01-01T00:00:00Z\",\"assets\":["
        + asset("Lightswitch-" + v + "-portable.zip", zip_size, zip_digest) + "," + asset("Lightswitch-" + v + "-Setup.exe", setup_size, setup_digest)
        + "," + asset("SHA256SUMS.txt", sums_size, sums_digest)
        + "],\"tarball_url\":\"x\",\"body\":\"### New\\r\\n\\r\\n- **A thing** that\\r\\n  goes on, \\u00e9 \\ud83d\\ude00.\\r\\n\"}";
}

void AnswerTests()
{
    std::string good = Answer("https://github.com", "v0.12.1", 1800000, kDigest, 2200000, kDigest, 193, kDigest);
    auto r = ParseRelease(good);
    Expect(r && r->version.Text() == "0.12.1" && r->assets.size() == 3 && !r->draft && !r->beta, "an answer reads");
    if (r) {
        Expect(r->notes == L"New\r\n\r\n\x2022 A thing that goes on, \x00E9 \xD83D\xDE00.", "its notes as plain text", (long long)r->notes.size());
        auto setup = PickFiles(*r, Copy::Installed), zip = PickFiles(*r, Copy::Portable);
        Expect(setup && setup->package.name == "Lightswitch-0.12.1-Setup.exe" && setup->sums.name == "SHA256SUMS.txt", "the installer picked");
        Expect(zip && zip->package.name == "Lightswitch-0.12.1-portable.zip", "the zip picked");
        for (int wrong = 0; wrong < 8; wrong++) {
            Release other = *r;
            Asset& a = other.assets[1];
            switch (wrong) {
            case 0:
                a.sha256.clear();
                break;
            case 1:
                a.url = "https://github.com.example/OverbuiltWorks/lightswitch/releases/download/v0.12.1/Lightswitch-0.12.1-Setup.exe";
                break;
            case 2:
                a.url = "http://github.com/OverbuiltWorks/lightswitch/releases/download/v0.12.1/Lightswitch-0.12.1-Setup.exe";
                break;
            case 3:
                a.url = "https://github.com/OverbuiltWorks/lightswitch/releases/download/v0.12.0/Lightswitch-0.12.1-Setup.exe";
                break;
            case 4:
                a.size = max_package + 1;
                break;
            case 5:
                other.assets.push_back(a);
                break;
            case 6:
                other.assets.pop_back();
                break;
            default:
                a.size = 0;
                break;
            }
            Expect(!PickFiles(other, Copy::Installed), "a release with a wrong file is refused", wrong);
        }
    }
    // Every cut of it, and damage in the middle, is refused without harm
    for (size_t n = 0; n < good.size(); n++)
        Expect(!ParseRelease(std::string_view(good).substr(0, n)), "a cut answer is refused", (long long)n);
    for (size_t n = 0; n < good.size(); n += 3) {
        std::string bad = good;
        bad[n] = char(bad[n] ^ 0x15);
        (void)ParseRelease(bad);
    }
    std::string deep(5000, '[');
    for (const std::string& wrong : { std::string("[]"), std::string("null"), std::string("{}"), std::string("{\"tag_name\":\"v1.0.0\"}"), deep,
                                      good + "x", std::string("{\"tag_name\":\"nightly\",\"draft\":false,\"prerelease\":false,\"assets\":[]}"),
                                      std::string("{\"tag_name\":\"v1.0.0-3-gabcd\",\"draft\":false,\"prerelease\":false,\"assets\":[]}"),
                                      std::string("{\"tag_name\":\"v1.0.0\",\"draft\":0,\"prerelease\":false,\"assets\":[]}"),
                                      std::string("{\"tag_name\":\"v1.0.0\",\"draft\":false,\"prerelease\":false,\"assets\":[1]}") })
        Expect(!ParseRelease(wrong), "not an answer about a release", (long long)wrong.size());
    auto none = ParseRelease("{\"tag_name\":\"v1.0.0\",\"draft\":false,\"prerelease\":false,\"body\":null,\"assets\":[]}");
    Expect(none && none->notes.empty() && !PickFiles(*none, Copy::Installed), "a release without files or notes");

    Expect(PlainNotes("## A\n\ntext `code` and [a link](https://example.org) <b>x</b>\nmore\n\n\n* one\n  * two\n```\nraw\n```\n![p](q)")
               == L"A\r\n\r\ntext code and a link x more\r\n\r\n\x2022 one\r\n    \x2022 two raw",
           "Markdown as plain text");
    Expect(PlainNotes("a\xE2\x80\xAE" "b\x07 2 * 3").find(L"ab 2 * 3") == 0, "no characters that turn the text");
    Expect(PlainNotes(std::string(500000, 'x')).size() <= 30000 && PlainNotes("").empty() && PlainNotes("[a](b\n**").size() < 9, "odd notes");

    std::string two = kDigest + "  a.zip\n" + std::string(64, 'B') + " *b.exe\r\n";
    auto sums = ParseSums(two);
    Expect(sums && sums->size() == 2 && (*sums)[1].first == "b.exe" && (*sums)[1].second == std::string(64, 'b'), "checksums read");
    for (const std::string& wrong : { std::string(), std::string("\n"), kDigest + " a.zip", kDigest.substr(1) + "  a.zip\n", kDigest + "  ../a.zip\n",
                                      two + kDigest + "  A.ZIP\n", std::string(64, 'g') + "  a\n", kDigest + "  \n", std::string("<html>\n") })
        Expect(!ParseSums(wrong), "a damaged list of checksums is refused", (long long)wrong.size());
}

void AddressTests()
{
    auto allowed = [](const char* text) {
        auto url = ParseUrl(text);
        return url && AllowedUrl(*url);
    };
    for (const char* good : { "https://github.com/a", "https://api.github.com/x?y=1", "https://objects.githubusercontent.com/a?b=c%20d",
                              "https://release-assets.githubusercontent.com/a", "https://GitHub.com:443/a" })
        Expect(allowed(good), good);
    for (const char* bad : { "http://github.com/a", "https://github.com:444/a", "https://github.com.evil.example/a", "https://evilgithub.com/",
                             "https://githubusercontent.com/", "https://evilgithubusercontent.com/", "https://x@github.com/", "https://github.com@evil.example/",
                             "https://evil.example/github.com", "https://gist.github.com/", "https://127.0.0.1/", "https://[::1]/", "ftp://github.com/",
                             "https://github.com\\.evil.example/", "https://github.com /", "//github.com/", "", "https://", "https:///a", "https://github.com./",
                             "https://github.com:99999/", "https://github.com:/", "file:///c:/x", "https://git\xC4\xB1hub.com/" })
        Expect(!allowed(bad), bad);
    auto url = ParseUrl("https://github.com?x#y");
    Expect(url && url->path == "/?x", "a path is made whole");
}

void PlaceTests()
{
    Expect(ScoopApp(L"C:\\Users\\a\\scoop\\apps\\lightswitch\\current\\Lightswitch.exe", true) == L"lightswitch", "Scoop's folder");
    Expect(ScoopApp(L"D:\\s\\apps\\lightswitch-beta\\0.12.0\\Lightswitch.exe", true) == L"lightswitch-beta", "another name and root");
    Expect(ScoopApp(L"C:\\Users\\a\\scoop\\apps\\lightswitch\\current\\Lightswitch.exe", false).empty(), "not without Scoop's record");
    Expect(ScoopApp(L"C:\\apps\\Lightswitch.exe", true).empty() && ScoopApp(L"C:\\apps\\a & b\\1\\Lightswitch.exe", true).empty()
               && ScoopApp(L"Lightswitch.exe", true).empty(),
           "other folders");
    Expect(ScoopCommand(L"lightswitch", false) == L"scoop update lightswitch" && ScoopCommand(L"x", true) == L"scoop update x --global", "its command");

    constexpr uint64_t now = 1800000000, day = 86400;
    Expect(LookIn(now, 0, 0, 5) == 0 && LookIn(now, now + 5 * day, 0, 5) == 0, "never looked, or a clock that was wrong");
    for (uint32_t luck : { 0u, 77777u, 0xFFFFFFFFu }) {
        uint64_t in = LookIn(now, now, 0, luck);
        Expect(in >= 7 * day && in < 8 * day, "a week, and up to a day more", (long long)in);
        Expect(LookIn(now, now - 8 * day, 0, luck) == 0, "then it is time");
        in = LookIn(now, now, 1, luck);
        Expect(in >= 6 * 3600 && in < 12 * 3600, "a failed look: some hours later", (long long)in);
        Expect(LookIn(now, now, 50, luck) <= 8 * day, "at most a week later");
        Expect(FirstLookAfter(luck) >= 900 && FirstLookAfter(luck) < 1800, "not right after the start");
    }
}

//---------------------------------------------------------------------------------------------
// The server on 127.0.0.1

class Server
{
public:
    using Handler = std::function<void(SOCKET, const std::string& request)>;

    Server()
    {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in at {};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int size = sizeof(at);
        bind(listener, reinterpret_cast<sockaddr*>(&at), sizeof(at));
        getsockname(listener, reinterpret_cast<sockaddr*>(&at), &size);
        port = ntohs(at.sin_port);
        listen(listener, 16);
        thread = std::thread([this] {
            for (;;) {
                SOCKET client = accept(listener, nullptr, nullptr);
                if (client == INVALID_SOCKET)
                    return;
                Answer(client);
                shutdown(client, SD_SEND);
                char rest[256];
                DWORD wait = 200;
                setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof(wait));
                while (recv(client, rest, sizeof(rest), 0) > 0) {
                }
                closesocket(client);
            }
        });
    }
    ~Server()
    {
        closesocket(listener);
        thread.join();
        WSACleanup();
    }

    std::string Base() const { return "http://127.0.0.1:" + std::to_string(port); }
    void On(const std::string& path, Handler handler)
    {
        std::lock_guard lock(mutex);
        handlers[path] = std::move(handler);
    }
    /// 200 with this body
    void Serve(const std::string& path, std::string body)
    {
        On(path, [body = std::move(body)](SOCKET s, const std::string&) {
            Send(s, "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        });
    }
    void Say(const std::string& path, std::string head)
    {
        On(path, [head = std::move(head)](SOCKET s, const std::string&) {
            Send(s, "HTTP/1.1 " + head + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        });
    }
    static bool Send(SOCKET s, const std::string& data)
    {
        size_t sent = 0;
        while (sent < data.size()) {
            int n = send(s, data.data() + sent, int(std::min<size_t>(data.size() - sent, 65536)), 0);
            if (n <= 0)
                return false;
            sent += size_t(n);
        }
        return true;
    }
    int Asked() const { return asked; }

private:
    SOCKET listener = INVALID_SOCKET;
    std::thread thread;
    std::mutex mutex;
    std::map<std::string, Handler> handlers;
    std::atomic<int> asked { 0 };

public:
    uint16_t port = 0;

private:
    void Answer(SOCKET client)
    {
        std::string request;
        char part[2048];
        while (request.find("\r\n\r\n") == std::string::npos) {
            int n = recv(client, part, sizeof(part), 0);
            if (n <= 0)
                return;
            request.append(part, size_t(n));
        }
        asked++;
        std::string path = request.substr(request.find(' ') + 1);
        path = path.substr(0, path.find(' '));
        Handler handler;
        {
            std::lock_guard lock(mutex);
            if (auto it = handlers.find(path); it != handlers.end())
                handler = it->second;
        }
        if (handler)
            handler(client, request);
        else
            Send(client, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    }
};

uint16_t test_port = 0;
bool TestAddress(const Url& url) { return !url.https && url.host == "127.0.0.1" && url.port == test_port; }

Rules TestRules()
{
    Rules rules;
    rules.allowed = TestAddress;
    rules.use_proxy = false;
    // (long enough for a busy PC: what is to run out is set shorter where it is tested)
    rules.step_ms = 20000;
    rules.answer_ms = 40000;
    rules.download_ms = 60000;
    return rules;
}

void NetTests(Server& server)
{
    std::atomic<bool> cancel { false };
    std::string text;
    Rules rules = TestRules();
    auto get = [&](const std::string& path, uint64_t most = 100000, std::optional<uint64_t> exactly = std::nullopt) {
        return GetText(server.Base() + path, rules, most, exactly, cancel, text).error;
    };
    std::string request;
    server.On("/plain?x=%20y", [&](SOCKET s, const std::string& r) {
        request = r;
        Server::Send(s, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nSet-Cookie: a=b\r\nConnection: close\r\n\r\nhello");
    });
    Expect(get("/plain?x=%20y") == Error::None && text == "hello", "a plain answer");
    get("/plain?x=%20y");
    Expect(request.find("User-Agent: Lightswitch\r\n") != std::string::npos && request.find("Cookie") == std::string::npos
               && request.find("Referer") == std::string::npos && request.find("Accept-Language") == std::string::npos,
           "nothing about this PC is sent");

    server.Say("/moved", "302 Found\r\nLocation: " + server.Base() + "/plain?x=%20y");
    server.Say("/here", "307 Temporary Redirect\r\nLocation: /moved");
    Expect(get("/here") == Error::None && text == "hello", "sent on, to a whole address and to a path");
    server.Say("/loop", "302 Found\r\nLocation: /loop");
    int before = server.Asked();
    Expect(get("/loop") == Error::Address && server.Asked() - before == rules.hops + 1, "sent round in circles");
    // Never connected to: "localhost" is this very server, under a name that is not allowed
    server.Say("/away", "302 Found\r\nLocation: http://localhost:" + std::to_string(server.port) + "/plain?x=%20y");
    before = server.Asked();
    Expect(get("/away") == Error::Address && server.Asked() == before + 1, "sent to an address that isn't allowed");
    server.Say("/file", "302 Found\r\nLocation: file:///c:/windows/win.ini");
    server.Say("/nowhere", "302 Found");
    server.Say("/other", "302 Found\r\nLocation: //127.0.0.1/x");
    Expect(get("/file") == Error::Address && get("/nowhere") == Error::Address && get("/other") == Error::Address, "sent to no address at all");
    Expect(GetText("https://github.com/", rules, 1, std::nullopt, cancel, text).error == Error::Address, "the test's rules keep GitHub out");

    server.Say("/limit", "403 Forbidden\r\nX-RateLimit-Remaining: 0\r\nX-RateLimit-Reset: " + std::to_string(time(nullptr) + 600));
    Problem p = GetText(server.Base() + "/limit", rules, 1000, std::nullopt, cancel, text);
    Expect(p.error == Error::RateLimited && p.detail > uint64_t(time(nullptr)) + 500, "too many questions, and when again", (long long)p.detail);
    server.Say("/limit2", "429 Too Many Requests\r\nRetry-After: 99999999999");
    p = GetText(server.Base() + "/limit2", rules, 1000, std::nullopt, cancel, text);
    Expect(p.error == Error::RateLimited && p.detail == 0, "an unlikely time is not shown");
    server.Say("/no", "403 Forbidden");
    server.Say("/proxy", "407 Proxy Authentication Required\r\nProxy-Authenticate: NTLM");
    server.Say("/broken", "500 Internal Server Error");
    Expect(get("/no") == Error::Server && get("/missing") == Error::Server && get("/broken") == Error::Server, "other refusals");
    Expect(get("/proxy") == Error::Proxy, "a proxy that wants a sign-in");

    server.On("/cut", [](SOCKET s, const std::string&) { Server::Send(s, "HTTP/1.1 200 OK\r\nContent-Length: 500\r\n\r\nonly this"); });
    Expect(get("/cut") == Error::Truncated, "a cut answer");
    server.Serve("/ten", "0123456789");
    Expect(get("/ten", 100, 10) == Error::None && get("/ten", 100, 11) == Error::Truncated && get("/ten", 100, 9) == Error::TooBig
               && get("/ten", 5) == Error::TooBig,
           "sizes are kept to");
    server.On("/endless", [](SOCKET s, const std::string&) {
        Server::Send(s, "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n");
        std::string part(65536, 'x');
        while (Server::Send(s, part)) {
        }
    });
    Expect(get("/endless", 1000000) == Error::TooBig && text.size() <= 1000000, "an endless answer", (long long)text.size());
    server.On("/huge", [](SOCKET s, const std::string&) { Server::Send(s, "HTTP/1.1 200 OK\r\nContent-Length: 99999999999\r\n\r\nx"); });
    Expect(get("/huge") == Error::TooBig, "an answer that says it is huge");
    server.On("/garbage", [](SOCKET s, const std::string&) { Server::Send(s, "\x01\x02 no HTTP at all\r\n\r\n"); });
    Expect(get("/garbage") != Error::None, "no HTTP");

    // Silence, and a byte now and then that would keep every single wait short
    rules.step_ms = 400;
    server.On("/silent", [](SOCKET s, const std::string&) {
        char c;
        recv(s, &c, 1, 0);
    });
    uint64_t start = ran_clock::Ms();
    Expect(get("/silent") == Error::TimedOut && ran_clock::Ms() - start < 9000, "a server that says nothing", (long long)(ran_clock::Ms() - start));
    rules = TestRules();
    rules.answer_ms = 700;
    server.On("/drip", [](SOCKET s, const std::string&) {
        Server::Send(s, "HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n");
        for (int i = 0; i < 200 && Server::Send(s, "x"); i++)
            Sleep(50);
    });
    start = ran_clock::Ms();
    Expect(get("/drip") == Error::TimedOut && ran_clock::Ms() - start < 6000, "one that drips", (long long)(ran_clock::Ms() - start));
    rules = TestRules();
    std::thread later([&] {
        Sleep(300);
        cancel = true;
    });
    start = ran_clock::Ms();
    Expect(get("/drip") == Error::Cancelled && ran_clock::Ms() - start < 6000, "cancelled in the middle");
    later.join();
    cancel = false;

    // A port nobody listens on
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in at {};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof(at);
    bind(s, reinterpret_cast<sockaddr*>(&at), sizeof(at));
    getsockname(s, reinterpret_cast<sockaddr*>(&at), &size);
    uint16_t real = std::exchange(test_port, ntohs(at.sin_port));
    Expect(GetText("http://127.0.0.1:" + std::to_string(test_port) + "/", rules, 100, std::nullopt, cancel, text).error == Error::Offline,
           "no connection");
    test_port = real;
    closesocket(s);
}

//---------------------------------------------------------------------------------------------
// The zip

void Put16(std::string& s, uint32_t v)
{
    s += char(v & 255);
    s += char((v >> 8) & 255);
}
void Put32(std::string& s, uint32_t v)
{
    Put16(s, v & 0xFFFF);
    Put16(s, v >> 16);
}

struct Entry
{
    std::string name, data;
    uint32_t flags = 0, method = 0;
    std::string packed; ///< for method 8
    std::string local_name; ///< when the two disagree
    uint32_t crc_damage = 0, size_damage = 0, made_by = 20, attributes = 0;
};

std::string Zip(const std::vector<Entry>& entries)
{
    std::string out, directory;
    for (const Entry& e : entries) {
        const std::string& packed = e.method ? e.packed : e.data;
        const std::string& local = e.local_name.empty() ? e.name : e.local_name;
        uint32_t crc = Crc32(reinterpret_cast<const uint8_t*>(e.data.data()), e.data.size()) ^ e.crc_damage, at = uint32_t(out.size());
        auto common = [&](std::string& s) {
            Put16(s, 20);
            Put16(s, e.flags);
            Put16(s, e.method);
            Put32(s, 0);
            Put32(s, crc);
            Put32(s, uint32_t(packed.size()));
            Put32(s, uint32_t(e.data.size()) + e.size_damage);
        };
        Put32(out, 0x04034B50);
        common(out);
        Put16(out, uint32_t(local.size()));
        Put16(out, 0);
        out += local + packed;
        Put32(directory, 0x02014B50);
        Put16(directory, e.made_by);
        common(directory);
        Put16(directory, uint32_t(e.name.size()));
        Put32(directory, 0); // extra, comment
        Put32(directory, 0); // disk, inside attributes
        Put32(directory, e.attributes);
        Put32(directory, at);
        directory += e.name;
    }
    uint32_t start = uint32_t(out.size());
    out += directory;
    Put32(out, 0x06054B50);
    Put32(out, 0);
    Put16(out, uint32_t(entries.size()));
    Put16(out, uint32_t(entries.size()));
    Put32(out, uint32_t(directory.size()));
    Put32(out, start);
    Put16(out, 0);
    return out;
}

std::vector<uint8_t> Bytes(const std::string& s) { return { s.begin(), s.end() }; }

std::string FromHex(std::string_view hex)
{
    std::string out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2)
        out += char(strtoul(std::string(hex.substr(i, 2)).c_str(), nullptr, 16));
    return out;
}

void ZipTests()
{
    // Made with zlib: a block with codes of its own, and one with the fixed ones
    std::string text;
    for (int i = 0; i < 40; i++)
        text += "line " + std::to_string(i * i) + " of the sample text, the quick brown fox\n";
    const std::string packed = FromHex(
        "95944b0ec2300c44f79cc2076011a7ceef3850a5a222347c82e8f111dce06da351c6f6b3a7ad5b15277d9171a9f23addeeadcaa8fb38fe1f1eef75becaf9d93f"
        "9b2c7d3fb49f5c99dc98bcc06222d3fbc0f413fcdf60fd118e27c3e9aba3743d7530a3c828e3422153ca3e50870c7b98bcd1c5a37746499b51870c7b081e4e29"
        "24c82152d2913a24da43a253ca9443a1a44bc4a941d7551dbd08557a748aef5a3d8d0e9d703a190ec00032f60b");
    const std::string fixed = FromHex("f3c94ccf28292ecf2c49ce50f0c1ce0600");
    std::vector<uint8_t> out(text.size());
    Expect(Inflate(reinterpret_cast<const uint8_t*>(packed.data()), packed.size(), out) && std::string(out.begin(), out.end()) == text, "inflate");
    Expect(Crc32(out.data(), out.size()) == 0x7f03d103, "crc-32");
    std::vector<uint8_t> small(35);
    Expect(Inflate(reinterpret_cast<const uint8_t*>(fixed.data()), fixed.size(), small)
               && std::string(small.begin(), small.end()) == "Lightswitch Lightswitch Lightswitch",
           "inflate with the fixed codes");
    for (size_t size : { text.size() - 1, text.size() + 1, size_t(0) }) {
        std::vector<uint8_t> wrong(size);
        Expect(!Inflate(reinterpret_cast<const uint8_t*>(packed.data()), packed.size(), wrong), "inflate to another size", (long long)size);
    }
    for (size_t n = 0; n < packed.size(); n++) {
        std::string cut = packed.substr(0, n); // (a buffer of its own, for a memory checker)
        Expect(!Inflate(reinterpret_cast<const uint8_t*>(cut.data()), cut.size(), out), "inflate a cut stream", (long long)n);
    }
    uint32_t dice = 12345;
    for (int i = 0; i < 20000; i++) {
        std::string bad = i % 2 ? packed : fixed;
        for (int k = 0; k < 3; k++) {
            dice = dice * 1664525 + 1013904223;
            bad[(dice >> 8) % bad.size()] = char(dice >> 24);
        }
        (void)Inflate(reinterpret_cast<const uint8_t*>(bad.data()), bad.size(), out);
    }

    Entry plain { "Lightswitch.exe", "program" }, deflated { "README.txt", text, 0, 8, packed };
    std::string good = Zip({ plain, deflated });
    auto files = ReadZip(Bytes(good));
    Expect(files.size() == 2 && files[0].name == "Lightswitch.exe" && std::string(files[1].data.begin(), files[1].data.end()) == text, "a zip reads");
    Expect(ReadZip(Bytes(good + "x")).empty() && ReadZip({}).empty() && ReadZip(Bytes("PK")).empty(), "no zip");
    for (size_t n = 0; n < good.size(); n += 7)
        Expect(ReadZip(Bytes(good.substr(0, n))).empty(), "a cut zip", (long long)n);
    for (int i = 0; i < 20000; i++) {
        std::string bad = good;
        for (int k = 0; k < 2; k++) {
            dice = dice * 1664525 + 1013904223;
            bad[bad.size() - 1 - (dice >> 8) % 180] = char(dice >> 24);
        }
        (void)ReadZip(Bytes(bad));
    }
    for (const char* name : { "../x.exe", "..\\x.exe", "a/b.txt", "a\\b.txt", "C:x", "/x", "", ".hidden", "x.", "x ", "nul", "COM1.txt", "aux.exe", "a:b", "a*b", "a\xC3\xA9" })
        Expect(ReadZip(Bytes(Zip({ plain, { name, "x" } }))).empty(), name);
    Expect(ReadZip(Bytes(Zip({ plain, { "LIGHTSWITCH.EXE", "x" } }))).empty(), "one name twice");
    Entry e = plain;
    e.flags = 1;
    Expect(ReadZip(Bytes(Zip({ e }))).empty(), "an encrypted file");
    e = plain;
    e.crc_damage = 1;
    Expect(ReadZip(Bytes(Zip({ e }))).empty(), "a wrong checksum");
    e = plain;
    e.local_name = "Lightswitch.dll";
    Expect(ReadZip(Bytes(Zip({ e }))).empty(), "two names for one file");
    e = deflated;
    e.size_damage = 0x70000000;
    Expect(ReadZip(Bytes(Zip({ e }))).empty(), "a size that can't be");
    e = plain;
    e.made_by = 0x314;
    e.attributes = 0xA1FF0000;
    Expect(ReadZip(Bytes(Zip({ e }))).empty(), "a link");
    e = plain;
    e.method = 12;
    Expect(ReadZip(Bytes(Zip({ e }))).empty(), "another compression");
}

//---------------------------------------------------------------------------------------------
// Files

std::wstring temp;

void Write(const std::wstring& path, const std::string& text)
{
    File f(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    DWORD n = 0;
    Expect(f && WriteFile(f.Get(), text.data(), DWORD(text.size()), &n, nullptr), "a test file is written");
}

std::string Read(const std::wstring& path)
{
    File f(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    char text[200] = {};
    DWORD n = 0;
    return f && ReadFile(f.Get(), text, sizeof(text), &n, nullptr) ? std::string(text, n) : std::string("(none)");
}

std::string Text(const Held& held)
{
    const std::vector<uint8_t> whole = ReadHeld(held);
    return { whole.begin(), whole.end() };
}

bool There(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::wstring Folder(const wchar_t* name)
{
    std::wstring folder = temp + L"\\" + name;
    CreateDirectoryW(folder.c_str(), nullptr);
    return folder;
}

std::wstring OwnExe()
{
    wchar_t path[1024] = {};
    GetModuleFileNameW(nullptr, path, 1024);
    return path;
}

/// A signer as Windows would describe one, for what the comparison makes of it
Signer Somebody(const wchar_t* subject = L"CN=A, L=Here, C=US", const char* root = "root", const char* identity = "profile:1", bool for_code = true)
{
    return { Signer::State::Valid, subject, root, identity, for_code, true };
}

std::string WholeFile(const std::wstring& path)
{
    Held held;
    return Hold(path, held) ? std::string() : Text(held);
}

void PinTests()
{
    using State = Signer::State;
    const Signer none { State::Unsigned }, broken { State::Broken }, a = Somebody();
    for (const Signer& other : { none, broken, a })
        Expect(SignedAlike(none, other) && !SignedAlike(broken, other), "an unsigned copy asks for nothing, one with a broken signature takes nothing");
    Expect(SignedAlike(a, Somebody()) && !SignedAlike(a, none) && !SignedAlike(a, broken), "a signed one takes its own signer's only");
    Expect(!SignedAlike(a, Somebody(L"CN=A, L=There, C=US")), "another subject");
    Expect(!SignedAlike(a, Somebody(L"CN=A, L=Here, C=US", "another root")), "the same name in a certificate of another authority");
    Expect(!SignedAlike(a, Somebody(L"CN=A, L=Here, C=US", "root", "profile:2")), "the same name in another customer's profile");
    Expect(!SignedAlike(a, Somebody(L"CN=A, L=Here, C=US", "root", "key:1")), "the same name with an ordinary key");
    Expect(!SignedAlike(a, Somebody(L"CN=A, L=Here, C=US", "root", "profile:1", false)), "a certificate that isn't for signing code");
    Expect(!SignedAlike(Somebody(L"", "", ""), Somebody(L"", "", "")), "nothing known is nobody");

    // As Azure Artifact Signing writes them (the numbers are Microsoft's example and Git for Windows')
    const std::string code = "1.3.6.1.5.5.7.3.3", general = "1.3.6.1.4.1.311.97.1.0", one = "1.3.6.1.4.1.311.97.990309390.766961637.194916062.941502583",
                      two = "1.3.6.1.4.1.311.97.177711688.598179283.712612467.43126665";
    Expect(ProfileIn({ general, code, one }) == one && ProfileIn({ two, code }) == two, "the profile's number");
    Expect(ProfileIn({ general, code }).empty() && ProfileIn({ code }).empty() && ProfileIn({}).empty(), "what every certificate of the service has is none");
    Expect(ProfileIn({ one, two }).empty() && ProfileIn({ "1.3.6.1.4.1.311.97." }).empty(), "two of them, or half a one");

    Expect(NotRevoked(ERROR_SUCCESS) == true, "looked up: not revoked");
    for (long revoked : { long(CERT_E_REVOKED), long(CRYPT_E_REVOKED), long(TRUST_E_EXPLICIT_DISTRUST), long(TRUST_E_BAD_DIGEST), long(CERT_E_UNTRUSTEDROOT), 5L })
        Expect(NotRevoked(revoked) == false, "revoked, or no longer right", revoked);
    for (long unknown : { long(CRYPT_E_REVOCATION_OFFLINE), long(CERT_E_REVOCATION_FAILURE), long(CRYPT_E_NO_REVOCATION_CHECK) })
        Expect(!NotRevoked(unknown), "offline is neither", unknown);

    const std::string x(64, 'a'), y(64, 'b'), list = "libusb-1.0.dll=" + x + ";other.dll=" + y;
    Expect(DigestIn(list, "LIBUSB-1.0.dll") == x && DigestIn(list, "other.dll") == y, "the libraries a program names");
    Expect(DigestIn(list, "usb-1.0.dll").empty() && DigestIn(list, "").empty() && DigestIn("libusb-1.0.dll=" + x.substr(1), "libusb-1.0.dll").empty()
               && DigestIn("", "libusb-1.0.dll").empty() && DigestIn("libusb-1.0.dll", "libusb-1.0.dll").empty(),
           "and no other");
    Expect(LibrariesFit(list, { { "other.dll", y }, { "libusb-1.0.dll", x } }, true), "exactly those");
    Expect(!LibrariesFit(list, { { "libusb-1.0.dll", x }, { "other.dll", x } }, false), "an older one under the same name");
    Expect(!LibrariesFit(list, { { "libusb-1.0.dll", x } }, false), "one missing (the old one would stay)");
    Expect(!LibrariesFit(list, { { "libusb-1.0.dll", x }, { "other.dll", y }, { "winusb.dll", x } }, false), "one too many, though it is a copy of a right one");
    Expect(!LibrariesFit("", { { "libusb-1.0.dll", x } }, true) && LibrariesFit("", { { "libusb-1.0.dll", x } }, false) && LibrariesFit("", {}, true),
           "a program that names none");
}

/// Real signatures, of programs that are there on most PCs (and on GitHub's build PCs)
void SignerTests(const std::wstring& temp)
{
    using State = Signer::State;
    const Signer none { State::Unsigned };
    Expect(OwnSigner().state == State::Unsigned && !OwnCopyIsSigned(), "the tests' own program has no signature");
    Expect(SignerOf({}).state == State::Broken, "a file that can't be read");

    std::vector<std::pair<std::wstring, Signer>> signed_files;
    wchar_t system[MAX_PATH] = {}, programs[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    GetEnvironmentVariableW(L"ProgramFiles", programs, MAX_PATH);
    const std::wstring windows = std::wstring(system) + L"\\", git = std::wstring(programs) + L"\\Git\\";
    int n = 0;
    for (const std::wstring& from : { windows + L"version.dll", windows + L"vcruntime140.dll", windows + L"msvcp140.dll", windows + L"cryptbase.dll",
                                      windows + L"bcrypt.dll", git + L"cmd\\git.exe", git + L"bin\\git.exe" }) {
        // (Windows' own files have several names, so a copy is held)
        std::wstring copy = temp + L"\\signed" + std::to_wstring(n++) + L".dll";
        Held held;
        if (!CopyFileW(from.c_str(), copy.c_str(), FALSE) || Hold(copy, held))
            continue;
        const Signer signer = SignerOf(held);
        const std::vector<uint8_t> whole = ReadHeld(held);
        held = {};
        if (signer.state != State::Valid)
            continue;
        signed_files.push_back({ copy, signer });
        Expect(signer.subject.find(L"CN=") != std::wstring::npos && signer.root.size() == 64 && signer.for_code, "its whole subject, its authority, its use");
        Expect(signer.identity.starts_with("key:") ? signer.identity.size() == 68 : signer.identity.starts_with("profile:1.3.6.1.4.1.311.97."), "its identity");

        // One byte changed: a signature, but a broken one. Without its entry in the headers: none
        std::string bytes(whole.begin(), whole.end()), changed = bytes;
        changed[bytes.size() / 2] = char(changed[bytes.size() / 2] ^ 1);
        std::wstring other = temp + L"\\changed.dll";
        Write(other, changed);
        Expect(!Hold(other, held) && SignerOf(held).state == State::Broken && !SignedAlike(signer, SignerOf(held)), "a changed file is refused");
        held = {};
        IMAGE_DOS_HEADER dos {};
        memcpy(&dos, bytes.data(), sizeof(dos));
        IMAGE_NT_HEADERS64 headers {};
        memcpy(&headers, bytes.data() + dos.e_lfanew, sizeof(headers));
        if (headers.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            // (what the signature covers stays the same without it: the build can note the digest before a file is signed)
            const std::string digest = ProgramDigest(whole);
            const size_t end = headers.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY].VirtualAddress;
            headers.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY] = {};
            headers.OptionalHeader.CheckSum ^= 0x1234;
            memcpy(bytes.data() + dos.e_lfanew, &headers, sizeof(headers));
            bytes.resize(end);
            Expect(digest.size() == 64 && ProgramDigest(Bytes(bytes)) == digest && ProgramDigest(Bytes(changed)) != digest, "the digest without the signature");
            Write(other, bytes);
            Expect(!Hold(other, held) && SignerOf(held).state == State::Unsigned && !SignedAlike(signer, SignerOf(held)), "nor one without its signature");
            held = {};
        }
    }
    Expect(ProgramDigest({}).empty() && ProgramDigest(Bytes("MZ")).empty() && ProgramDigest(Bytes(std::string(5000, 'M'))).empty(), "no program, no digest");

    // The library of the portable copy: one by the same signer gets as far as the program after it (which
    // is no Lightswitch here), one without a signature or by somebody else does not
    Release release;
    release.version = *Version::Parse("0.12.1");
    auto update_with = [&](const std::string& library, const std::string& program, const Signer& own) {
        const std::wstring dir = Folder(L"library"), zip = temp + L"\\library.zip";
        Write(dir + L"\\Lightswitch.exe", "old");
        Write(dir + L"\\libusb-1.0.dll", "old library");
        Write(zip, Zip({ { "libusb-1.0.dll", library }, { "Lightswitch.exe", program } }));
        Held held;
        Expect(!Hold(zip, held), "a zip with a library");
        Swap swap(dir);
        const Problem p = ReplaceFiles(held, release, dir + L"\\Lightswitch.exe", swap, true, own);
        Expect(Read(dir + L"\\Lightswitch.exe") == "old" && Read(dir + L"\\libusb-1.0.dll") == "old library", "refused: all as it was");
        return p.error;
    };
    int alike = 0, apart = 0, loaded = 0;
    for (const auto& [path, signer] : signed_files) {
        const std::string by_them = WholeFile(path);
        Expect(update_with(by_them, by_them, signer) == Error::OtherVersion, "a library by the same signer passes");
        Expect(update_with("no signature", by_them, signer) == Error::Signature, "one without a signature doesn't");
        Expect(update_with("no signature", by_them, none) == Error::OtherVersion, "an unsigned copy doesn't ask");
        for (const auto& [other_path, other] : signed_files) {
            const bool same = other.subject == signer.subject && other.root == signer.root && other.identity == signer.identity;
            (same ? alike : apart)++;
            Expect(SignedAlike(signer, other) == same, "two files: by the same signer, or not");
            if (!same)
                Expect(update_with(WholeFile(other_path), by_them, signer) == Error::Signature, "nor does somebody else's");
        }
    }

    // What a signed copy loads from its own folder. (Windows' libraries stand in for libusb)
    const std::wstring dir = Folder(L"beside"), name = L"libusb-1.0.dll", place = dir + L"\\" + name;
    auto load = [&](const std::string& library, const Signer& own, const std::string& libraries) {
        Write(place, library);
        std::string why;
        HMODULE module = LoadBeside(dir, name, own, libraries, why);
        Expect(!module == !why.empty(), "a reason when it isn't loaded");
        // (the delayed import finds it by its name)
        Expect(!module || GetModuleHandleW(name.c_str()) == module, "loaded under its name");
        if (module)
            FreeLibrary(module);
        return module != nullptr;
    };
    for (const auto& [path, signer] : signed_files) {
        const std::string library = WholeFile(path), list = "libusb-1.0.dll=" + ProgramDigest(Bytes(library));
        if (path.find(L"signed0") == std::wstring::npos && path.find(L"signed1") == std::wstring::npos)
            continue; // (the two that can be loaded anywhere)
        Expect(load(library, signer, list), "the library that belongs to a signed copy");
        loaded++;
        Expect(!load(library, signer, ""), "one the program doesn't name");
        Expect(!load(library, signer, "libusb-1.0.dll=" + std::string(64, '0')), "an older one, signed by the same");
        Expect(load(library, { State::Broken }, list), "a copy whose own signature this Windows can't confirm yet: still the library it names");
        Expect(!load(library, { State::Broken }, "") && !load(library, { State::Broken }, "libusb-1.0.dll=" + std::string(64, '0')), "and no other");
        Signer elsewhere = signer;
        elsewhere.identity = "profile:1";
        Expect(!load(library, elsewhere, list), "one signed by somebody else");
        std::string unsigned_one = library;
        IMAGE_DOS_HEADER dos {};
        memcpy(&dos, library.data(), sizeof(dos));
        const size_t entry = dos.e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader.DataDirectory) + IMAGE_DIRECTORY_ENTRY_SECURITY * sizeof(IMAGE_DATA_DIRECTORY);
        std::fill_n(unsigned_one.begin() + ptrdiff_t(entry), sizeof(IMAGE_DATA_DIRECTORY), char(0));
        Expect(!load(unsigned_one, signer, "libusb-1.0.dll=" + ProgramDigest(Bytes(unsigned_one))), "one without a signature, for a signed copy");
        Expect(load(unsigned_one, none, ""), "which a copy without one loads: a build of your own");
    }
    DeleteFileW(place.c_str());
    std::string why;
    Expect(!LoadBeside(dir, name, signed_files.empty() ? none : signed_files[0].second, "", why) && !why.empty(), "no library at all");

    // What the library needs comes from System32, though something of that name lies beside it
    const std::wstring needy = windows + L"newdev.dll", needs = L"devrtl.dll";
    if (!GetModuleHandleW(needs.c_str()) && CopyFileW(needy.c_str(), place.c_str(), FALSE)) {
        Write(dir + L"\\" + needs, signed_files.empty() ? "x" : WholeFile(signed_files[0].first));
        why.clear();
        HMODULE module = LoadBeside(dir, name, none, "", why);
        wchar_t from[MAX_PATH] = {};
        if (HMODULE its = GetModuleHandleW(needs.c_str()))
            GetModuleFileNameW(its, from, MAX_PATH);
        Expect(module && _wcsnicmp(from, windows.c_str(), windows.size()) == 0, "a library planted beside it is not taken", module != nullptr);
        if (module)
            FreeLibrary(module);
        std::printf("update: a planted library was tried\n");
    }
    DeleteFileW((dir + L"\\" + needs).c_str());

    // A program folder whose path is longer than Windows' old limit
    std::wstring deep = temp;
    for (int i = 0; deep.size() < 300; i++) {
        deep += L"\\a folder with a long name " + std::to_wstring(i);
        CreateDirectoryW((L"\\\\?\\" + deep).c_str(), nullptr);
    }
    for (size_t i = 0; i < std::min<size_t>(signed_files.size(), 1); i++) {
        const auto& [path, signer] = signed_files[i];
        const std::string list = "libusb-1.0.dll=" + ProgramDigest(Bytes(WholeFile(path)));
        CopyFileW(path.c_str(), (L"\\\\?\\" + deep + L"\\" + name).c_str(), FALSE);
        for (const Signer& own : { none, signer }) {
            why.clear();
            HMODULE module = LoadBeside(deep, name, own, list, why);
            Expect(module && GetModuleHandleW(name.c_str()) == module, "from a very long path");
            if (module)
                FreeLibrary(module);
        }
        DeleteFileW((L"\\\\?\\" + deep + L"\\" + name).c_str());
    }
    for (; deep.size() > temp.size(); deep.resize(deep.find_last_of(L'\\')))
        RemoveDirectoryW((L"\\\\?\\" + deep).c_str());
    std::printf("update: %d real signatures were checked, %d pairs by one signer, %d by two, %d loaded\n", int(signed_files.size()), alike, apart, loaded);
}

/// The build's own Lightswitch.exe and libusb-1.0.dll, which lie beside this program
void OwnFilesTests()
{
    const std::wstring here = OwnExe().substr(0, OwnExe().find_last_of(L'\\'));
    const std::string program = WholeFile(here + L"\\Lightswitch.exe"), library = WholeFile(here + L"\\libusb-1.0.dll");
    const std::string named = DigestIn(LibrariesOf(here + L"\\Lightswitch.exe"), "libusb-1.0.dll");
    Expect(!program.empty() && !library.empty() && named.size() == 64 && named == ProgramDigest(Bytes(library)), "the program names the library built with it");
    std::optional<Version> version = Version::Parse(ProductVersion(here + L"\\Lightswitch.exe"));
    Expect(bool(version), "and its version");
    if (!version)
        return;
    Release release;
    release.version = *version;
    auto update_with = [&](const std::vector<Entry>& entries) {
        const std::wstring dir = Folder(L"own files"), zip = temp + L"\\own.zip";
        Write(dir + L"\\Lightswitch.exe", "old");
        Write(dir + L"\\libusb-1.0.dll", "old library");
        Write(zip, Zip(entries));
        Held held;
        Expect(!Hold(zip, held), "a zip of the build");
        Swap swap(dir);
        const Problem p = ReplaceFiles(held, release, dir + L"\\Lightswitch.exe", swap, true, { Signer::State::Unsigned });
        const bool is_new = WholeFile(dir + L"\\Lightswitch.exe") == program && WholeFile(dir + L"\\libusb-1.0.dll") == library;
        const bool is_old = Read(dir + L"\\Lightswitch.exe") == "old" && Read(dir + L"\\libusb-1.0.dll") == "old library";
        Expect(p ? is_old : is_new, "all new, or all as it was", (long long)p.error);
        return p.error;
    };
    Expect(update_with({ { "libusb-1.0.dll", library }, { "Lightswitch.exe", program } }) == Error::None, "the build's own files");
    std::string older = library;
    older[older.size() / 2] = char(older[older.size() / 2] ^ 1);
    Expect(update_with({ { "libusb-1.0.dll", older }, { "Lightswitch.exe", program } }) == Error::OtherVersion, "with another libusb");
    Expect(update_with({ { "Lightswitch.exe", program } }) == Error::OtherVersion, "without it");
    Expect(update_with({ { "libusb-1.0.dll", library }, { "winusb.dll", library }, { "Lightswitch.exe", program } }) == Error::OtherVersion, "with a second library");
}

void HoldTests()
{
    std::atomic<bool> cancel { false };
    std::wstring base = Folder(L"base \x00E9"), folder;
    Problem p = MakeDownloadFolder(base, folder);
    Expect(!p && folder.size() > base.size() + 32, "a download folder", (long long)p.detail);
    std::wstring path = folder + L"\\a.bin";
    {
        Writer w(path);
        Expect(w.Add("abc", 3) && w.Finish(), "a download is written");
        Writer again(path);
        Expect(!again.Open(), "never over a file that is there");
    }
    Held held;
    Expect(!Hold(path, held) && held.path.size() > 4 && held.path[1] == L':', "held");
    Expect(Sha256(held, cancel) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of a file");
    Expect(Sha256("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256 of nothing");
    Expect(SizeOf(held) == 3 && ReadHeld(held).size() == 3, "its size");
    // Nobody can swap it now
    File writer(CreateFileW(held.path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    Expect(!writer, "a held file can't be written");
    Expect(!DeleteFileW(held.path.c_str()) && !MoveFileW(held.path.c_str(), (held.path + L"2").c_str()), "nor deleted or renamed");
    Expect(!MoveFileW(folder.c_str(), (folder + L"2").c_str()) && !MoveFileW(base.c_str(), (base + L"2").c_str()), "nor a folder above it");
    Expect(!RemoveDownloads(base) && There(path), "and it is not cleared away");
    Held second;
    Expect(!Hold(path, second), "it can be read meanwhile (as Windows does to start it)");
    second = {};
    held = {};
    CreateHardLinkW((folder + L"\\b.bin").c_str(), path.c_str(), nullptr);
    Expect(bool(Hold(path, held)), "a file with a second name is refused");
    Expect(RemoveDownloads(base) && !There(base + L"\\Update") && RemoveDownloads(base), "cleared away");

    // Two at once (one cancelled, but not ended yet): each clears away its own only
    std::wstring first, next;
    Expect(!MakeDownloadFolder(base, first) && !MakeDownloadFolder(base, next) && first != next, "two downloads");
    Write(first + L"\\a", "a");
    Write(next + L"\\a", "a");
    Expect(!RemoveDownload(first) && !There(first) && There(next + L"\\a"), "one cleared away, the other left");
    Expect(RemoveDownload(next) && !There(base + L"\\Update") && RemoveDownload(next) && RemoveDownload(L""), "then the other");

    // A held program can be started: what the update does with the installer
    std::wstring exe = folder.substr(0, folder.rfind(L'\\'));
    exe = Folder(L"start") + L"\\sleeper.exe";
    CopyFileW(OwnExe().c_str(), exe.c_str(), FALSE);
    Expect(!Hold(exe, held), "a program held", GetLastError());
    HANDLE sleepers_end = CreateEventW(nullptr, TRUE, FALSE, SleepersEnd(GetCurrentProcessId()).c_str());
    Problem started = StartNewCopy(held.path, SleepArguments(), 300);
    Expect(!started, "started while held", (long long)started.detail);
    SetEvent(sleepers_end);
    CloseHandle(sleepers_end);
    Expect(StartNewCopy(held.path, L"--lsw-update-test-sleep 0", 60000).error == Error::NotStarted, "one that ends at once counts as not started");
    Expect(ProductVersion(held.path).empty() && SignerOf(held).state == Signer::State::Unsigned, "no version, no signature");
    held = {};
    Expect(StartNewCopy(exe + L"x", L"", 10).error == Error::NotStarted, "a program that isn't there");
    Write(exe + L".txt", "no program");
    Expect(StartNewCopy(exe + L".txt", L"", 10).error == Error::NotStarted, "a file that is no program");

    PinTests();
    SignerTests(temp);
    OwnFilesTests();
}

void SwapTests()
{
    std::vector<Unpacked> files = { { "Lightswitch.exe", { 'n', 'e', 'w' } }, { "lsw.exe", { 'n', '2' } }, { "extra.txt", { 'n', '3' } } };
    std::wstring dir = Folder(L"portable");
    auto old = [&] {
        Write(dir + L"\\Lightswitch.exe", "old");
        Write(dir + L"\\lsw.exe", "o2");
        Write(dir + L"\\mine.txt", "mine");
        DeleteFileW((dir + L"\\extra.txt").c_str());
    };
    auto is_old = [&] {
        return Read(dir + L"\\Lightswitch.exe") == "old" && Read(dir + L"\\lsw.exe") == "o2" && !There(dir + L"\\extra.txt")
            && Read(dir + L"\\mine.txt") == "mine";
    };
    auto is_new = [&] {
        return Read(dir + L"\\Lightswitch.exe") == "new" && Read(dir + L"\\lsw.exe") == "n2" && Read(dir + L"\\extra.txt") == "n3"
            && Read(dir + L"\\mine.txt") == "mine";
    };
    std::wstring both = dir + L"\\" + swap_folder;
    old();
    Expect(!CanReplaceIn(dir) && !There(dir + L"\\Lightswitch-update-test"), "a folder that can be changed");
    {
        Swap swap(dir);
        Expect(!swap.Do(files, "Lightswitch.exe") && is_new() && Read(both + L"\\old\\Lightswitch.exe") == "old", "replaced, the old ones kept");
        Expect(swap.Undo() && is_old() && !There(both), "and taken back");
    }
    {
        Swap swap(dir);
        Expect(!swap.Do(files, "Lightswitch.exe") && Recover(dir) && is_new() && !There(both), "replaced for good at the next start");
    }
    old();
    {
        Swap swap(dir);
        Expect(swap.Do(files, "other.exe").error == Error::Archive && is_old(), "a zip without the program");
        Problem p = swap.Do(files, "Lightswitch.exe", [](const Held& file) {
            return Text(file) == "new" ? Problem { Error::OtherVersion } : Problem {};
        });
        Expect(p.error == Error::OtherVersion && is_old() && !There(both), "a program that doesn't pass");
        int asked = 0;
        p = swap.Do(files, "Lightswitch.exe", [&](const Held& file) {
            asked++;
            return Text(file) == "n2" ? Problem { Error::Signature } : Problem {};
        });
        Expect(p.error == Error::Signature && asked <= 2 && is_old() && !There(both), "nor may the program beside it", asked);
        CreateDirectoryW(both.c_str(), nullptr);
        Expect(LeftOver(dir) && Recover(dir) && !LeftOver(dir), "what is left over is seen");
    }
    // The swap folder is this account's, and what comes out of it has the folder's own rights
    {
        old();
        static std::vector<std::wstring> rights;
        rights.clear();
        auto rights_of = [](const std::wstring& path) {
            PSECURITY_DESCRIPTOR sd = nullptr;
            wchar_t* text = nullptr;
            std::wstring out = L"(none)";
            if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, nullptr, &sd) == ERROR_SUCCESS
                && ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr))
                out = text;
            LocalFree(text);
            LocalFree(sd);
            return out;
        };
        static std::wstring watched;
        watched = both;
        Swap swap(dir);
        Problem p = swap.Do(files, "Lightswitch.exe", [&](const Held& file) {
            for (const std::wstring& path : { watched, watched + L"\\new", watched + L"\\old", file.path })
                rights.push_back(rights_of(path));
            // While it is judged nobody can put another file there
            File writer(CreateFileW(file.path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
            Expect(!writer && !DeleteFileW(file.path.c_str()) && !MoveFileW(file.path.c_str(), (file.path + L"2").c_str()), "held while it is judged");
            return Problem {};
        });
        Expect(!p && rights.size() == 8, "replaced", rights.size());
        for (const std::wstring& r : rights) {
            Expect(std::count(r.begin(), r.end(), L'(') == 3 && r.find(L";;;SY)") != std::wstring::npos && r.find(L";;;BA)") != std::wstring::npos, "three may open it");
            Expect(r.find(L";;;WD)") == std::wstring::npos && r.find(L";;;AU)") == std::wstring::npos && r.find(L";;;BU)") == std::wstring::npos, "and nobody else");
        }
        Expect(rights[0].starts_with(L"D:P") && rights[1].starts_with(L"D:P") && rights[2].starts_with(L"D:P"), "whatever the folder above allows");
        Write(dir + L"\\a new file", "x");
        auto aces_of = [](const std::wstring& sddl) {
            const size_t open = sddl.find(L'(');
            return open == std::wstring::npos ? sddl : sddl.substr(open);
        };
        const std::wstring usual = aces_of(rights_of(dir + L"\\a new file"));
        for (const wchar_t* name : { L"\\Lightswitch.exe", L"\\lsw.exe", L"\\extra.txt" }) {
            const std::wstring got = rights_of(dir + name);
            Expect(!got.starts_with(L"D:P") && aces_of(got) == usual, "in its place a file has the rights of any other there");
            // From here until the new version has started
            File writer(CreateFileW((dir + name).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
            Expect(!writer && !DeleteFileW((dir + name).c_str()) && !MoveFileW((dir + name).c_str(), (dir + L"\\away").c_str()), "and stays what it is");
        }
        DeleteFileW((dir + L"\\a new file").c_str());
        Expect(swap.Undo() && is_old() && !There(both), "until it is taken back");
    }
    // Somebody puts another file in the place of one that has just got there: found, and all goes back
    for (const wchar_t* name : { L"lsw.exe", L"Lightswitch.exe", L"extra.txt" }) {
        old();
        static std::wstring wanted;
        static bool put;
        wanted = dir + L"\\" + name;
        put = false;
        swap_placed = [](const std::wstring& path) {
            if (path != wanted)
                return;
            DeleteFileW(path.c_str());
            Write(path, "evil");
            put = true;
        };
        Swap swap(dir);
        const Problem p = swap.Do(files, "Lightswitch.exe");
        swap_placed = nullptr;
        Expect(put && p.error == Error::Checksum && is_old() && !There(both), "another file in its place", (long long)p.error);
    }
    // Somebody who tries that all the time: the update goes through or it doesn't, but never with their file
    {
        std::atomic<bool> stop { false };
        std::atomic<int> tried { 0 }, went_in { 0 };
        std::thread somebody([&] {
            while (!stop) {
                for (const std::wstring& path : { dir + L"\\lsw.exe", dir + L"\\Lightswitch.exe", both + L"\\new\\lsw.exe", both + L"\\new\\Lightswitch.exe" }) {
                    tried++;
                    File f(CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, TRUNCATE_EXISTING, 0, nullptr));
                    DWORD written = 0;
                    if (f && WriteFile(f.Get(), "evil", 4, &written, nullptr))
                        went_in++;
                }
                if (tried % 3 == 0) // (with pauses, or no update would ever get through)
                    Sleep(DWORD(tried % 40));
            }
        });
        int through = 0;
        for (int round = 0; round < 40; round++) {
            Swap swap(dir);
            if (!swap.Do(files, "Lightswitch.exe")) {
                through++;
                Expect(is_new(), "through: exactly the new files", round);
                Sleep(2);
                Expect(is_new(), "and they stay so while it holds them", round);
                swap.Undo();
            }
        }
        stop = true;
        somebody.join();
        std::printf("update: %d attempts to change the files meanwhile, %d of them on files nobody held, %d of 40 updates went through\n", tried.load(), went_in.load(), through);
        RemoveDirectoryW(both.c_str());
        Recover(dir);
        DeleteFileW((dir + L"\\extra.txt").c_str());
        old();
    }
    // One of the files is held by another program, in each place of the order
    for (const wchar_t* name : { L"\\lsw.exe", L"\\Lightswitch.exe" }) {
        File busy(CreateFileW((dir + name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        Swap swap(dir);
        Problem p = swap.Do(files, "Lightswitch.exe");
        Expect(p.error == Error::InUse && is_old() && !There(both), "a file in use: all as it was", (long long)p.detail);
    }
    // Cut off after each move (a power cut): the next start takes it back, or finds it done
    for (int moves = 0; moves <= 5; moves++) {
        old();
        CreateDirectoryW(both.c_str(), nullptr);
        std::wstring fresh = both + L"\\new\\", kept = both + L"\\old\\";
        CreateDirectoryW(fresh.c_str(), nullptr);
        CreateDirectoryW(kept.c_str(), nullptr);
        Write(fresh + L"lsw.exe", "n2");
        Write(fresh + L"Lightswitch.exe", "new");
        const std::pair<std::wstring, std::wstring> steps[] = { { dir + L"\\lsw.exe", kept + L"lsw.exe" },
                                                                { fresh + L"lsw.exe", dir + L"\\lsw.exe" },
                                                                { dir + L"\\Lightswitch.exe", kept + L"Lightswitch.exe" },
                                                                { fresh + L"Lightswitch.exe", dir + L"\\Lightswitch.exe" } };
        for (int i = 0; i < std::min(moves, 4); i++)
            MoveFileW(steps[i].first.c_str(), steps[i].second.c_str());
        Expect(Recover(dir) && !There(both), "put right", moves);
        if (moves < 4)
            Expect(is_old(), "back to the old files", moves);
        else
            Expect(Read(dir + L"\\Lightswitch.exe") == "new" && Read(dir + L"\\lsw.exe") == "n2", "all new", moves);
    }
    // The PC goes off after any change at all, of the update, of taking it back, and of putting that
    // right: there is a whole program at its place every time, and the next start leaves one version
    struct Stop
    {
    };
    static int left;
    swap_step = [] {
        if (left-- == 0)
            throw Stop {};
    };
    for (bool undo : { false, true })
        for (int first = 0, cut = 1; cut; first++) {
            cut = 0;
            for (int second = 0, cut_again = 1; cut_again; second++) {
                cut_again = 0;
                old();
                auto whole = [&] {
                    const std::string program = Read(dir + L"\\Lightswitch.exe"), beside = Read(dir + L"\\lsw.exe");
                    return (program == "old" || program == "new") && (beside == "o2" || beside == "n2");
                };
                left = first;
                try {
                    Swap swap(dir);
                    swap.Do(files, "Lightswitch.exe");
                    if (undo)
                        swap.Undo();
                } catch (Stop) {
                    cut = 1;
                }
                Expect(whole(), "a program that starts, wherever the update stopped", first);
                left = second;
                try {
                    Recover(dir);
                } catch (Stop) {
                    cut_again = 1;
                }
                Expect(whole(), "... and wherever putting it right did", first * 100 + second);
                left = -1;
                Expect(Recover(dir) && !There(both), "put right in the end", first * 100 + second);
                const bool all_new = is_new();
                DeleteFileW((dir + L"\\extra.txt").c_str()); // (a file the old version hadn't may stay)
                Expect(is_old() || all_new, "one version, not two mixed", first * 100 + second);
            }
        }
    left = -1;
    swap_step = nullptr;

    // The program itself runs, as in earnest, and a second copy of it too
    old();
    std::wstring exe = dir + L"\\Lightswitch.exe";
    CopyFileW(OwnExe().c_str(), exe.c_str(), FALSE);
    HANDLE sleepers_end = CreateEventW(nullptr, TRUE, FALSE, SleepersEnd(GetCurrentProcessId()).c_str());
    PROCESS_INFORMATION running[2] = {};
    for (PROCESS_INFORMATION& pi : running) {
        STARTUPINFOW si = { sizeof(si) };
        std::wstring command = L"\"" + exe + L"\" " + SleepArguments();
        Expect(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi), "a copy runs");
    }
    {
        Swap swap(dir);
        Problem p = swap.Do(files, "Lightswitch.exe");
        Expect(!p && is_new(), "a running program is replaced", (long long)p.detail);
        Expect(swap.Undo() && Read(dir + L"\\lsw.exe") == "o2" && Read(exe).substr(0, 2) == "MZ", "and can come back");
        Expect(!swap.Do(files, "Lightswitch.exe") && !Recover(dir) && There(both + L"\\old\\Lightswitch.exe") && is_new(),
               "replaced again, its old file stays while it runs");
    }
    for (PROCESS_INFORMATION& pi : running) {
        TerminateProcess(pi.hProcess, 0); // (this test's own)
        WaitForSingleObject(pi.hProcess, 60000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    bool gone = false;
    for (const uint64_t end = ran_clock::Ms() + 10000; !gone && ran_clock::Ms() < end; Sleep(gone ? 0 : 100))
        gone = Recover(dir);
    CloseHandle(sleepers_end);
    Expect(gone && is_new() && !There(both), "cleared away once it has ended");
    // A link where the swap folder should be is not followed
    std::wstring target = Folder(L"target");
    Write(target + L"\\keep.txt", "keep");
    if (CreateSymbolicLinkW(both.c_str(), target.c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        Swap swap(dir);
        Expect(bool(swap.Do(files, "Lightswitch.exe")) && Read(target + L"\\keep.txt") == "keep", "a planted link");
        RemoveDirectoryW(both.c_str());
    }
    // A folder this account may not change: Windows' own
    wchar_t windows[MAX_PATH] = {};
    GetSystemDirectoryW(windows, MAX_PATH);
    Expect(CanReplaceIn(temp + L"\\none").error == Error::ReadOnly, "a folder that can't be changed");
}

//---------------------------------------------------------------------------------------------
// From the question to the files in place

void WholeTests(Server& server)
{
    std::atomic<bool> cancel { false };
    std::wstring base = Folder(L"whole"), dir = Folder(L"whole portable");
    Version own = *Version::Parse("0.12.0");
    const std::string at = "/OverbuiltWorks/lightswitch/releases/download/v0.12.1/";
    std::string zip = Zip({ { "Lightswitch.exe", "new" }, { "lsw.exe", "n2" } }), setup = "not really an installer";
    auto publish = [&](std::string sums, const std::string& zip_digest) {
        server.Serve(at + "Lightswitch-0.12.1-portable.zip", zip);
        server.Serve(at + "Lightswitch-0.12.1-Setup.exe", setup);
        server.Serve(at + "SHA256SUMS.txt", sums);
        server.Serve("/latest", Answer(server.Base(), "v0.12.1", setup.size(), Sha256(setup), zip.size(), zip_digest, sums.size(), Sha256(sums)));
    };
    const std::string sums = Sha256(zip) + "  Lightswitch-0.12.1-portable.zip\n" + Sha256(setup) + "  Lightswitch-0.12.1-Setup.exe\n";
    Source source { server.Base() + "/latest", TestRules() };
    Release release;
    Progress progress;
    Signer signer { Signer::State::Unsigned, {} }; // (of the copy that asks)
    auto download = [&](Copy copy) {
        Held held;
        Problem p = LookUp(source, cancel, release);
        if (!p)
            p = Download(source, release, own, copy, base, cancel, progress, held, signer);
        Expect(p ? !held.file && !There(base + L"\\Update") : bool(held.file), "a refused download leaves nothing", (long long)p.error);
        return p.error;
    };

    publish(sums, Sha256(zip));
    {
        Held held;
        Expect(!LookUp(source, cancel, release) && release.version.Text() == "0.12.1", "asked for the latest version");
        Problem p = Download(source, release, own, Copy::Portable, base, cancel, progress, held);
        Expect(!p && progress.done == zip.size() && progress.total == zip.size(), "downloaded and checked", (long long)p.error);
        Write(dir + L"\\Lightswitch.exe", "old");
        Swap swap(dir);
        Expect(ReplaceFiles(held, release, dir + L"\\Lightswitch.exe", swap).error == Error::OtherVersion && Read(dir + L"\\Lightswitch.exe") == "old",
               "a program without a version is refused");
        Expect(!ReplaceFiles(held, release, dir + L"\\Lightswitch.exe", swap, false) && Read(dir + L"\\Lightswitch.exe") == "new" && Read(dir + L"\\lsw.exe") == "n2",
               "and in place");
        Expect(Recover(dir), "with nothing left over");
        // Someone gave the program another name: the new one takes it, and none appears beside it
        std::wstring other = Folder(L"whole renamed");
        Write(other + L"\\Lights \x00E9.exe", "old");
        Swap renamed(other);
        Expect(!ReplaceFiles(held, release, other + L"\\Lights \x00E9.exe", renamed, false) && Read(other + L"\\Lights \x00E9.exe") == "new"
                   && Read(other + L"\\lsw.exe") == "n2" && !There(other + L"\\Lightswitch.exe"),
               "a renamed program keeps its name");
        Expect(Recover(other) && ReplaceFiles(held, release, other + L"\\LSW.exe", renamed, false).error == Error::Archive, "but not another file's");
        held = {};
        Expect(RemoveDownloads(base), "and no download");
    }
    // The installer has to say itself which version it is
    Expect(download(Copy::Installed) == Error::OtherVersion, "an installer of another version");
    // A signed copy, and one whose signature is broken, look at the signer before anything else
    for (Signer asks : { Somebody(), Signer { Signer::State::Broken } }) {
        signer = asks;
        Expect(download(Copy::Installed) == Error::Signature, "an installer without a signature, for a signed copy");
        signer = { Signer::State::Unsigned, {} };
        Held held;
        Expect(!Download(source, release, own, Copy::Portable, base, cancel, progress, held, asks), "a zip has none itself");
        Write(dir + L"\\Lightswitch.exe", "old");
        Swap swap(dir);
        Expect(ReplaceFiles(held, release, dir + L"\\Lightswitch.exe", swap, true, asks).error == Error::Signature && Read(dir + L"\\Lightswitch.exe") == "old",
               "but the programs in it need one");
        held = {};
        RemoveDownloads(base);
    }
    Expect(download(Copy::Scoop) == Error::NoFiles, "nothing for Scoop's copies");
    // Never back, and not to the same one
    for (const char* have : { "0.12.1", "0.12.1-4-gabcdef", "0.13.0" }) {
        Held held;
        Expect(Download(source, release, *Version::Parse(have), Copy::Portable, base, cancel, progress, held).error == Error::OtherVersion, "no way back");
    }
    // GitHub's digest and the release's list each have to agree
    publish(sums, kDigest);
    Expect(download(Copy::Portable) == Error::Checksum, "GitHub's digest is another");
    publish(kDigest + "  Lightswitch-0.12.1-portable.zip\n", Sha256(zip));
    Expect(download(Copy::Portable) == Error::Checksum, "the list's checksum is another");
    publish(Sha256(setup) + "  Lightswitch-0.12.1-Setup.exe\n", Sha256(zip));
    Expect(download(Copy::Portable) == Error::Checksum, "the list doesn't have the file");
    publish("<html>please sign in</html>\n", Sha256(zip));
    Expect(download(Copy::Portable) == Error::Malformed, "the list is no list");
    publish(sums, Sha256(zip));
    server.Serve(at + "SHA256SUMS.txt", std::string(sums.size(), 'a'));
    Expect(download(Copy::Portable) == Error::Checksum, "the list is not the one GitHub has");
    publish(sums, Sha256(zip));
    std::string swapped = zip;
    swapped[swapped.size() / 2] ^= 1;
    server.Serve(at + "Lightswitch-0.12.1-portable.zip", swapped);
    Expect(download(Copy::Portable) == Error::Checksum, "one bit is another");
    server.Serve(at + "Lightswitch-0.12.1-portable.zip", zip + "x");
    Expect(download(Copy::Portable) == Error::TooBig, "a longer file");
    server.On(at + "Lightswitch-0.12.1-portable.zip", [&](SOCKET s, const std::string&) {
        Server::Send(s, "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(zip.size()) + "\r\n\r\n" + zip.substr(0, 20));
    });
    Expect(download(Copy::Portable) == Error::Truncated, "a cut file");
    server.Say(at + "Lightswitch-0.12.1-portable.zip", "302 Found\r\nLocation: https://github.com.example/x.zip");
    Expect(download(Copy::Portable) == Error::Address, "a file kept elsewhere");
    server.Say(at + "Lightswitch-0.12.1-portable.zip", "302 Found\r\nLocation: " + server.Base() + "/kept/a?sig=%2B");
    server.Serve("/kept/a?sig=%2B", zip);
    Expect(download(Copy::Portable) == Error::None, "a file kept where it is allowed");
    RemoveDownloads(base);
    server.Serve("/latest", "{\"message\":\"Not Found\"}");
    Expect(download(Copy::Portable) == Error::Malformed, "an answer without a release");
}

/// A quit that Windows sends (not posts) has to end a window's loop also when nothing else goes on. The
/// window here only takes messages: it can't be seen.
void QuitTests()
{
    constexpr UINT quit = WM_APP + 1;
    WNDCLASSW wc {};
    wc.lpszClassName = L"LightswitchUpdateTest";
    wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        if (m == quit) {
            modal::RequestQuit();
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    };
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    Expect(window != nullptr, "a window for messages");
    if (!window)
        return;
    modal::SetQuitTarget(window, WM_NULL, 0);
    std::atomic<bool> ended { false };
    std::thread other([&] {
        Sleep(100);
        SendMessageW(window, quit, 0, 0);
        for (const uint64_t end = ran_clock::Ms() + 5000; ran_clock::Ms() < end && !ended;)
            Sleep(10);
        PostMessageW(window, WM_NULL, 0, 0); // (so that a failure ends too)
    });
    const uint64_t start = ran_clock::Ms();
    {
        modal::Scope scope;
        MSG msg;
        while (!modal::QuitRequested() && GetMessageW(&msg, nullptr, 0, 0) > 0)
            DispatchMessageW(&msg);
    }
    ended = true;
    Expect(ran_clock::Ms() - start < 2500, "a quit that is sent wakes the loop", (long long)(ran_clock::Ms() - start));
    other.join();
    modal::SetQuitTarget(nullptr, 0, 0);
    DestroyWindow(window);
}

void RemoveAll(const std::wstring& folder)
{
    WIN32_FIND_DATAW found {};
    HANDLE find = FindFirstFileW((folder + L"\\*").c_str(), &found);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L".."))
                continue;
            std::wstring path = folder + L"\\" + found.cFileName;
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                RemoveAll(path);
            else
                DeleteFileW(path.c_str());
        } while (FindNextFileW(find, &found));
        FindClose(find);
    }
    RemoveDirectoryW(folder.c_str());
}

} // namespace

int UpdateTests()
{
    VersionTests();
    AnswerTests();
    AddressTests();
    PlaceTests();
    ZipTests();
    wchar_t path[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, path);
    temp = std::wstring(path) + L"lsw-update-test-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(temp.c_str(), nullptr);
    {
        Server server;
        test_port = server.port;
        NetTests(server);
        WholeTests(server);
    }
    HoldTests();
    SwapTests();
    QuitTests();
    for (const uint64_t end = ran_clock::Ms() + 20000; There(temp) && ran_clock::Ms() < end; Sleep(50))
        RemoveAll(temp); // (Windows holds an ended program's file a moment)
    Expect(!There(temp), "the test's folder is gone");
    return failed;
}
