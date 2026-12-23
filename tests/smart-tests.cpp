// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Smart lights (Lightswitch/lighting/net): the readers of what comes from the network, and the
 * whole life of a light (found, paired, taken over, lit, gone, found again, given back)
 * against simulated ones. Those listen on 127.x only: nothing leaves the PC, and no port is
 * opened that anybody else could reach. */

#include "lighting/net/Drivers.hpp"
#include "lighting/net/Http.hpp"
#include "lighting/net/Json.hpp"
#include "lighting/net/PcGone.hpp"
#include "lighting/net/Protocols.hpp"
#include "lighting/net/SmartLights.hpp"
#include "lighting/net/SmartStore.hpp"
#include "Settings.hpp"
#include "lighting/net/Udp.hpp"
#include "ran-clock.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace net;

int failures = 0;

void Check(bool ok, const char* what, const std::string& detail = {})
{
    if (!ok) {
        failures++;
        std::printf("FAIL: smart lights: %s%s%s\n", what, detail.empty() ? "" : ": ", detail.c_str());
    }
}

bool Until(const std::function<bool()>& come, unsigned ms = 20000)
{
    for (uint64_t end = ran_clock::Ms() + ms; ran_clock::Ms() < end; Sleep(5))
        if (come())
            return true;
    return come();
}

/// The lights' threads end within `ms` (of the time this program was given)
bool Ends(const Manager& m, unsigned ms)
{
    return Until([&] { return m.Wait(0); }, ms);
}

constexpr uint32_t kHere = 0x7F000001, kElsewhere = 0x7F000002; // 127.0.0.1 and 127.0.0.2
constexpr unsigned kSecond = 40;                                // a second of the lights' waiting

//---------------------------------------------------------------------------------------------
// The readers

void JsonTests()
{
    for (const char* good : { "{}", "[]", " [1, -2.5e3, 0, 0.1] ", "{\"a\":{\"b\":[true,false,null]}}", "\"\\u00e9\\ud83d\\ude00\\n\"", "\"\xC3\xA9\"" })
        Check(json::Read(good).has_value(), "JSON read", good);
    for (const char* bad : { "", " ", "{", "[1,]", "{\"a\":1,}", "{a:1}", "{\"a\" 1}", "[1] 2", "01", "-", "1.", ".5", "+1", "1e", "0x10", "NaN",
                             "Infinity", "1e999", "'a'", "\"a", "\"\\x\"", "\"\\u12\"", "\"\\ud800\"", "\"\\udc00\"", "\"\\ud800\\u0041\"",
                             "\"\t\"", "\"\xC3\"", "\"\xC0\xAF\"", "\"\xED\xA0\x80\"", "\"\xF5\x80\x80\x80\"", "tru", "nul", "[1 2]", "// x\n1" })
        Check(!json::Read(bad).has_value(), "JSON refused", bad);
    Check(json::Read(std::string(json::kMaxDepth, '[') + std::string(json::kMaxDepth, ']')).has_value(), "JSON as deep as allowed");
    Check(!json::Read(std::string(json::kMaxDepth + 1, '[') + std::string(json::kMaxDepth + 1, ']')).has_value(), "JSON too deep");
    Check(!json::Read(std::string(5000000, '[')).has_value(), "JSON: five million brackets");
    std::string many = "[0";
    for (size_t i = 0; i < json::kMaxValues; i++)
        many += ",0";
    Check(!json::Read(many + "]").has_value(), "JSON with too many values");
    auto v = json::Read("{\"n\":3.0,\"f\":3.5,\"s\":\"x\",\"a\":[1],\"n\":4}");
    Check(v && (*v)["n"].Int(0, 10) == 3 && !(*v)["f"].Int(0, 10) && !(*v)["n"].Int(4, 10) && (*v)["s"].Text() == "x" && (*v)["n"].Text().empty()
              && (*v)["none"]["deeper"].At(7).IsNull() && (*v)["a"].Size() == 1 && (*v)["s"].Size() == 0,
          "JSON values asked for as what they aren't");
    Check(json::Quote("a\"b\\c\n\x01") == "\"a\\\"b\\\\c\\u000a\\u0001\"", "JSON quoting");
}

void AddressTests()
{
    for (const char* good : { "10.0.0.1", "192.168.1.20", "172.16.0.9", "172.31.255.254", "169.254.7.8" })
        Check(ReadAddress(good).has_value(), "address at home", good);
    for (const char* bad : { "8.8.8.8", "172.32.0.1", "172.15.0.1", "192.169.1.1", "127.0.0.1", "0.0.0.0", "255.255.255.255", "224.0.0.251",
                             "192.168.1.255", "192.168.1.0", "169.254.0.1", "192.168.1", "192.168.1.2.3", "192.168.1.256", "192.168.01.2",
                             "192.168.1.-2", " 192.168.1.2", "192.168.1.2 ", "192.168.1.2:80", "192.168.1.2/x", "3232235777", "0xC0.0xA8.1.2", "",
                             "192.168.1.1e1", "..." })
        Check(!ReadAddress(bad).has_value(), "address refused", bad);
    Check(ReadAddress("127.0.0.1", true) == kHere && AddressText(kHere) == "127.0.0.1", "addresses as numbers");
}

void TextTests()
{
    Check(CleanName("  Desk \x01\n lamp  ") == L"Desk lamp", "a name's control characters");
    Check(CleanName("a\xE2\x80\xAE" "b") == L"a b", "a name that turns the text around");
    Check(CleanName(std::string(500, 'x')).size() == 60, "a long name");
    Check(CleanName("\xFF\xFE").empty(), "a name that isn't UTF-8");
    Check(CleanId("AA:BB-c1.2") == "aa:bb-c1.2" && CleanId("ab").empty() && CleanId("a/b/c").empty() && CleanId("ab|cd").empty()
              && CleanId(std::string(65, 'a')).empty(),
          "ids");
    Check(Tag("net|wled|aabbccddeeff").size() == 4 && Tag("a") != Tag("b"), "tags");
    Check(Tag("net|wled|aabbccddeeff|light") == Tag("net|wled|aabbccddeeff"), "a light's zone tells nothing more about its address");
}

void ColorTests()
{
    Check(SplitColor(0) == Lamp { 0, 0xFFFFFF } && SplitColor(0xFF0000) == Lamp { 100, 0xFF0000 } && SplitColor(0x400000) == Lamp { 50, 0xFF0000 }
              && SplitColor(0x010000).level >= 1,
          "a color and its level");
    Gamut g;
    Xy red = ColorPoint(0xFF0000, g), white = ColorPoint(0xFFFFFF, g), green = ColorPoint(0x00FF00, g);
    Check(std::abs(red.x - 0.64) < 0.002 && std::abs(red.y - 0.33) < 0.002, "red in the CIE diagram");
    Check(std::abs(white.x - 0.3127) < 0.001 && std::abs(white.y - 0.329) < 0.001, "white in the CIE diagram");
    Check(std::abs(green.x - 0.3) < 0.01 && std::abs(green.y - 0.6) < 0.01, "green in the CIE diagram");
    Gamut small { { 0.4, 0.35 }, { 0.3, 0.4 }, { 0.3, 0.3 } };
    Xy in = ColorPoint(0x0000FF, small);
    Check(std::abs(in.x - 0.3) < 1e-6 && std::abs(in.y - 0.3) < 1e-6, "a color the lamp can't show goes to its nearest");
    std::vector<uint32_t> three { 1, 2, 3 };
    Check(Pick(three, 0, 9) == 1 && Pick(three, 8, 9) == 3 && Pick(three, 0, 1) == 2 && Pick({}, 0, 4) == 0 && Pick({ 7 }, 3, 4) == 7, "colors spread");
}

void ProtocolTests()
{
    // WLED
    auto frame = wled::Frame(std::vector<uint32_t>(600, 0x112233), 5);
    Check(frame.size() == 2 && frame[0].size() == 4 + 489 * 3 && frame[1].size() == 4 + 111 * 3 && frame[0][0] == 4 && frame[0][1] == 5
              && frame[0][2] == 0 && frame[0][3] == 0 && frame[1][2] == 1 && frame[1][3] == 0xE9 && frame[1][4] == 0x11 && frame[1][6] == 0x33,
          "DNRGB packets");
    auto info = wled::ReadInfo("{\"state\":{\"on\":false},\"info\":{\"ver\":\"0.15.0\",\"mac\":\"AABBCCDDEEFF\",\"name\":\"Shelf\",\"udpport\":21324,"
                               "\"live\":false,\"leds\":{\"count\":32,\"matrix\":{\"w\":8,\"h\":4}}}}");
    Check(info && info->id == "aabbccddeeff" && info->width == 8 && info->height == 4 && !info->on && info->name == L"Shelf", "WLED's info");
    if (info) {
        auto spread = wled::Spread({ 0, 1, 2, 3, 4, 5, 6, 7 }, *info);
        Check(spread.size() == 32 && spread[7] == 7 && spread[8] == 0 && spread[31] == 7, "a matrix shows the row in every line");
    }
    for (const char* bad : { "{}", "[]", "{\"mac\":\"aabbccddeeff\",\"ver\":\"1\",\"leds\":{\"count\":0}}", "{\"mac\":\"x\",\"ver\":\"1\",\"leds\":{\"count\":5}}",
                             "{\"mac\":\"aabbccddeeff\",\"ver\":\"1\",\"leds\":{\"count\":1e9}}", "<html>" })
        Check(!wled::ReadInfo(bad), "WLED's info refused", bad);
    Check(wled::ReadInfo("{\"mac\":\"aabbccddeeff\",\"ver\":\"1\",\"leds\":{\"count\":10,\"matrix\":{\"w\":60000,\"h\":60000}}}")->width == 0,
          "a matrix that doesn't add up is a strip");

    // Hue
    Check(hue::ReadPairing("[{\"error\":{\"type\":101,\"address\":\"\",\"description\":\"link button not pressed\"}}]")->press_button, "Hue: press the button");
    Check(hue::ReadPairing("[{\"success\":{\"username\":\"abcDEF-_0123456789\"}}]")->key == "abcDEF-_0123456789", "Hue: a key");
    for (const char* bad : { "[]", "{}", "[{\"success\":{\"username\":\"abc\\r\\nHost: x\"}}]", "[{\"error\":{\"type\":7}}]", "[{\"success\":{\"username\":\"\"}}]" })
        Check(!hue::ReadPairing(bad), "Hue: no key", bad);
    Check(hue::ReadBridge("{\"name\":\"Hue Bridge\",\"bridgeid\":\"001788FFFE123456\"}")->id == "001788fffe123456"
              && !hue::ReadBridge("{\"bridgeid\":\"../..\"}"),
          "Hue: which bridge");
    hue::Light lamp;
    lamp.color = true;
    hue::Shown off, dim = hue::ToShow({ 0x400000 }, lamp), full = hue::ToShow({ 0xFF0000 }, lamp);
    Check(hue::Change(dim, dim, lamp, 200).empty() && hue::Change(off, off, lamp, 200).empty(), "Hue: nothing changed, nothing sent");
    Check(hue::Change(dim, full, lamp, 200) == "{\"dimming\":{\"brightness\":100.00},\"dynamics\":{\"duration\":200}}", "Hue: only the level changed",
          hue::Change(dim, full, lamp, 200));
    Check(hue::Change(full, off, lamp, 200) == "{\"on\":{\"on\":false},\"dynamics\":{\"duration\":200}}", "Hue: off");
    std::string first = hue::Change(std::nullopt, full, lamp, 200);
    Check(first.find("\"on\":true") != std::string::npos && first.find("\"xy\"") != std::string::npos && json::Read(first).has_value(), "Hue: all of it first");
    lamp.points = 5;
    auto rainbow = hue::ToShow({ 0xFF0000, 0xFFFF00, 0x00FF00, 0x0000FF, 0 }, lamp);
    Check(rainbow.points.size() == 5 && hue::ToShow({ 0xFF0000 }, lamp).points.size() == 1
              && hue::Change(std::nullopt, rainbow, lamp, 200).find("\"gradient\":{\"points\":[") != std::string::npos,
          "Hue: a gradient's points");
    lamp.color = false;
    Check(hue::Change(std::nullopt, hue::ToShow({ 0xFF0000 }, lamp), lamp, 200).find("color") == std::string::npos, "Hue: a white lamp gets no color");
    Before was;
    was.on = false;
    was.xy = Xy { 0.4, 0.4 };
    lamp.color = true;
    auto back = hue::GiveBack(was, lamp);
    Check(back.size() == 2 && back[1] == "{\"on\":{\"on\":false}}" && json::Read(back[0]).has_value(), "Hue: one that was off gets its color back, then off");

    // Nanoleaf
    std::string layout = "{\"name\":\"Shapes\",\"serialNo\":\"S1234\",\"model\":\"NL42\",\"state\":{\"on\":{\"value\":true},\"brightness\":{\"value\":40},"
                         "\"colorMode\":\"effect\"},\"effects\":{\"select\":\"Northern Lights\",\"effectsList\":[\"Northern Lights\"]},\"panelLayout\":"
                         "{\"globalOrientation\":{\"value\":TURN},\"layout\":{\"positionData\":[{\"panelId\":300,\"x\":200,\"y\":0,\"shapeType\":7},"
                         "{\"panelId\":0,\"x\":0,\"y\":0,\"shapeType\":12},{\"panelId\":20,\"x\":0,\"y\":10,\"shapeType\":7},{\"panelId\":1,\"x\":100,\"y\":5,\"shapeType\":7}]}}}";
    auto turned = [&](const char* degrees) {
        std::string s = layout;
        s.replace(s.find("TURN"), 4, degrees);
        return nanoleaf::ReadInfo(s);
    };
    auto panels = turned("0");
    Check(panels && panels->panels == std::vector<uint16_t> { 20, 1, 300 } && panels->now.effect == "Northern Lights" && panels->now.level == 40, "Nanoleaf's panels, left to right");
    Check(turned("180")->panels == std::vector<uint16_t> { 300, 1, 20 }, "Nanoleaf's panels, hung upside down");
    Check(turned("1e308").has_value(), "Nanoleaf's panels, turned by an absurd number");
    {
        std::string far_off = layout;
        far_off.replace(far_off.find("TURN"), 4, "45");
        far_off.replace(far_off.find("\"x\":200,\"y\":0"), 13, "\"x\":1e308,\"y\":1e308");
        auto rest = nanoleaf::ReadInfo(far_off);
        Check(rest && rest->panels == std::vector<uint16_t> { 20, 1 }, "Nanoleaf: a panel at an impossible place is left out");
    }
    auto packet = nanoleaf::Frame({ 300, 1 }, { 0x112233, 0x445566 }, 1);
    Check(packet == std::vector<uint8_t> { 0, 2, 1, 44, 0x11, 0x22, 0x33, 0, 0, 1, 0, 1, 0x44, 0x55, 0x66, 0, 0, 1 }, "Nanoleaf's frame");
    Check(nanoleaf::ReadToken("{\"auth_token\":\"abcdefgh12345678\"}") == "abcdefgh12345678" && nanoleaf::ReadToken("{\"auth_token\":\"../../../new\"}").empty(), "Nanoleaf's token");

    // Govee
    auto found = govee::ReadFound("{\"msg\":{\"cmd\":\"scan\",\"data\":{\"ip\":\"8.8.8.8\",\"device\":\"1F:80:C5:32:32:36:72:4E\",\"sku\":\"H6159\"}}}");
    Check(found && found->id == "1f:80:c5:32:32:36:72:4e" && found->sku == "H6159", "Govee found");
    Check(!govee::ReadFound("{\"msg\":{\"cmd\":\"devStatus\",\"data\":{}}}") && !govee::ReadFound("{\"msg\":{\"cmd\":\"scan\",\"data\":{\"device\":\"abcd\",\"sku\":\"<b>\"}}}"), "Govee refused");
    auto status = govee::ReadStatus("{\"msg\":{\"cmd\":\"devStatus\",\"data\":{\"onOff\":1,\"brightness\":30,\"color\":{\"r\":1,\"g\":2,\"b\":3},\"colorTemInKelvin\":0}}}");
    Check(status && status->on && status->level == 30 && status->rgb == 0x010203u && !status->white, "Govee's state");
    for (const auto& m : { govee::ScanRequest(), govee::StatusRequest(), govee::Turn(true), govee::Brightness(500), govee::Color(0xFF8000) })
        Check(json::Read(m).has_value(), "Govee's messages are JSON", m);
}

void KeptTests()
{
    Kept k;
    k.before.on = false;
    k.before.level = 42.5;
    k.before.xy = Xy { 0.25, 0.5 };
    k.before.white = 366;
    k.before.points = { { 0.1, 0.2 }, { 0.3, 0.4 } };
    k.before.rgb = 0x123456;
    k.before.hue = 120;
    k.before.sat = 50;
    k.before.effect = "Fire \"place\"";
    k.dark = true;
    k.when = 1700000000;
    auto again = ReadKept(WriteKept(k));
    Check(again && again->before == k.before && again->dark && again->when == k.when, "a light's state written and read", WriteKept(k));
    Check(!ReadKept("") && !ReadKept("{\"on\":1}"), "a state that isn't one");
    Before now;
    now.level = 7;
    Kept lit;
    lit.before.level = 80;
    lit.when = 1000000;
    Check(ChooseBefore(now, std::nullopt, 0) == now, "nothing kept: as it is now");
    Check(ChooseBefore(now, lit, lit.when + 3600) == lit.before, "after a crash: as it was before that");
    Check(ChooseBefore(now, lit, lit.when + 90000) == now && ChooseBefore(now, lit, lit.when - 5) == now, "after more than a day, or with the clock turned back: as it is now");
    Kept dark = lit;
    dark.dark = true;
    Check(ChooseBefore(now, dark, lit.when + 3600) == now, "left dark, and on by now: somebody switched it on");
    now.on = false;
    Check(ChooseBefore(now, dark, lit.when + 900000) == dark.before && ChooseBefore(now, lit, lit.when + 5) == now, "left dark and still dark; left lit and off by now");

    Stored l;
    l.kind = Kind::Hue;
    l.bridge = "001788fffe123456";
    l.id = "0f0e0d0c-1111-2222-3333-444455556666";
    l.name = L"Caf\u00e9 \"1\"";
    l.ip = *ReadAddress("192.168.1.7");
    l.leds = 7;
    l.dark_with_pc = true;
    Check(ReadStored(l.Key(), WriteStored(l)) == l, "a light written and read", WriteStored(l));
    std::string text = WriteStored(l);
    text.replace(text.find("192.168.1.7"), 11, "93.184.216.34");
    Check(!ReadStored(l.Key(), text), "a stored light with a public address");
    for (const char* key : { "", "net|", "net|hue|abcd", "net|lifx|abcd1234", "net|wled|../x", "orgb|x", "net|wled|" })
        Check(!ReadStored(key, WriteStored(l)), "a stored light with another key", key);
}

//---------------------------------------------------------------------------------------------
// Simulated lights

struct Asked
{
    std::string method, path, body, headers;
};
struct Reply
{
    int status = 200;
    std::string body = "{}";
    enum class How
    {
        Normal,
        Hang,   ///< takes the question and says nothing
        Drip,   ///< a byte now and then
        Cut,    ///< hangs up half-way
        Rubbish,///< not even HTTP
    } how = How::Normal;
    std::string extra; ///< a header line
};

class Server
{
public:
    std::function<Reply(const Asked&)> answer;
    std::atomic<int> connections { 0 };

    explicit Server(uint32_t ip = kHere, uint16_t port = 0) { Start(ip, port); }
    ~Server() { Stop(); }
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    void Start(uint32_t ip, uint16_t want)
    {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a {};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(ip);
        a.sin_port = htons(want);
        bind(listener, reinterpret_cast<sockaddr*>(&a), sizeof(a));
        listen(listener, 16);
        int size = sizeof(a);
        getsockname(listener, reinterpret_cast<sockaddr*>(&a), &size);
        port = ntohs(a.sin_port);
        quit = false;
        thread = std::thread([this] { Accept(); });
    }
    void Stop()
    {
        if (!thread.joinable())
            return;
        quit = true;
        closesocket(listener);
        thread.join();
        for (auto& t : talks)
            t.join();
        talks.clear();
    }
    uint16_t port = 0;

private:
    void Accept()
    {
        for (;;) {
            SOCKET s = accept(listener, nullptr, nullptr);
            if (s == INVALID_SOCKET)
                return;
            connections++;
            talks.emplace_back([this, s] { Talk(s); });
        }
    }
    /// Waits for data; false when it is time to go
    bool More(SOCKET s, std::string& in)
    {
        while (!quit) {
            fd_set set;
            FD_ZERO(&set);
            FD_SET(s, &set);
            timeval t { 0, 10000 };
            if (select(0, &set, nullptr, nullptr, &t) > 0) {
                char buffer[4096];
                int n = recv(s, buffer, sizeof(buffer), 0);
                if (n <= 0)
                    return false;
                in.append(buffer, size_t(n));
                return true;
            }
        }
        return false;
    }
    void Talk(SOCKET s)
    {
        std::string in;
        for (;;) {
            size_t end;
            while ((end = in.find("\r\n\r\n")) == std::string::npos)
                if (!More(s, in)) {
                    closesocket(s);
                    return;
                }
            Asked q;
            q.headers = in.substr(0, end + 2);
            q.method = q.headers.substr(0, q.headers.find(' '));
            size_t from = q.method.size() + 1;
            q.path = q.headers.substr(from, q.headers.find(' ', from) - from);
            size_t length = 0;
            if (size_t at = q.headers.find("Content-Length: "); at != std::string::npos)
                length = size_t(atoi(q.headers.c_str() + at + 16));
            while (in.size() < end + 4 + length)
                if (!More(s, in)) {
                    closesocket(s);
                    return;
                }
            q.body = in.substr(end + 4, length);
            in.erase(0, end + 4 + length);
            Reply r = answer ? answer(q) : Reply {};
            std::string out = "HTTP/1.1 " + std::to_string(r.status) + " X\r\nContent-Type: application/json\r\n" + r.extra + "Content-Length: "
                + std::to_string(r.body.size()) + "\r\n\r\n" + r.body;
            if (r.how == Reply::How::Rubbish)
                out = "\x01\x02\xFFgarbage\r\n\r\n\r\n";
            if (r.how == Reply::How::Cut)
                out.resize(out.size() / 2);
            for (size_t i = 0; r.how == Reply::How::Drip && !quit && i < out.size(); i++) {
                if (send(s, &out[i], 1, 0) != 1)
                    break;
                Sleep(20);
            }
            while (r.how == Reply::How::Hang && !quit)
                Sleep(5);
            if (r.how == Reply::How::Normal || r.how == Reply::How::Cut || r.how == Reply::How::Rubbish)
                send(s, out.data(), int(out.size()), 0);
            if (r.how != Reply::How::Normal) {
                closesocket(s);
                return;
            }
        }
    }
    SOCKET listener = INVALID_SOCKET;
    std::atomic<bool> quit { false };
    std::thread thread;
    std::vector<std::thread> talks;
};

/// Takes datagrams on 127.x and hands them to `got`
class Ear
{
public:
    std::function<void(const std::string&)> got;
    uint16_t port = 0;
    explicit Ear(uint32_t ip = kHere, uint16_t want = 0)
    {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in a {};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(ip);
        a.sin_port = htons(want);
        bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a));
        int size = sizeof(a);
        getsockname(s, reinterpret_cast<sockaddr*>(&a), &size);
        port = ntohs(a.sin_port);
        DWORD wait = 20;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof(wait));
        thread = std::thread([this] {
            std::string buffer(65536, 0);
            while (!quit) {
                int n = recv(s, buffer.data(), int(buffer.size()), 0);
                if (n >= 0 && got)
                    got(buffer.substr(0, size_t(n)));
            }
        });
    }
    ~Ear()
    {
        quit = true;
        thread.join();
        closesocket(s);
    }
    Ear(const Ear&) = delete;
    Ear& operator=(const Ear&) = delete;
    void Say(uint16_t to, const std::string& text)
    {
        sockaddr_in a {};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(kHere);
        a.sin_port = htons(to);
        sendto(s, text.data(), int(text.size()), 0, reinterpret_cast<sockaddr*>(&a), sizeof(a));
    }

private:
    SOCKET s = INVALID_SOCKET;
    std::atomic<bool> quit { false };
    std::thread thread;
};

/* A port nobody listens on. Not one that Windows hands out (from 49152 up): between being looked for
 * and being used it could be given to any program that opens a connection, and on a busy PC it was.
 * Each copy of this program begins at another place, and takes each port once. */
uint16_t FreePort()
{
    static std::atomic<unsigned> next { GetCurrentProcessId() / 4 * 97 };
    for (int tries = 0; tries < 2000; tries++) {
        const auto port = uint16_t(20000 + next++ % 20000);
        bool free = true;
        for (int type : { SOCK_DGRAM, SOCK_STREAM }) {
            SOCKET s = socket(AF_INET, type, 0);
            sockaddr_in a {};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(kHere);
            a.sin_port = htons(port);
            free &= bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0;
            closesocket(s);
        }
        if (free)
            return port;
    }
    Check(false, "a free port");
    return 0;
}

struct WledSim
{
    std::mutex mutex;
    std::string mac = "a0b1c2d3e4f5";
    bool on = true, listens = true, live = false, released = false;
    int frames = 0, posts = 0;
    std::string last_frame;
    Reply::How how = Reply::How::Normal;
    std::atomic<int> asked { 0 }, slow { 0 }; ///< slow: ms before each answer
    std::unique_ptr<Ear> ear;
    std::unique_ptr<Server> http;

    explicit WledSim(uint32_t ip = kHere, uint16_t http_port = 0, uint16_t udp_port = 0)
        : ear(std::make_unique<Ear>(ip, udp_port)), http(std::make_unique<Server>(ip, http_port))
    {
        ear->got = [this](const std::string& d) {
            std::lock_guard lock(mutex);
            if (d.size() == 2 && d[0] == 2 && d[1] == 0) {
                released = true;
                live = false;
            } else if (d.size() > 4 && d[0] == 4 && listens) {
                live = true;
                released = false;
                frames++;
                last_frame = d;
            }
        };
        http->answer = [this](const Asked& q) {
            asked++;
            Sleep(DWORD(slow));
            std::lock_guard lock(mutex);
            Reply r;
            r.how = how;
            if (q.method == "POST" && q.path == "/json/state") {
                posts++;
                on = q.body.find("true") != std::string::npos;
                r.body = "{\"success\":true}";
            } else {
                r.body = std::string("{\"state\":{\"on\":") + (on ? "true" : "false") + "},\"info\":{\"ver\":\"0.15.0\",\"mac\":\"" + mac
                    + "\",\"name\":\"Anna's shelf\",\"udpport\":" + std::to_string(ear->port) + ",\"live\":" + (live ? "true" : "false")
                    + ",\"leds\":{\"count\":30}}}";
            }
            return r;
        };
    }
    template <class T> T Get(T WledSim::* what)
    {
        std::lock_guard lock(mutex);
        return this->*what;
    }
    template <class T> void Set(T WledSim::* what, T value)
    {
        std::lock_guard lock(mutex);
        this->*what = value;
    }
};

struct MemoryStore final : Store
{
    std::mutex mutex;
    std::map<std::string, std::string> lights, kept;
    std::map<std::string, Secret> secrets;
    std::vector<Stored> Load() override
    {
        std::lock_guard lock(mutex);
        std::vector<Stored> out;
        for (const auto& [k, t] : lights)
            if (auto l = ReadStored(k, t, true))
                out.push_back(*l);
        return out;
    }
    void Save(const Stored& l) override
    {
        std::lock_guard lock(mutex);
        lights[l.Key()] = WriteStored(l);
    }
    void Remove(const std::string& key) override
    {
        std::lock_guard lock(mutex);
        lights.erase(key);
    }
    std::optional<Secret> LoadSecret(const std::string& owner) override
    {
        std::lock_guard lock(mutex);
        auto it = secrets.find(owner);
        return it == secrets.end() ? std::nullopt : std::optional<Secret>(it->second);
    }
    bool SaveSecret(const std::string& owner, const Secret& s) override
    {
        std::lock_guard lock(mutex);
        secrets[owner] = s;
        return true;
    }
    void RemoveSecret(const std::string& owner) override
    {
        std::lock_guard lock(mutex);
        secrets.erase(owner);
    }
    std::optional<Kept> LoadKept(const std::string& key) override
    {
        std::lock_guard lock(mutex);
        auto it = kept.find(key);
        return it == kept.end() ? std::nullopt : ReadKept(it->second);
    }
    void SaveKept(const std::string& key, const Kept& k) override
    {
        std::lock_guard lock(mutex);
        kept[key] = WriteKept(k);
    }
    void RemoveKept(const std::string& key) override
    {
        std::lock_guard lock(mutex);
        kept.erase(key);
    }
    std::string Text(const std::string& key)
    {
        std::lock_guard lock(mutex);
        return kept[key];
    }
    size_t KeptCount()
    {
        std::lock_guard lock(mutex);
        return kept.size();
    }
};

struct ListFinder final : Finder
{
    std::mutex mutex;
    std::vector<Found> there;
    std::atomic<int> searches { 0 };
    void Find(unsigned kinds, unsigned ms, HANDLE stop, const std::function<bool(const Found&)>& found) override
    {
        searches++;
        std::vector<Found> now;
        {
            std::lock_guard lock(mutex);
            now = there;
        }
        for (const auto& f : now)
            if (kinds & 1u << int(f.kind) && !found(f))
                return;
        WaitForSingleObject(stop, std::min(ms, 100u));
    }
};

/// Everything the lights' log said in all the tests, looked through at the end
std::mutex log_mutex;
std::string whole_log;

Options Test(std::shared_ptr<Finder> finder = nullptr)
{
    Options o;
    o.loopback = o.govee.loopback = true;
    o.hue_tls = false;
    o.second = kSecond;
    o.answer_ms = 600;
    o.keep_again = 0;
    o.finder = std::move(finder);
    // (ports nobody listens on, until a test puts its light there)
    static const uint16_t nobody = FreePort();
    o.wled_port = o.hue_port = o.nanoleaf_port = o.nanoleaf_udp = o.govee.scan = o.govee.control = nobody;
    o.govee.answer = FreePort();
    o.log = [](const std::string& line) {
        std::lock_guard lock(log_mutex);
        whole_log += line + "\n";
    };
    return o;
}

Condition Of(const Manager& m, const std::string& key)
{
    for (const auto& v : m.Lights())
        if (v.light.Key() == key)
            return v.condition;
    return Condition::Idle;
}

bool Done(const Manager& m, Progress::State state) { return m.GetProgress().state == state; }

/// Until it is paired. The minute there is for it is two seconds here: over on a busy PC, it is begun again
bool Paired(Manager& m, const std::string& owner)
{
    return Until([&] {
        if (Done(m, Progress::State::PairingTimedOut) || Done(m, Progress::State::PairingFailed))
            m.Pair(owner);
        return Done(m, Progress::State::Paired);
    });
}

//---------------------------------------------------------------------------------------------

void HttpTests()
{
    Server server;
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Http http(stop);
    Request q;
    q.ip = kHere;
    q.port = server.port;
    // (WinHTTP needs a moment to get going)
    q.timeout_ms = 20000;
    Check(http.Send(q).Ok(), "HTTP: a first question");
    auto with = [&](Reply reply) {
        // An answer that comes is waited for, however busy the PC is; one that doesn't is given up soon
        const bool comes = reply.how != Reply::How::Hang && reply.how != Reply::How::Drip;
        q.timeout_ms = comes ? 20000 : 400;
        server.answer = [reply](const Asked&) { return reply; };
        const uint64_t from = ran_clock::Ms();
        Response r = http.Send(q);
        Check(ran_clock::Ms() - from < 900, "a request ends in time");
        return r;
    };
    using P = Response::Problem;
    Check(with({ 200, "{\"a\":1}" }).body == "{\"a\":1}", "HTTP: an answer");
    Check(with({ 200, "" }).Ok(), "HTTP: an empty answer");
    Check(with({ 404, "x" }).status == 404, "HTTP: a refusal");
    Check(with({ 200, std::string(q.most + 1, 'x') }).problem == P::TooLarge, "HTTP: too much of an answer");
    Check(with({ 200, std::string(q.most, 'x') }).body.size() == q.most, "HTTP: just not too much");
    Check(with({ 200, "x", Reply::How::Hang }).problem == P::NoAnswer, "HTTP: silence");
    Check(with({ 200, std::string(200, 'x'), Reply::How::Drip }).problem == P::NoAnswer, "HTTP: an answer that takes forever");
    Check(with({ 200, std::string(200, 'x'), Reply::How::Cut }).problem == P::NoAnswer, "HTTP: an answer cut off");
    Check(!with({ 200, "x", Reply::How::Rubbish }).Ok(), "HTTP: not HTTP");
    Server other;
    Reply away { 302, "" };
    away.extra = "Location: http://127.0.0.1:" + std::to_string(other.port) + "/\r\n";
    Check(with(away).status == 302 && other.connections == 0, "HTTP: sent elsewhere, not followed");
    q.port = FreePort();
    q.timeout_ms = 3000;
    Check(http.Send(q).problem == P::NoAnswer, "HTTP: nobody there");
    q.port = server.port;
    server.answer = [](const Asked&) { return Reply { 200, "", Reply::How::Hang }; };
    std::thread later([&] {
        Sleep(60);
        SetEvent(stop);
    });
    q.timeout_ms = 20000;
    const uint64_t from = ran_clock::Ms();
    Check(http.Send(q).problem == P::Stopped && ran_clock::Ms() - from < 1000, "HTTP: called off");
    later.join();
    CloseHandle(stop);
}

void WledTests()
{
    WledSim wled;
    auto finder = std::make_shared<ListFinder>();
    finder->there = { { Kind::Wled, wled.mac, L"", kHere, {} } };
    auto store = std::make_shared<MemoryStore>();
    Options o = Test(finder);
    o.wled_port = wled.http->port;
    {
        // Until the user asks for it, nothing at all happens
        auto idle = Manager::Make(store, o);
        Sleep(50);
        Check(wled.http->connections == 0 && finder->searches == 0, "WLED: nothing happens before a search");
        idle->Stop();
    }
    auto m = Manager::Make(store, o);
    m->Search();
    Check(Until([&] { return Done(*m, Progress::State::Searched); }) && m->Candidates().size() == 1, "WLED: found");
    std::string key = "net|wled|" + wled.mac;
    Check(m->Lights().empty() && store->lights.empty(), "WLED: found isn't added");
    m->Add(key);
    Check(m->Lights().size() == 1 && m->Lights()[0].light.leds == 30 && m->Lights()[0].light.name == L"Anna's shelf" && store->lights.size() == 1,
          "WLED: added");
    Sleep(50);
    Check(wled.Get(&WledSim::frames) == 0 && wled.Get(&WledSim::posts) == 0, "WLED: added, and not touched");

    m->SetColors(key, { 0xFF0000, 0x0000FF });
    Check(Until([&] { return Of(*m, key) == Condition::Lit; }), "WLED: lit");
    Check(Until([&] { return wled.Get(&WledSim::frames) > 0; }) && wled.Get(&WledSim::last_frame).size() == 4 + 90, "WLED: a frame for its 30 LEDs");
    std::string frame = wled.Get(&WledSim::last_frame);
    Check(frame.size() == 94 && uint8_t(frame[4]) == 0xFF && uint8_t(frame[93]) == 0xFF && frame[1] == 5, "WLED: from the first color to the last, for 5 s");
    Check(store->KeptCount() == 1, "WLED: how it was is kept");
    // The same colors again: only sent anew now and then, so that WLED doesn't go back to its own
    int before = wled.Get(&WledSim::frames);
    Check(Until([&] { return wled.Get(&WledSim::frames) > before + 1; }), "WLED: refreshed");
    // Many changes: no more than 30 a second or so
    before = wled.Get(&WledSim::frames);
    uint64_t from = GetTickCount64();
    uint32_t i = 0;
    while (GetTickCount64() - from < 700 || (wled.Get(&WledSim::frames) - before < 3 && GetTickCount64() - from < 60000)) {
        m->SetColors(key, { ++i });
        Sleep(1);
    }
    uint64_t took = GetTickCount64() - from;
    int sent = wled.Get(&WledSim::frames) - before;
    Check(sent >= 3 && sent <= int(took / 30) + 3, "WLED: paced", std::to_string(sent) + " in " + std::to_string(took) + " ms");
    Check(Until([&] { return uint8_t(wled.Get(&WledSim::last_frame)[6]) == uint8_t(i); }), "WLED: the last change arrives");

    m->HandBack(key);
    Check(Until([&] { return wled.Get(&WledSim::released) && Of(*m, key) == Condition::Idle; }) && wled.Get(&WledSim::posts) == 0, "WLED: given back, its state never touched");
    Check(Until([&] { return store->KeptCount() == 0; }), "WLED: nothing kept any more");
    before = wled.Get(&WledSim::frames);
    m->Dark(key);
    Sleep(80);
    Check(wled.Get(&WledSim::frames) == before && wled.Get(&WledSim::on), "WLED: one that isn't lit isn't switched off");

    // Dark with the PC, back, and off for good at the end of the session
    m->SetColors(key, { 0x00FF00 });
    Check(Until([&] { return Of(*m, key) == Condition::Lit; }), "WLED: lit again");
    m->Dark(key);
    Check(Until([&] { return !wled.Get(&WledSim::on) && Of(*m, key) == Condition::Dark && m->Settled(); }), "WLED: dark");
    m->SetColors(key, { 0x00FF00 });
    Check(Until([&] { return wled.Get(&WledSim::live) && Of(*m, key) == Condition::Lit; }), "WLED: lit out of the dark");
    m->HandBack(key);
    Check(Until([&] { return wled.Get(&WledSim::on) && wled.Get(&WledSim::released); }), "WLED: on again, as it was");
    m->SetDarkWithPc(key, true);
    m->SetColors(key, { 0x00FF00 });
    Check(Until([&] { return Of(*m, key) == Condition::Lit; }), "WLED: lit a third time");
    m->SessionEnding();
    m->Stop();
    Check(Ends(*m, 2000) && !wled.Get(&WledSim::on) && store->KeptCount() == 1, "WLED: dark when the session ends");
    // The next morning
    auto next = Manager::Make(store, o);
    Check(next->Lights().size() == 1 && next->Lights()[0].light.dark_with_pc, "WLED: still there after a start");
    next->SetColors(key, { 0x00FF00 });
    Check(Until([&] { return Of(*next, key) == Condition::Lit; }), "WLED: lit the next morning");
    next->Stop();
    Check(Ends(*next, 2000) && wled.Get(&WledSim::on) && wled.Get(&WledSim::released), "WLED: quitting gives it back as it was the evening before");
}

void WledTroubleTests()
{
    auto wled = std::make_unique<WledSim>();
    uint16_t http_port = wled->http->port;
    auto finder = std::make_shared<ListFinder>();
    auto store = std::make_shared<MemoryStore>();
    Options o = Test(finder);
    o.wled_port = http_port;
    std::string key = "net|wled|" + wled->mac;
    {
        // (asked once only: a busy PC gets the time it needs)
        Options patient = o;
        patient.answer_ms = 20000;
        auto adding = Manager::Make(store, patient);
        adding->AddByAddress(kHere);
        Check(Until([&] { return Done(*adding, Progress::State::Searched); }) && adding->Candidates().size() == 1, "by address: WLED");
        Check(adding->GetProgress().about == key, "by address: which it is");
        adding->Add(key);
        adding->Stop();
    }
    auto m = Manager::Make(store, o);

    // "Receive UDP realtime" off
    wled->Set(&WledSim::listens, false);
    m->SetColors(key, { 1 });
    Check(Until([&] { return Of(*m, key) == Condition::NotListening; }), "WLED: doesn't take colors");
    wled->Set(&WledSim::listens, true);
    Check(Until([&] { return Of(*m, key) == Condition::Lit; }), "WLED: takes them after all");

    // Unplugged: noticed, tried again, and found at its new address
    wled.reset();
    Check(Until([&] { return Of(*m, key) == Condition::NotReachable; }), "WLED: unplugged");
    WledSim moved(kElsewhere, http_port);
    {
        std::lock_guard lock(finder->mutex);
        // (another WLED announces itself as well)
        finder->there = { { Kind::Wled, "ffffffffffff", L"", kHere, {} }, { Kind::Wled, moved.mac, L"", kElsewhere, {} } };
    }
    m->SetColors(key, { 2 });
    Check(Until([&] { return moved.Get(&WledSim::frames) > 0 && Of(*m, key) == Condition::Lit; }), "WLED: found at another address");
    Check(store->lights[key].find("127.0.0.2") != std::string::npos, "WLED: the new address is stored");

    // Another device at its address is left alone
    m->HandBack(key);
    Check(Until([&] { return Of(*m, key) == Condition::Idle && moved.Get(&WledSim::released); }) && Ends(*m, 2000), "WLED: given back at its new place");
    {
        std::lock_guard lock(finder->mutex);
        finder->there.clear();
    }
    moved.Set(&WledSim::mac, std::string("0011223344aa"));
    int before = moved.Get(&WledSim::frames);
    m->SetColors(key, { 3 });
    Check(Until([&] { return Of(*m, key) == Condition::NotReachable; }), "WLED: another one has its address");
    Check(moved.Get(&WledSim::frames) == before, "WLED: a stranger gets nothing");

    // Rubbish, silence: no harm, and quitting is quick
    moved.Set(&WledSim::how, Reply::How::Rubbish);
    m->Retry();
    Sleep(100);
    moved.Set(&WledSim::how, Reply::How::Hang);
    m->Retry();
    Sleep(100);
    const uint64_t from = ran_clock::Ms();
    m->Stop();
    Check(Ends(*m, 1500), "quitting while a light keeps silent", std::to_string(ran_clock::Ms() - from));
    m->SetColors(key, { 4 }); // (after the end: nothing)
    m->Search();
    Check(m->Wait(0), "nothing starts after the end");
}

struct HueSim
{
    std::mutex mutex;
    std::string id = "001788fffe0a0b0c", key = "Test-Key_0123456789";
    std::atomic<bool> pressed { false }, busy { false };
    std::map<std::string, std::string> states; ///< lamp -> the last state's JSON inside "data"
    std::vector<std::pair<uint64_t, std::string>> puts;
    std::set<std::string> gone;
    std::atomic<int> refused { 0 };
    std::atomic<bool> strict { false }; ///< refuses a command that comes too soon after the last (429)
    uint64_t last_put = 0;
    Server http;
    static std::string Lamp(const std::string& lamp, const std::string& name, const std::string& rest)
    {
        return "{\"id\":\"" + lamp + "\",\"type\":\"light\",\"metadata\":{\"name\":\"" + name + "\"},\"on\":{\"on\":true},\"dimming\":{\"brightness\":55.5}" + rest + "}";
    }
    HueSim()
    {
        states["aaaaaaaa-0000-0000-0000-000000000001"] = Lamp("aaaaaaaa-0000-0000-0000-000000000001", "Kid's room", ",\"color_temperature\":{\"mirek\":366,\"mirek_valid\":true},\"color\":{\"xy\":{\"x\":0.45,\"y\":0.41}}");
        states["aaaaaaaa-0000-0000-0000-000000000002"] = Lamp("aaaaaaaa-0000-0000-0000-000000000002", "Strip", ",\"color\":{\"xy\":{\"x\":0.2,\"y\":0.2}},\"gradient\":{\"points_capable\":5,\"points\":[]}");
        states["aaaaaaaa-0000-0000-0000-000000000003"] = Lamp("aaaaaaaa-0000-0000-0000-000000000003", "Hall", "");
        http.answer = [this](const Asked& q) {
            std::lock_guard lock(mutex);
            Reply r;
            if (q.path == "/api/0/config")
                r.body = "{\"name\":\"Hue Bridge\",\"bridgeid\":\"001788FFFE0A0B0C\"}";
            else if (q.path == "/api" && q.method == "POST")
                r.body = pressed ? "[{\"success\":{\"username\":\"" + key + "\"}}]" : "[{\"error\":{\"type\":101,\"description\":\"link button not pressed\"}}]";
            else if (q.headers.find("hue-application-key: " + key + "\r\n") == std::string::npos) {
                refused++;
                r = { 403, "{\"errors\":[]}" };
            } else if (busy) {
                r = { 503, "" };
            } else {
                std::string base = "/clip/v2/resource/light", lamp = q.path.size() > base.size() ? q.path.substr(base.size() + 1) : "";
                if (!lamp.empty() && (!states.count(lamp) || gone.count(lamp)))
                    return Reply { 404, "{\"errors\":[{\"description\":\"Not Found\"}],\"data\":[]}" };
                if (q.method == "PUT") {
                    uint64_t since = GetTickCount64() - std::exchange(last_put, GetTickCount64());
                    if (strict && since < 30)
                        return Reply { 429, "" };
                    puts.emplace_back(GetTickCount64(), lamp + " " + q.body);
                    r.body = "{\"data\":[],\"errors\":[]}";
                } else {
                    for (const auto& [l, s] : states)
                        if ((lamp.empty() || l == lamp) && !gone.count(l))
                            r.body = (r.body == "{}" ? "" : r.body + ",") + s;
                    r.body = "{\"errors\":[],\"data\":[" + r.body + "]}";
                }
            }
            return r;
        };
    }
    std::vector<std::pair<uint64_t, std::string>> Puts()
    {
        std::lock_guard lock(mutex);
        return puts;
    }
    void Clear()
    {
        std::lock_guard lock(mutex);
        puts.clear();
    }
    bool Got(const std::string& lamp, const std::string& part)
    {
        for (const auto& [at, p] : Puts())
            if (p.rfind(lamp, 0) == 0 && p.find(part) != std::string::npos)
                return true;
        return false;
    }
};

void HueTests()
{
    HueSim sim;
    auto finder = std::make_shared<ListFinder>();
    finder->there = { { Kind::Hue, sim.id, L"", kHere, {} } };
    auto store = std::make_shared<MemoryStore>();
    Options o = Test(finder);
    o.hue_port = sim.http.port;
    auto m = Manager::Make(store, o);
    const std::string bridge = "net|hue|" + sim.id, lamp = "aaaaaaaa-0000-0000-0000-000000000001", strip = "aaaaaaaa-0000-0000-0000-000000000002",
                      hall = "aaaaaaaa-0000-0000-0000-000000000003";
    m->Search();
    Check(Until([&] { return Done(*m, Progress::State::Searched); }) && m->Candidates().size() == 1 && m->Candidates()[0].pair, "Hue: a bridge to pair");
    m->Pair(bridge);
    Check(Done(*m, Progress::State::PressHue), "Hue: asks for its button");
    Sleep(100);
    Check(Done(*m, Progress::State::PressHue) && store->secrets.empty(), "Hue: waits for its button");
    sim.pressed = true;
    Check(Paired(*m, bridge) && store->secrets.count(bridge) && m->Candidates().size() == 3, "Hue: paired, and its lamps are offered");
    sim.pressed = false;
    // Closed without adding a lamp: the key doesn't stay behind
    m->Leave();
    Check(store->secrets.empty() && m->Candidates().empty(), "Hue: paired for nothing, forgotten again");
    m->Search();
    Until([&] { return Done(*m, Progress::State::Searched); });
    sim.pressed = true;
    m->Pair(bridge);
    Check(Paired(*m, bridge) && m->Candidates().size() == 3, "Hue: paired once more");
    sim.pressed = false;
    const std::string a = bridge + "|" + lamp, b = bridge + "|" + strip, c = bridge + "|" + hall;
    m->Add(a);
    m->Add(b);
    Check(m->Lights().size() == 2 && m->Candidates().size() == 1, "Hue: two lamps added");
    Check(sim.Puts().empty(), "Hue: no lamp touched by that");

    m->SetColors(a, { 0xFF0000 });
    Check(Until([&] { return Of(*m, a) == Condition::Lit; }) && sim.Got(lamp, "\"on\":true"), "Hue: a lamp lit");
    Check(!sim.Got(strip, "") && !sim.Got(hall, ""), "Hue: the others aren't touched");
    size_t so_far = sim.Puts().size();
    m->SetColors(a, { 0xFF0000 });
    Sleep(200);
    Check(sim.Puts().size() == so_far, "Hue: nothing is sent for the same color");

    // Both animated: about ten commands a second in all, and both get their share
    sim.Clear();
    uint64_t from = GetTickCount64();
    auto enough = [&] {
        const auto all = sim.Puts();
        return all.size() >= 5 && std::count_if(all.begin(), all.end(), [&](const auto& p) { return p.second.rfind(strip, 0) == 0; }) >= 2;
    };
    for (uint32_t i = 0; GetTickCount64() - from < 1200 || (!enough() && GetTickCount64() - from < 60000); i++) {
        m->SetColors(a, { 0xFF0000 | (i & 255) });
        m->SetColors(b, { 0x00FF00 | (i & 255), 0xFF0000, 0x0000FF });
        Sleep(10);
    }
    uint64_t took = GetTickCount64() - from;
    auto puts = sim.Puts();
    Check(puts.size() >= 5 && puts.size() <= took / 95 + 2, "Hue: ten commands a second at most",
          std::to_string(puts.size()) + " in " + std::to_string(took) + " ms");
    size_t for_strip = size_t(std::count_if(puts.begin(), puts.end(), [&](const auto& p) { return p.second.rfind(strip, 0) == 0; }));
    Check(for_strip >= 2 && for_strip + 2 <= puts.size(), "Hue: each lamp has its turn", std::to_string(for_strip));
    Check(sim.Got(strip, "\"gradient\":{\"points\":["), "Hue: the gradient strip gets its points");

    // Busy, then a lamp taken out of the bridge: the other goes on
    sim.busy = true;
    Sleep(150);
    sim.busy = false;
    {
        std::lock_guard lock(sim.mutex);
        sim.gone.insert(strip);
    }
    m->SetColors(b, { 0x0000FF });
    Check(Until([&] { return Of(*m, b) == Condition::NotReachable; }), "Hue: a lamp that is gone");
    sim.Clear();
    m->SetColors(a, { 0x00FF00 });
    Check(Until([&] { return sim.Got(lamp, "\"xy\""); }) && Of(*m, a) == Condition::Lit, "Hue: the others go on without it");
    {
        std::lock_guard lock(sim.mutex);
        sim.gone.clear();
    }

    // The key is taken back in the Hue app; paired again
    {
        std::lock_guard lock(sim.mutex);
        sim.key = "Other-Key_0123456789";
    }
    m->SetColors(a, { 0x0000FF });
    Check(Until([&] { return Of(*m, a) == Condition::NotPaired; }), "Hue: not paired any more");
    int refused = sim.refused;
    Sleep(300);
    Check(sim.refused - refused <= 1, "Hue: no storm of refused requests", std::to_string(sim.refused - refused));
    sim.pressed = true;
    m->Pair(bridge);
    Check(Paired(*m, bridge) && Until([&] { return Of(*m, a) == Condition::Lit; }), "Hue: paired again and lit");

    // Quitting gives it back as it was: white, 55.5 %
    sim.Clear();
    m->Stop();
    Check(Ends(*m, 3000) && sim.Got(lamp, "\"brightness\":55.50},\"color_temperature\":{\"mirek\":366}"), "Hue: given back as it was");
    Check(Until([&] { return store->KeptCount() == 0; }), "Hue: nothing kept");

    // Forgetting both takes the key with them
    auto again = Manager::Make(store, o);
    again->Forget(a);
    Check(store->secrets.size() == 1, "Hue: one lamp forgotten, the key stays for the other");
    again->Forget(b);
    Check(store->secrets.empty() && store->lights.empty() && again->Lights().empty(), "Hue: all forgotten, the key too");
    again->Stop();
}

struct NanoleafSim
{
    std::mutex mutex;
    std::string token = "abcdefghijklmnop", effect = "Forest";
    bool holding = false, on = false;
    int level = 30;
    bool forgotten = false;
    std::string last_frame;
    int frames = 0;
    std::vector<std::string> effects; ///< each that was asked for
    std::atomic<int> slow { 0 };      ///< ms before each answer
    Ear ear;
    Server http;
    explicit NanoleafSim(uint32_t ip = kHere, uint16_t http_port = 0, uint16_t udp_port = 0) : ear(ip, udp_port), http(ip, http_port)
    {
        ear.got = [this](const std::string& d) {
            std::lock_guard lock(mutex);
            if (effect != "*ExtControl*")
                return;
            frames++;
            last_frame = d;
        };
        http.answer = [this](const Asked& q) {
            Sleep(DWORD(slow));
            std::lock_guard lock(mutex);
            if (q.path == "/api/v1/new")
                return holding && q.method == "POST" ? Reply { 200, "{\"auth_token\":\"" + token + "\"}" } : Reply { 403, "" };
            std::string base = "/api/v1/" + token;
            if (q.path.rfind(base, 0) != 0 || forgotten)
                return Reply { 401, "" };
            std::string rest = q.path.substr(base.size());
            if (q.method == "DELETE" && rest.empty()) {
                forgotten = true;
                return Reply { 204, "" };
            }
            if (q.method == "PUT") {
                auto v = json::Read(q.body);
                if (!v)
                    return Reply { 400, "" };
                if (rest == "/effects") {
                    effect = (*v)["select"].Text().empty() ? "*ExtControl*" : (*v)["select"].Text();
                    effects.push_back(effect);
                    on = true;
                } else {
                    if (auto b = (*v)["on"]["value"].Bool())
                        on = *b;
                    if (auto l = (*v)["brightness"]["value"].Int(0, 100))
                        level = *l;
                }
                return Reply { 204, "" };
            }
            if (rest == "/effects/select")
                return Reply { 200, "\"" + effect + "\"" };
            return Reply { 200, "{\"name\":\"Shapes 12AB\",\"serialNo\":\"S99999\",\"model\":\"NL42\",\"state\":{\"on\":{\"value\":" + std::string(on ? "true" : "false")
                                    + "},\"brightness\":{\"value\":" + std::to_string(level) + "},\"colorMode\":\"effect\"},\"effects\":{\"select\":\"" + effect
                                    + "\",\"effectsList\":[\"Forest\"]},\"panelLayout\":{\"layout\":{\"positionData\":[{\"panelId\":5,\"x\":100,\"y\":0,\"shapeType\":7},"
                                      "{\"panelId\":9,\"x\":0,\"y\":0,\"shapeType\":7}]}}}" };
        };
    }
    template <class T> T Get(T NanoleafSim::* what)
    {
        std::lock_guard lock(mutex);
        return this->*what;
    }
};

void NanoleafTests()
{
    NanoleafSim sim;
    auto finder = std::make_shared<ListFinder>();
    finder->there = { { Kind::Nanoleaf, "aa:bb:cc:dd:ee:01", L"Shapes 12AB", kHere, {} } };
    auto store = std::make_shared<MemoryStore>();
    Options o = Test(finder);
    o.nanoleaf_port = sim.http.port;
    o.nanoleaf_udp = sim.ear.port;
    auto m = Manager::Make(store, o);
    m->Search();
    Check(Until([&] { return Done(*m, Progress::State::Searched); }) && m->Candidates().size() == 1 && m->Candidates()[0].pair, "Nanoleaf: a controller to pair");
    const std::string owner = m->Candidates()[0].light.Owner();
    m->Pair(owner);
    Check(Until([&] { return Done(*m, Progress::State::HoldNanoleaf); }), "Nanoleaf: waits for its button");
    {
        std::lock_guard lock(sim.mutex);
        sim.holding = true;
    }
    const std::string key = "net|nanoleaf|s99999";
    Check(Paired(*m, owner) && m->Lights().size() == 1 && m->Lights()[0].light.Key() == key && m->Candidates().empty(),
          "Nanoleaf: paired is added");
    Check(m->Lights()[0].light.leds == 2 && !sim.Get(&NanoleafSim::on), "Nanoleaf: added, and not touched");
    m->SetColors(key, { 0x110000, 0x002200 });
    Check(Until([&] { return sim.Get(&NanoleafSim::frames) > 0; }) && sim.Get(&NanoleafSim::on) && sim.Get(&NanoleafSim::level) == 100, "Nanoleaf: lit");
    std::string frame = sim.Get(&NanoleafSim::last_frame);
    Check(frame.size() == 18 && frame[3] == 9 && frame[4] == 0x11 && frame[11] == 5 && frame[13] == 0x22, "Nanoleaf: the left panel gets the first color");
    // After a power cut it shows its own again, and is taken over anew
    {
        std::lock_guard lock(sim.mutex);
        sim.effect = "Forest";
    }
    Check(Until([&] { return sim.Get(&NanoleafSim::effect) == "*ExtControl*"; }), "Nanoleaf: taken over again after a power cut");
    m->Dark(key);
    Check(Until([&] { return !sim.Get(&NanoleafSim::on) && m->Settled(); }), "Nanoleaf: dark");
    m->SetColors(key, { 0x330000 });
    Check(Until([&] { return sim.Get(&NanoleafSim::on) && Of(*m, key) == Condition::Lit; }), "Nanoleaf: lit out of the dark");
    m->HandBack(key);
    Check(Until([&] { return !sim.Get(&NanoleafSim::on) && Of(*m, key) == Condition::Idle; }) && sim.Get(&NanoleafSim::effect) == "Forest" && sim.Get(&NanoleafSim::level) == 30,
          "Nanoleaf: given back: its effect, 30 %, off");
    m->SetColors(key, { 0x330000 });
    Check(Until([&] { return Of(*m, key) == Condition::Lit; }), "Nanoleaf: lit once more");
    m->Forget(key);
    Check(Until([&] { return sim.Get(&NanoleafSim::forgotten); }) && sim.Get(&NanoleafSim::effect) == "Forest" && store->secrets.empty() && m->Lights().empty(),
          "Nanoleaf: forgotten: given back first, and it forgets the token");
    m->Stop();
    Check(Ends(*m, 2000), "Nanoleaf: ended");
}

/// The lights are handed back and taken again within seconds (two people signed in), and this one is slow
void HandOverTests()
{
    NanoleafSim sim;
    auto store = std::make_shared<MemoryStore>();
    Stored l;
    l.kind = Kind::Nanoleaf;
    l.id = "s99999";
    l.ip = kHere;
    l.name = L"Panels";
    l.leds = 2;
    store->Save(l);
    store->SaveSecret(l.Owner(), { sim.token, "" });
    Options o = Test();
    o.nanoleaf_port = sim.http.port;
    o.nanoleaf_udp = sim.ear.port;
    auto before = Manager::Make(store, o);
    before->SetColors(l.Key(), { 0x110000 });
    Check(Until([&] { return Of(*before, l.Key()) == Condition::Lit; }), "hand-over: lit");
    sim.slow = 250;
    before->Stop();
    Check(!before->Wait(50), "hand-over: a slow light is still being given back");
    auto after = Manager::Make(store, o);
    after->SetColors(l.Key(), { 0x002200 });
    Check(Until([&] { return Of(*after, l.Key()) == Condition::Lit; }) && before->Wait(0), "hand-over: lit again, once it was given back");
    Check(sim.Get(&NanoleafSim::effects) == std::vector<std::string> { "*ExtControl*", "Forest", "*ExtControl*" }, "hand-over: nothing comes in between");
    // One that has to wait is told to stop, too
    before = std::move(after);
    before->Stop();
    after = Manager::Make(store, o);
    after->SetColors(l.Key(), { 0x000022 });
    after->Stop();
    sim.slow = 0;
    Check(Ends(*after, 5000) && Ends(*before, 5000) && sim.Get(&NanoleafSim::effect) == "Forest" && store->KeptCount() == 0, "hand-over: given back in the end");
}

struct GoveeSim
{
    std::mutex mutex;
    bool on = true;
    int level = 60;
    uint32_t rgb = 0x0A0B0C;
    int kelvin = 0;
    std::vector<std::pair<uint64_t, std::string>> said;
    std::atomic<bool> silent { false };
    uint16_t answer;
    Ear scan, control;
    explicit GoveeSim(uint16_t answer) : answer(answer)
    {
        scan.got = [this](const std::string& d) {
            if (!silent && d.find("\"scan\"") != std::string::npos) {
                scan.Say(this->answer, "not json");
                scan.Say(this->answer, "{\"msg\":{\"cmd\":\"scan\",\"data\":{\"ip\":\"192.168.1.23\",\"device\":\"1F:80:C5:32:32:36:72:4E\",\"sku\":\"H6159\"}}}");
            }
        };
        control.got = [this](const std::string& d) {
            std::lock_guard lock(mutex);
            auto v = json::Read(d);
            if (!v || silent)
                return;
            const std::string& cmd = (*v)["msg"]["cmd"].Text();
            const auto& data = (*v)["msg"]["data"];
            if (cmd == "devStatus") {
                control.Say(this->answer, "{\"msg\":{\"cmd\":\"devStatus\",\"data\":{\"onOff\":" + std::to_string(int(on)) + ",\"brightness\":" + std::to_string(level)
                                              + ",\"color\":{\"r\":" + std::to_string(rgb >> 16) + ",\"g\":" + std::to_string(rgb >> 8 & 255) + ",\"b\":" + std::to_string(rgb & 255)
                                              + "},\"colorTemInKelvin\":" + std::to_string(kelvin) + "}}}");
                return;
            }
            said.emplace_back(GetTickCount64(), cmd);
            if (cmd == "turn")
                on = data["value"].Int(0, 1) == 1;
            if (cmd == "brightness")
                level = data["value"].Int(1, 100).value_or(level);
            if (cmd == "colorwc")
                rgb = uint32_t(data["color"]["r"].Int(0, 255).value_or(0) << 16 | data["color"]["g"].Int(0, 255).value_or(0) << 8 | data["color"]["b"].Int(0, 255).value_or(0));
        };
    }
    template <class T> T Get(T GoveeSim::* what)
    {
        std::lock_guard lock(mutex);
        return this->*what;
    }
};

void GoveeTests()
{
    Options o = Test();
    GoveeSim sim(o.govee.answer);
    o.govee.scan = sim.scan.port;
    o.govee.control = sim.control.port;
    auto store = std::make_shared<MemoryStore>();
    auto m = Manager::Make(store, o);
    m->AddByAddress(kHere);
    const std::string key = "net|govee|1f:80:c5:32:32:36:72:4e";
    // (it is listened for a moment only, which a busy PC may miss: asked again then, as a person would)
    Check(Until([&] {
              if (Done(*m, Progress::State::NoLightThere) || (Done(*m, Progress::State::Searched) && m->Candidates().empty()))
                  m->AddByAddress(kHere);
              return Done(*m, Progress::State::Searched) && m->Candidates().size() == 1;
          }) && m->Candidates()[0].light.Key() == key,
          "Govee: found by its address");
    m->Add(key);
    m->SetColors(key, { 0x000040 });
    Check(Until([&] { return sim.Get(&GoveeSim::rgb) == 0x0000FF && sim.Get(&GoveeSim::level) == 50; }), "Govee: its color, and the level apart");
    size_t so_far = sim.Get(&GoveeSim::said).size();
    uint64_t from = GetTickCount64();
    for (uint32_t i = 0; GetTickCount64() - from < 1200 || (sim.Get(&GoveeSim::said).size() < so_far + 2 && GetTickCount64() - from < 60000); i++) {
        m->SetColors(key, { (i & 255) << 8 });
        Sleep(10);
    }
    uint64_t took = GetTickCount64() - from;
    size_t n = sim.Get(&GoveeSim::said).size() - so_far;
    Check(n >= 2 && n <= (took / 240 + 2) * 3, "Govee: a gentle pace", std::to_string(n) + " in " + std::to_string(took) + " ms");
    Check(Until([&] { return Of(*m, key) == Condition::Lit; }), "Govee: lit");
    sim.silent = true;
    Check(Until([&] { return Of(*m, key) == Condition::NotReachable; }), "Govee: unplugged");
    sim.silent = false;
    m->Retry();
    Check(Until([&] { return Of(*m, key) == Condition::Lit; }), "Govee: back");
    m->Stop();
    Check(Ends(*m, 2000), "Govee: ended");
    Check(Until([&] { return sim.Get(&GoveeSim::on) && sim.Get(&GoveeSim::level) == 60 && sim.Get(&GoveeSim::rgb) == 0x0A0B0C; }), "Govee: given back as it was, not as it was after the pause");

    // The port its answers come to is taken: said, and no harm
    Ear taken(kHere, o.govee.answer);
    auto other = Manager::Make(store, o);
    other->SetColors(key, { 1 });
    Check(Until([&] { return Of(*other, key) == Condition::PortTaken; }), "Govee: its port is taken");
    other->Search();
    Check(Until([&] { return Done(*other, Progress::State::Searched); }) && other->GetProgress().port_taken, "Govee: the search says so too");
    other->Stop();
    Ends(*other, 2000);
}

void QuietTests()
{
    // A copy that only looks (the self-test) lists the lights and never says a word
    WledSim wled;
    auto finder = std::make_shared<ListFinder>();
    auto store = std::make_shared<MemoryStore>();
    Stored l;
    l.kind = Kind::Wled;
    l.id = wled.mac;
    l.ip = kHere;
    l.name = L"Shelf";
    store->Save(l);
    Options o = Test(finder);
    o.wled_port = wled.http->port;
    o.look_only = true;
    auto m = Manager::Make(store, o);
    m->SetColors(l.Key(), { 1 });
    m->Search();
    m->AddByAddress(kHere);
    m->Pair(l.Key());
    Sleep(100);
    Check(m->Lights().size() == 1 && wled.http->connections == 0 && finder->searches == 0 && wled.Get(&WledSim::frames) == 0, "look only: nothing is sent");
    Check(m->Settled() && m->Wait(0), "look only: nothing runs");

    // Nothing answers at an address
    o.look_only = false;
    o.wled_port = FreePort();
    auto none = Manager::Make(std::make_shared<MemoryStore>(), o);
    none->AddByAddress(*ReadAddress("8.8.8.8", true).or_else([] { return std::optional<uint32_t>(0x08080808); }));
    Check(Done(*none, Progress::State::Nothing), "a public address isn't even asked");
    none->AddByAddress(kElsewhere);
    Check(Until([&] { return Done(*none, Progress::State::NoLightThere); }), "no light at that address");
    none->Stop();

    // The log tells nothing about the home
    std::lock_guard lock(log_mutex);
    Check(!whole_log.empty(), "the log says what happens");
    for (const char* word : { "127.0.0", "a0b1c2d3e4f5", "001788", "aaaaaaaa", "Test-Key", "abcdefghij", "S99999", "s99999", "Anna", "Kid", "Shapes", "1f:80", "1F:80", "aa:bb" })
        Check(whole_log.find(word) == std::string::npos, "the log keeps to itself", word);
}

/// What goes wrong at the edges: when the program ends, and when an address now belongs to another light
void EdgeTests()
{
    // Quitting with every lamp of a bridge lit: each is given back, at a pace the bridge takes
    {
        HueSim sim;
        for (int i = 4; i < 10; i++) {
            std::string id = "aaaaaaaa-0000-0000-0000-00000000000" + std::to_string(i);
            sim.states[id] = HueSim::Lamp(id, "Lamp", "");
        }
        auto store = std::make_shared<MemoryStore>();
        Options o = Test();
        o.hue_port = sim.http.port;
        store->secrets["net|hue|" + sim.id] = { sim.key, "" };
        std::vector<std::string> keys;
        for (const auto& [id, state] : sim.states) {
            Stored l;
            l.kind = Kind::Hue;
            l.bridge = sim.id;
            l.id = id;
            l.ip = kHere;
            store->Save(l);
            keys.push_back(l.Key());
        }
        auto m = Manager::Make(store, o);
        for (const auto& k : keys)
            m->SetColors(k, { 0xFF0000 });
        Check(Until([&] { return std::all_of(keys.begin(), keys.end(), [&](const auto& k) { return Of(*m, k) == Condition::Lit; }); }), "Hue: nine lamps lit");
        // A color that doesn't change is still Lightswitch's a day later: what is kept stays recent
        std::string kept = store->Text(keys[0]);
        Check(Until([&] { return store->Text(keys[0]) != kept; }), "Hue: what is kept is noted anew while the color stays the same");
        sim.strict = true;
        const uint64_t from = ran_clock::Ms();
        m->Stop();
        bool ended = Ends(*m, 1500);
        Check(ended && store->KeptCount() == 0, "Hue: nine lamps given back on quitting", std::to_string(store->KeptCount()) + " left after " + std::to_string(ran_clock::Ms() - from) + " ms");
    }
    // Given back while it is only just being asked how it is: not settled before that is over
    {
        WledSim wled;
        auto store = std::make_shared<MemoryStore>();
        Options o = Test();
        o.wled_port = wled.http->port;
        Stored l;
        l.kind = Kind::Wled;
        l.id = wled.mac;
        l.ip = kHere;
        store->Save(l);
        o.answer_ms = 10000; // (a busy PC must not make it give up while this looks)
        wled.slow = 500;
        auto m = Manager::Make(store, o);
        m->SetColors(l.Key(), { 0xFF0000 });
        Check(Until([&] { return wled.asked > 0; }), "WLED: asked");
        m->HandBack(l.Key());
        Check(!m->Settled(), "WLED: not settled while a question is on its way");
        Check(Until([&] { return m->Settled(); }), "WLED: settled in the end");
        Sleep(100);
        Check(!wled.Get(&WledSim::live) && wled.Get(&WledSim::frames) == 0, "WLED: not lit after that");
        m->Stop();
        Ends(*m, 2000);
    }
    // Another controller got its address and refuses the token: the right one is looked for by its id
    {
        NanoleafSim other, mine(kElsewhere, other.http.port, other.ear.port);
        other.token = "anothertoken1234";
        auto finder = std::make_shared<ListFinder>();
        finder->there = { { Kind::Nanoleaf, "aa:bb:cc:dd:ee:01", L"Shapes 12AB", kElsewhere, {} } };
        auto store = std::make_shared<MemoryStore>();
        Options o = Test(finder);
        o.nanoleaf_port = other.http.port;
        o.nanoleaf_udp = other.ear.port;
        Stored l;
        l.kind = Kind::Nanoleaf;
        l.id = "s99999";
        l.announced = "aa:bb:cc:dd:ee:01";
        l.ip = kHere;
        store->Save(l);
        store->secrets[l.Owner()] = { mine.token, "" };
        auto m = Manager::Make(store, o);
        m->SetColors(l.Key(), { 0x330000 });
        Check(Until([&] { return Of(*m, l.Key()) == Condition::Lit; }), "Nanoleaf: found again although another one has its address");
        Check(other.Get(&NanoleafSim::frames) == 0, "Nanoleaf: the other one gets nothing");
        m->Stop();
        Ends(*m, 2000);
    }
    // The PC sleeps, wakes by itself at night, and only then somebody comes
    PcGone pc;
    Check(!pc.Now(false, true) && !pc.Now(false, false), "locked, displays off: not gone");
    Check(pc.Now(true, true) && pc.Now(false, false) && pc.Now(false, false), "asleep, then awake with nobody there: still gone");
    Check(!pc.Now(false, true) && !pc.Now(false, false), "somebody is back, and locks it again: not gone");
    // Given back out of the dark: on again, whatever it showed
    Before white;
    white.white = 4000;
    auto puts = nanoleaf::GiveBack(white);
    Check(!puts.empty() && puts.back().body.find("\"on\":{\"value\":true}") != std::string::npos, "Nanoleaf: given back on");
}

void SecretTests()
{
    Secret s { "Key_with-0123456789", "00ff" };
    auto stored = Protect(s);
    Check(!stored.empty() && std::string(stored.begin(), stored.end()).find("Key_with") == std::string::npos, "a key is stored encrypted");
    auto again = Unprotect(stored);
    Check(again && again->key == s.key && again->pin == s.pin, "and read again");
    if (!stored.empty())
        stored[stored.size() / 2] ^= 1;
    Check(!Unprotect(stored) && !Unprotect({}), "a damaged one isn't");
}

} // namespace

/// (the tests' own registry: a file loaded for this process alone, never HKEY_CURRENT_USER)
static HKEY test_hive = nullptr;
HKEY settings::UserHive() { return test_hive; }

static void StoreTests()
{
    wchar_t folder[MAX_PATH] = {}, file[MAX_PATH] = {};
    if (!GetTempPathW(MAX_PATH, folder) || !GetTempFileNameW(folder, L"lsw", 0, file))
        return Check(false, "a file for the test's registry");
    DeleteFileW(file);
    if (RegLoadAppKeyW(file, &test_hive, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0) != ERROR_SUCCESS)
        return Check(false, "the test's registry");
    {
        auto store = RegistryStore(true), looking = RegistryStore(false);
        Stored lamp;
        lamp.kind = Kind::Hue;
        lamp.bridge = "001788fffe000001";
        lamp.id = "00000000-0000-4000-8000-000000000001";
        lamp.name = L"Zo\u00EB's \"lamp\" \U0001F4A1";
        lamp.ip = 0xC0A80114;
        lamp.leds = 5;
        lamp.dark_with_pc = true;
        looking->Save(lamp);
        Check(store->Load().empty(), "registry: nothing at first, and a look only writes nothing");
        store->Save(lamp);
        auto read = looking->Load();
        Check(read.size() == 1 && read[0] == lamp, "registry: a light comes back as it was stored");
        Check(!looking->SaveSecret(lamp.Owner(), { "abcdefgh12345678", "00ff" }) && !store->LoadSecret(lamp.Owner()), "registry: no key yet");
        Check(store->SaveSecret(lamp.Owner(), { "abcdefgh12345678", "00ff" }), "registry: a key is stored");
        auto secret = store->LoadSecret(lamp.Owner());
        Check(secret && secret->key == "abcdefgh12345678" && secret->pin == "00ff", "registry: and read");
        uint8_t raw[4096];
        DWORD size = sizeof(raw), type = 0;
        const wchar_t* path = L"Software\\Lightswitch\\Lighting\\SmartKeys";
        bool there = RegGetValueW(test_hive, path, L"net|hue|001788fffe000001", RRF_RT_ANY, &type, raw, &size) == ERROR_SUCCESS;
        static const char plain[] = "abcdefgh";
        Check(there && type == REG_BINARY && std::search(raw, raw + size, plain, plain + 8) == raw + size, "registry: not readable as it lies there");
        raw[size / 2] ^= 1;
        RegSetKeyValueW(test_hive, path, L"net|hue|001788fffe000001", REG_BINARY, raw, size);
        Check(!store->LoadSecret(lamp.Owner()), "registry: a damaged key is none");
        Kept kept;
        kept.before.on = false;
        kept.before.level = 40;
        kept.when = 1000;
        store->SaveKept(lamp.Key(), kept);
        auto back = store->LoadKept(lamp.Key());
        Check(back && !back->before.on && back->before.level == 40 && back->when == 1000, "registry: how a light was");
        // What an imported or edited settings file could hold
        const wchar_t* lights = L"Software\\Lightswitch\\Lighting\\SmartLights";
        RegSetKeyValueW(test_hive, lights, L"net|wled|a0b1c2000001", REG_SZ, L"{\"address\":\"8.8.8.8\"}", 48);
        RegSetKeyValueW(test_hive, lights, L"net|wled|a0b1c2000002", REG_DWORD, raw, 4);
        RegSetKeyValueW(test_hive, lights, L"net|lamp|a0b1c2000003", REG_SZ, L"{\"address\":\"10.0.0.8\"}", 50);
        RegSetKeyValueW(test_hive, lights, L"rubbish", REG_SZ, L"{", 4);
        Check(store->Load().size() == 1, "registry: what isn't a light at home is left out");
        store->Remove(lamp.Key());
        store->RemoveSecret(lamp.Owner());
        store->RemoveKept(lamp.Key());
        Check(store->Load().empty() && !store->LoadKept(lamp.Key()), "registry: forgotten");
    }
    RegCloseKey(std::exchange(test_hive, nullptr));
    for (const wchar_t* more : { L"", L".LOG1", L".LOG2" })
        DeleteFileW((std::wstring(file) + more).c_str());
}

int SmartTests()
{
    StoreTests();
    JsonTests();
    AddressTests();
    TextTests();
    ColorTests();
    ProtocolTests();
    KeptTests();
    SecretTests();
    HttpTests();
    WledTests();
    WledTroubleTests();
    HueTests();
    NanoleafTests();
    HandOverTests();
    GoveeTests();
    EdgeTests();
    QuietTests();
    return failures;
}
