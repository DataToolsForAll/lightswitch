// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Sources, all read for their facts (register numbers, ids, formulas) and written anew here:
 *   - LibreHardwareMonitor (MPL-2.0): LpcIO.cs, IT87XX.cs, Nct677X.cs, and SuperIOHardware.cs for
 *     the two board tables (boards.inc, nuvoton-boards.inc, which carry their own MPL notice);
 *   - Linux's drivers/hwmon it87.c, nct6775-core.c, nct6775-platform.c and nct6683.c
 *     (GPL-2.0-or-later).
 *
 * ITE. The chips LibreHardwareMonitor reads with 16-bit counters and no bank switch (IT8655E and
 * IT8665E need one, a write on every round, so they are left out). Only the chip at 0x2E, the
 * mainboard's first: that is where the CPU fan header is wired.
 *
 * Nuvoton, looked for only where no ITE chip answered, at 0x2E and then at 0x4E:
 *   - the NCT6775 family: NCT6776, 6779, 6791, 6792, 6793, 6795, 6796, 6797, 6798, 6799 and what
 *     shares their ids (most ASUS and ASRock boards, many of MSI's);
 *   - NCT6683, 6686 and 6687 (MSI's newer boards, some of ASRock's), whose registers are behind a
 *     small embedded controller, read by page and index.
 * A chip counts only when its id is in the table, its monitoring part is switched on, its base
 * reads the same twice, and its own mark (Nuvoton's vendor id, or the board maker's id in the
 * NCT668x) is right. It is never switched on or set up here. */
#include "superio.h"

#include <initializer_list>

namespace sensors {

using memsensors::FanStatus;

namespace {

// ---- The mainboards ----

enum class Maker : uint8_t { ASUS, ECS, Gigabyte, Biostar, Shuttle, ASRock, MSI };

/* Which header and which input is what, by mainboard, from LibreHardwareMonitor's board table,
 * matched as it matches them (Identification.cs: the maker by the start of its name, the board by
 * its whole name, ignoring case): the input it names "CPU" (or "CPU Package"), the fan it names "CPU
 * Fan", and the CPU's second header, the first of "CPU Optional Fan", "AIO Pump" or "Water Pump"
 * it names (a system header that may also drive a pump, "System Fan #3 / Pump", is not the CPU's). A
 * board missing from the table has no known CPU input and no known second header; its CPU fan is
 * taken as the first header, as on every ITE board the table names but two. On one board (B75M-D3H)
 * the table pairs the fan controls with other headers than their own numbers. */
struct IteBoard
{
    Maker maker;
    const wchar_t* product; ///< upper case
    int8_t cpu_temp, cpu_fan, pump;
    bool controls_unpaired;
    uint8_t case_fans;
};
constexpr IteBoard kIteBoards[] = {
#include "boards.inc"
};

struct NuvotonBoard
{
    Maker maker;
    const wchar_t* product; ///< upper case
    int8_t cpu_fan, pump;
};
constexpr NuvotonBoard kNuvotonBoards[] = {
#include "nuvoton-boards.inc"
};

/// The maker as LibreHardwareMonitor's Identification.GetManufacturer tells it (upper-cased name)
bool IsMaker(const std::wstring& name, Maker maker)
{
    auto starts = [&](const wchar_t* p) { return name.rfind(p, 0) == 0; };
    switch (maker) {
    case Maker::ASUS: return starts(L"ASUSTEK") || starts(L"ASUS ");
    case Maker::ECS: return name == L"ECS" || starts(L"ELITEGROUP");
    case Maker::Gigabyte: return starts(L"GIGABYTE");
    case Maker::Biostar: return starts(L"BIOSTAR");
    case Maker::Shuttle: return starts(L"SHUTTLE");
    case Maker::ASRock: return starts(L"ASROCK");
    case Maker::MSI: return starts(L"MSI") || starts(L"MICRO-STAR") || starts(L"MICRO STAR");
    }
    return false;
}

uint8_t IndexOr(int8_t index) { return index >= 0 ? uint8_t(index) : memsensors::no_index; }

// ---- ITE ----

/* Per chip, LibreHardwareMonitor's IT87XX.cs constructor: Fans, Controls and Temperatures arrays,
 * _hasExtReg (the duty registers), _hasAlt6thFanReg and FAN_PWM_CTRL_REG; the ON/OFF mode from
 * Linux's it87.c chip table. The IT8771E publishes no fan control values (controls 0): where its
 * duty is held, LibreHardwareMonitor (the 7-bit value in the control register) and Linux (the
 * 8-bit duty register, FEAT_NEWER_AUTOPWM) disagree, and an unknown value beats a wrong one. */
constexpr ItePart kIteParts[] = {
    { 0x8613, 5, false, 4, true, 4, false }, { 0x8620, 5, false, 5, true, 3, true },  { 0x8625, 6, true, 6, true, 3, false },
    { 0x8628, 6, false, 6, true, 6, true },  { 0x8631, 2, false, 2, true, 2, false }, { 0x8638, 2, false, 2, true, 2, false },
    { 0x8686, 6, false, 5, true, 7, false }, { 0x8688, 6, false, 5, true, 6, false }, { 0x8689, 6, false, 6, true, 6, true },
    { 0x8696, 6, false, 6, true, 6, false }, { 0x8721, 5, false, 3, true, 3, true },  { 0x8728, 5, false, 3, true, 3, true },
    { 0x8771, 5, false, 0, false, 3, true }, { 0x8772, 5, false, 3, true, 3, true },
};
// The tachometers' count registers, low byte and high byte, in LibreHardwareMonitor's order
constexpr uint8_t kTachLow[6] = { 0x0D, 0x0E, 0x0F, 0x80, 0x82, 0x4C };
constexpr uint8_t kTachHigh[6] = { 0x18, 0x19, 0x1A, 0x81, 0x83, 0x4D };
// The fan controls are in superio.h (IT87XX.cs FAN_PWM_CTRL_REG and FAN_PWM_CTRL_EXT_REG; the same in
// Linux's it87.c, IT87_REG_PWM, IT87_REG_PWM_8665 and IT87_REG_PWM_DUTY). Bit 7 of a control
// register set means the chip's own automatic control runs that fan; the helper, like
// LibreHardwareMonitor, reports no value then. On the chips with an ON/OFF mode, a clear bit 0-2 in
// register 0x13 means fan output 1-3 runs at full speed whatever the PWM registers hold (Linux's
// pwm_mode): no value either.
// The temperature inputs: 0x29 onwards, one signed byte each (IT87XX.cs TEMPERATURE_BASE_REG)
constexpr uint8_t kTempBase = 0x29;

/// ITE's configuration mode on 0x2E, entered with its key and left through its configuration
/// control register (LibreHardwareMonitor's IT87Enter / IT87Exit). `sent` says whether any
/// byte of the key reached the chip, so that a key cut short is still followed by the exit.
bool EnterIte(Lpc& bus, bool& sent)
{
    sent = bus.PortOut(0x2E, 0x87);
    return sent && bus.PortOut(0x2E, 0x01) && bus.PortOut(0x2E, 0x55) && bus.PortOut(0x2E, 0x55);
}
void ExitIte(Lpc& bus)
{
    bus.PortOut(0x2E, 0x02);
    bus.PortOut(0x2F, 0x02);
}

/// A temperature as the block carries it
int8_t Believable(unsigned raw)
{
    int t = int8_t(uint8_t(raw));
    return t >= memsensors::min_temp && t <= memsensors::max_temp ? int8_t(t) : memsensors::no_temp;
}

// ---- Nuvoton ----

constexpr unsigned ConfigPort(unsigned slot) { return slot ? 0x4E : 0x2E; }
/// Nuvoton's (and Winbond's and Fintek's) configuration mode: its key twice, left with 0xAA
bool EnterNuvoton(Lpc& bus, unsigned slot) { return bus.PortOut(ConfigPort(slot), 0x87) && bus.PortOut(ConfigPort(slot), 0x87); }
void ExitNuvoton(Lpc& bus, unsigned slot) { bus.PortOut(ConfigPort(slot), 0xAA); }

/// Registers of an NCT6775-family chip: the high byte of a register's number is its bank. The bank
/// that was selected is put back when this goes out of scope.
class Banked
{
public:
    Banked(Lpc& b, unsigned base) : bus(b), index(base + 5), data(base + 6)
    {
        ok = bus.PortOut(index, 0x4E) && bus.PortIn(data, original) && original != 0xFF; // (0xFF: nothing answers)
        current = int(original);
    }
    ~Banked()
    {
        if (ok || current != int(original))
            Select(original);
    }
    bool In(unsigned reg, unsigned& value)
    {
        return ok && Select(reg >> 8) && bus.PortOut(index, reg & 0xFF) && bus.PortIn(data, value);
    }
    /// A 16-bit register: high byte first
    bool InWord(unsigned reg, unsigned& value)
    {
        unsigned hi = 0, lo = 0;
        if (!In(reg, hi) || !In(reg + 1, lo))
            return false;
        value = hi << 8 | lo;
        return true;
    }
    /// Nuvoton's vendor id, 0x5CA3, which only its monitoring part answers
    bool IsNuvoton()
    {
        unsigned hi = 0, lo = 0;
        return In(0x804F, hi) && In(0x004F, lo) && hi == 0x5C && lo == 0xA3;
    }

private:
    bool Select(unsigned bank)
    {
        if (current == int(bank))
            return true;
        current = -1;
        if (!bus.PortOut(index, 0x4E) || !bus.PortOut(data, bank))
            return false;
        current = int(bank);
        return true;
    }
    Lpc& bus;
    unsigned index, data, original = 0;
    int current = 0;
    bool ok = false;
};

} // namespace

/// What differs between the NCT6775 family's members (nct6775-core.c)
struct SuperIo::Family
{
    uint16_t id;           ///< the chip id without its three revision bits
    uint8_t fans;
    bool counts;           ///< NCT6776: 13-bit counts rather than revolutions per minute
    bool late;             ///< NCT6798 and later: more temperature registers
    uint8_t peci, smbus;   ///< the numbers of "PECI Agent 0" and "SMBUSMASTER 0" as sources
    uint8_t calibrated;    ///< ...and of "PECI/TSI Agent 0 Calibration", 0 where there is none
};

namespace {
constexpr uint16_t kNct668x[] = { 0xC730, 0xD440, 0xD590 }; ///< NCT6683, 6686, 6687: without four revision bits

// Fan speeds, fan outputs' present duty (0..255), whichever mode runs them
constexpr uint16_t kNctRpm[7] = { 0x4C0, 0x4C2, 0x4C4, 0x4C6, 0x4C8, 0x4CA, 0x4CE };
constexpr uint16_t kNctCount[5] = { 0x630, 0x632, 0x634, 0x636, 0x638 };
constexpr uint16_t kNctPwm[7] = { 0x001, 0x003, 0x011, 0x013, 0x015, 0xA09, 0xB09 };
/// From this chip on LibreHardwareMonitor and Linux agree where the sixth output's duty is; before it
/// they don't, and none is published
constexpr uint16_t kNctSixthPwm = 0xD428;
// Each temperature register beside the register whose low five bits say what feeds it
struct Pair
{
    uint16_t value, source;
    uint16_t from;  ///< the first chip id that has it
    bool late;      ///< NCT6798 and later only
};
constexpr Pair kNctTemps[] = {
    { 0x073, 0x100, 0xC330, false }, { 0x075, 0x200, 0xC330, false }, { 0x077, 0x300, 0xC330, false }, { 0x079, 0x800, 0xC560, false },
    { 0x07B, 0x900, 0xC560, false }, { 0x07D, 0xA00, 0xC910, false }, { 0x4A0, 0xB00, 0xD428, true },  { 0x027, 0x621, 0xC330, false },
    { 0x150, 0x622, 0xC330, false }, { 0x670, 0xC26, 0xD428, true },  { 0x672, 0xC27, 0xD428, true },  { 0x674, 0xC28, 0xD428, true },
    { 0x676, 0xC29, 0xD428, true },  { 0x678, 0xC2A, 0xD428, true },  { 0x67A, 0xC2B, 0xD428, true },
};
constexpr uint16_t kNctTsi = 0x409; ///< AMD's own CPU temperature, as the chip fetched it (Linux's "TSI0_TEMP")

/// The makers whose NCT668x boards Linux's nct6683.c knows
bool KnownCustomer(unsigned id)
{
    for (unsigned c : { 0x805, 0xa0e, 0x201, 0x200, 0x207, 0x20d, 0x162b, 0xe2c, 0xe1b, 0x1631, 0x163e, 0x1621, 0x1633, 0x163d, 0x164a, 0x165f, 0x161f })
        if (id == c)
            return true;
    return false;
}
} // namespace

// ---- Finding the chip ----

bool SuperIo::ControllerIn(Lpc& bus, unsigned reg, unsigned& value) const
{
    /* Its index to base+5, the value from base+6, and the index read back to see that the
     * controller really answered (the IT8688E doesn't echo it) */
    unsigned echo = 0;
    if (!bus.PortOut(port + 5u, reg) || !bus.PortIn(port + 6u, value) || !bus.PortIn(port + 5u, echo))
        return false;
    return echo == reg || id == 0x8688;
}

FanStatus SuperIo::Detect(Lpc& bus, const std::wstring& maker, const std::wstring& product, bool amd)
{
    *this = SuperIo();
    amd_cpu = amd;
    msi = IsMaker(maker, Maker::MSI);
    unsigned found = 0;
    bool key_sent = false;
    bool entered = bus.SelectSlot(0) && EnterIte(bus, key_sent);
    bool ok = entered && bus.ConfigInWord(0x20, found);
    id = ok && found != 0xFFFF ? uint16_t(found) : 0;
    for (const ItePart& p : kIteParts)
        if (ok && p.id == found)
            ite = &p;
    if (!ite) {
        /* Configuration mode is left on every path. Another maker's chip that answered gets
         * 0xAA, the exit of SMSC/Microchip, Winbond, Nuvoton and Fintek parts: the ITE key's
         * 0x55 bytes are the SMSC enter key, and LibreHardwareMonitor's own detection ends with
         * that byte too; ITE's exit (register 0x02) would mean something else to it. Otherwise,
         * once any byte of the key was sent (an ITE chip this helper doesn't read, nothing
         * answering, or an id read that failed), ITE's exit, as LibreHardwareMonitor leaves an
         * ITE chip; a chip the key did not put into configuration mode ignores it. */
        const bool of_ite = id >> 8 == 0x86 || id >> 8 == 0x87;
        if (id && !of_ite)
            bus.PortOut(0x2E, 0xAA);
        else if (key_sent)
            ExitIte(bus);
        if (of_ite)
            return FanStatus::UnknownChip;
        // Nuvoton's key only where no ITE chip answered to its own
        FanStatus status = id ? FanStatus::UnknownChip : FanStatus::NoChip;
        for (unsigned at = 0; at < 2; at++)
            if (DetectNuvoton(bus, at, status))
                break;
        if (status == FanStatus::Ok) {
            board.cpu_fan = nuvoton == Nuvoton::Nct6775 ? 1 : msi ? 0 : memsensors::no_cpu_fan;
            if (nuvoton == Nuvoton::Nct6683 && msi)
                board.pump = 1; // MSI's order on these chips, on every board LibreHardwareMonitor names
            for (const NuvotonBoard& b : kNuvotonBoards)
                if (nuvoton == Nuvoton::Nct6775 && !product.empty() && product == b.product && IsMaker(maker, b.maker)) {
                    board = { true, uint8_t(b.cpu_fan), IndexOr(b.pump) };
                    break;
                }
        }
        return status;
    }

    unsigned ldn = 0, base = 0, verify = 0;
    bool have_ldn = bus.ConfigIn(0x07, ldn);
    ok = bus.FindBars() && bus.ConfigOut(0x07, 0x04) && bus.ConfigInWord(0x60, base);
    // LibreHardwareMonitor reads the base again 1 ms later
    bus.Pause();
    ok = ok && bus.ConfigInWord(0x60, verify);
    if (have_ldn)
        bus.ConfigOut(0x07, ldn);
    ExitIte(bus);
    ok = ok && base == verify && base >= 0x100 && (base & 0xF007) == 0;
    port = ok ? uint16_t(base) : 0;
    // The controller's own checks (IT87XX.cs): ITE's vendor id, and bit 4 of its configuration
    unsigned vendor = 0, config = 0, modes = 0;
    ok = ok && ControllerIn(bus, 0x58, vendor) && (vendor == 0x90 || vendor == 0x7F) && ControllerIn(bus, 0x00, config) && (config & 0x10)
        && ControllerIn(bus, 0x0C, modes);
    /* Which kind of sensor feeds each temperature input, for the log: register 0x51 (thermal
     * diode, thermistor, or which input takes PECI / AMD SB-TSI) and register 0x0A (PECI or
     * SB-TSI), as Linux's it87 driver reads them (get_temp_type). Read once; nothing hangs on them. */
    unsigned enable = 0, ifsel = 0;
    if (ok && ControllerIn(bus, 0x51, enable) && ControllerIn(bus, 0x0A, ifsel)) {
        temp_enable = uint8_t(enable);
        temp_ifsel = uint8_t(ifsel);
    }
    if (!ok)
        return FanStatus::NoController;
    // Tachometers 4 to 6 count only when their 16-bit mode is on (register 0x0C)
    if (ite->fans >= 5) {
        fan_off[3] = !(modes & 0x10);
        fan_off[4] = !(modes & 0x20);
    }
    if (ite->fans >= 6)
        fan_off[5] = !(modes & 0x04);
    for (const IteBoard& b : kIteBoards)
        if (!product.empty() && product == b.product && IsMaker(maker, b.maker)) {
            board = { true, uint8_t(b.cpu_fan), IndexOr(b.pump), IndexOr(b.cpu_temp), b.case_fans, b.controls_unpaired };
            break;
        }
    return FanStatus::Ok;
}

/// Looks for a Nuvoton chip in one slot; false when none answered there (or none this helper knows)
bool SuperIo::DetectNuvoton(Lpc& bus, unsigned at, FanStatus& status)
{
    static constexpr Family kFamilies[] = {
        { 0xC330, 5, true, false, 12, 4, 0 },  { 0xC560, 5, false, false, 16, 8, 0 }, { 0xC800, 6, false, false, 16, 8, 0 },
        { 0xC910, 6, false, false, 16, 8, 0 }, { 0xD120, 6, false, false, 16, 8, 0 }, { 0xD350, 6, false, false, 16, 8, 0 },
        { 0xD420, 7, false, false, 16, 8, 0 }, { 0xD450, 7, false, false, 16, 8, 0 }, { 0xD428, 7, false, true, 16, 8, 0 },
        { 0xD800, 7, false, true, 16, 8, 28 },
    };
    unsigned found = 0;
    if (!bus.SelectSlot(at))
        return false;
    const bool entered = EnterNuvoton(bus, at);
    if (entered && bus.ConfigInWord(0x20, found) && found != 0 && found != 0xFFFF) {
        for (const Family& f : kFamilies)
            if ((found & 0xFFF8) == f.id) {
                family = &f;
                nuvoton = Nuvoton::Nct6775;
            }
        for (uint16_t i : kNct668x)
            if ((found & 0xFFF0) == i)
                nuvoton = Nuvoton::Nct6683;
        if (!id || nuvoton != Nuvoton::None)
            id = uint16_t(found);
        if (status == FanStatus::NoChip)
            status = FanStatus::UnknownChip;
    }
    if (nuvoton == Nuvoton::None) {
        ExitNuvoton(bus, at); // on every path; a chip that didn't take the key ignores it
        return false;
    }
    slot = at;
    unsigned ldn = 0, base = 0, verify = 0, enabled = 0, lock = 0;
    const bool have_ldn = bus.ConfigIn(0x07, ldn);
    bool ok = bus.FindBars() && bus.ConfigOut(0x07, 0x0B) && bus.ConfigIn(0x30, enabled) && bus.ConfigInWord(0x60, base);
    bus.Pause();
    ok = ok && bus.ConfigInWord(0x60, verify);
    if (have_ldn)
        bus.ConfigOut(0x07, ldn);
    /* NCT6791 and later: the firmware may shut the monitoring ports (bit 4 of register 0x28), and
     * they then read 0xFF. LibreHardwareMonitor and Linux open them for good; here they are opened for each
     * reading and shut again, so the chip is left as the firmware wants it. */
    locked = nuvoton == Nuvoton::Nct6775 && family->id >= 0xC800 && bus.ConfigIn(0x28, lock) && (lock & 0x10);
    ExitNuvoton(bus, at);
    // (the low three bits aren't part of the address, and some firmware leaves them set: masked as Linux does)
    ok = ok && (enabled & 1) && base == verify && base >= 0x100 && (base & 0xF000) == 0;
    base &= ~7u;
    port = ok ? uint16_t(base) : 0;
    if (ok && OpenPorts(bus, true)) {
        ok = nuvoton == Nuvoton::Nct6775 ? SetUpNct6775(bus) : SetUpNct6683(bus);
        OpenPorts(bus, false);
    } else {
        ok = false;
    }
    status = ok ? FanStatus::Ok : FanStatus::NoController;
    return true;
}

/// Opens or shuts the monitoring ports, on a chip whose firmware shuts them
bool SuperIo::OpenPorts(Lpc& bus, bool open) const
{
    if (!locked)
        return true;
    unsigned value = 0;
    bool ok = bus.SelectSlot(slot) && EnterNuvoton(bus, slot) && bus.ConfigIn(0x28, value) && value != 0xFF
        && bus.ConfigOut(0x28, open ? value & ~0x10u : value | 0x10u);
    ExitNuvoton(bus, slot);
    return ok;
}

/// Which of the chip's temperatures is the CPU's own, and what else it follows
bool SuperIo::SetUpNct6775(Lpc& bus)
{
    Banked chip(bus, port);
    if (!chip.IsNuvoton())
        return false;
    uint32_t taken = 0;
    auto add = [&](uint16_t value, uint16_t source, uint8_t want) {
        inputs[input_count++] = { value, source, want };
        taken |= 1u << want;
    };
    auto pairs = [&](auto&& each) {
        for (const Pair& p : kNctTemps)
            if (family->id >= p.from && (family->late || !p.late) && !each(p))
                return;
    };
    // The CPU's own first: through Intel's PECI or AMD's TSI. CPUTIN, the board's sensor near the
    // socket, isn't it: boards leave it unconnected.
    unsigned v = 0;
    for (uint8_t want : { amd_cpu ? family->smbus : family->peci, family->calibrated }) {
        if (!want || input_count)
            continue;
        pairs([&](const Pair& p) {
            if (chip.In(p.source, v) && (v & 0x1F) == want && chip.In(p.value, v) && Believable(v) != memsensors::no_temp)
                add(p.value, p.source, want);
            return input_count == 0;
        });
    }
    if (!input_count && amd_cpu && chip.In(kNctTsi, v) && Believable(v) != memsensors::no_temp)
        add(kNctTsi, 0, 0);
    cpu_input = input_count > 0;
    // Then whatever else the chip follows, each source once (31 is a made-up one)
    pairs([&](const Pair& p) {
        if (input_count < memsensors::max_temps && chip.In(p.source, v) && (v & 0x1F) && (v & 0x1F) != 0x1F && !(taken & 1u << (v & 0x1F)))
            add(p.value, p.source, uint8_t(v & 0x1F));
        return input_count < memsensors::max_temps;
    });
    return true;
}

/// One register of an NCT668x, behind its page and index
bool SuperIo::EcIn(Lpc& bus, unsigned reg, unsigned& value) const
{
    return bus.PortOut(port + 4u, 0xFF) && bus.PortOut(port + 4u, reg >> 8) && bus.PortOut(port + 5u, reg & 0xFF) && bus.PortIn(port + 6u, value);
}

bool SuperIo::SetUpNct6683(Lpc& bus)
{
    unsigned hi = 0, lo = 0, running = 0;
    if (!EcIn(bus, 0x602, hi) || !EcIn(bus, 0x603, lo) || !EcIn(bus, 0x180, running) || running == 0xFF || !(running & 0x80))
        return false; // (bit 7: the monitoring runs)
    // Linux's list, and MSI's own number on newer MSI boards than it knows
    const unsigned customer = hi << 8 | lo;
    if (!KnownCustomer(customer) && !(msi && hi == 0x02))
        return false;
    // What each of the chip's 32 monitoring slots follows: 0x20 is Intel's PECI, 0x42..0x49 AMD's TSI
    // (0x46 is the address a CPU has)
    uint8_t follows[32] = {};
    int cpu = -1;
    for (unsigned i = 0; i < 32; i++) {
        unsigned v = 0;
        if (!EcIn(bus, 0x1A0 + i, v))
            return false;
        follows[i] = uint8_t(v & 0x7F);
    }
    for (int i = 0; i < 32; i++) {
        const uint8_t f = follows[i];
        if (amd_cpu ? f == 0x46 || (f >= 0x42 && f <= 0x49 && cpu < 0) : f == 0x20 && cpu < 0)
            cpu = i;
    }
    auto add = [&](int i) { inputs[input_count++] = { uint16_t(0x100 + 2 * i), uint16_t(0x1A0 + i), follows[i] }; };
    if (cpu >= 0)
        add(cpu);
    cpu_input = cpu >= 0;
    for (int i = 0; i < 32 && input_count < memsensors::max_temps; i++)
        if (i != cpu && follows[i] >= 0x01 && follows[i] <= 0x5F) // (from 0x60 on: voltages)
            add(i);
    return true;
}

// ---- Reading ----

bool SuperIo::Read(Lpc& bus, Readings& out) const
{
    out = Readings();
    out.cpu = board.cpu_fan;
    out.pump = board.pump;
    bool ok = true;
    if (ite) {
        ReadIte(bus, out);
    } else {
        ok = nuvoton != Nuvoton::None && OpenPorts(bus, true);
        if (ok)
            ok = nuvoton == Nuvoton::Nct6775 ? ReadNct6775(bus, out) : ReadNct6683(bus, out);
        if (nuvoton != Nuvoton::None)
            OpenPorts(bus, false);
    }
    if (out.cpu >= out.fans)
        out.cpu = memsensors::no_cpu_fan;
    if (out.pump >= out.fans)
        out.pump = memsensors::no_index;
    if (out.cpu_temp >= out.temps)
        out.cpu_temp = memsensors::no_index;
    return ok;
}

/// A fan control's current value in percent, or no_percent: what LibreHardwareMonitor's
/// IT87XX.Update reads for its Controls. Reads only.
uint8_t SuperIo::ItePercent(Lpc& bus, uint32_t i) const
{
    unsigned control = 0, duty = 0;
    if (!ControllerIn(bus, IteControl(*ite, i), control))
        return memsensors::no_percent;
    if (control & 0x80)
        return memsensors::no_percent; // the chip's own automatic control: not reported (as in LibreHardwareMonitor)
    if (!ite->duty_regs)
        return uint8_t(((control & 0x7F) * 100 + 63) / 127); // 7-bit value, rounded
    if (!ControllerIn(bus, ite_duty[i], duty))
        return memsensors::no_percent;
    return uint8_t((duty * 100 + 127) / 255); // 8-bit duty, rounded
}

/// Every tachometer, the fan controls' values and the temperature inputs: reads only
void SuperIo::ReadIte(Lpc& bus, Readings& out) const
{
    out.fans = ite->fans;
    out.temps = ite->temps;
    out.cpu_temp = board.cpu_temp;
    out.temp_enable = temp_enable;
    out.temp_ifsel = temp_ifsel;
    // On the chips with an ON/OFF mode, which of fan outputs 1-3 are in it (once a burst)
    unsigned main_control = 0;
    bool main_control_read = !ite->on_off || ControllerIn(bus, ite_main_control, main_control);
    for (uint32_t i = 0; i < ite->fans; i++) {
        if (fan_off[i])
            continue;
        unsigned lo = 0, hi = 0;
        uint8_t low_reg = i == 5 && ite->alt_regs ? 0x93 : kTachLow[i];
        uint8_t high_reg = i == 5 && ite->alt_regs ? 0x94 : kTachHigh[i];
        if (!ControllerIn(bus, low_reg, lo) || !ControllerIn(bus, high_reg, hi))
            continue;
        // LibreHardwareMonitor's formula: 1.35 MHz over twice the count; all ones is a stopped
        // fan, a count this small is no fan at all
        unsigned count = lo | hi << 8;
        if (count == 0xFFFF)
            out.rpm[i] = 0;
        else if (count > 0x3F)
            out.rpm[i] = uint16_t((1350000u + count) / (2u * count));
        // Its control, numbered as the tachometer is (as the board table pairs them); none for
        // an output in ON/OFF mode (full speed), or when register 0x13 couldn't be read
        bool full_speed = ite->on_off && i < 3 && (!main_control_read || !(main_control & (1u << i)));
        if (i < ite->controls && !board.controls_unpaired && !full_speed)
            out.percent[i] = ItePercent(bus, i);
    }
    // Each input a signed byte in degrees; above 0 and below 127 counts (IT87XX.Update)
    for (uint32_t i = 0; i < ite->temps && i < memsensors::max_temps; i++) {
        unsigned v = 0;
        if (ControllerIn(bus, kTempBase + i, v))
            out.temp[i] = Believable(v);
    }
}

bool SuperIo::ReadNct6775(Lpc& bus, Readings& out) const
{
    Banked chip(bus, port);
    // Its mark on every reading: ports shut again, or a chip reset by a sleep, read as something else
    if (!chip.IsNuvoton())
        return false;
    out.fans = family->fans;
    for (uint32_t i = 0; i < family->fans; i++) {
        unsigned v = 0;
        if (family->counts) {
            // 13 bits, the low five in the second byte; all ones is a stopped fan
            if (chip.InWord(kNctCount[i], v)) {
                unsigned count = (v & 0xFF1F) == 0xFF1F ? 0 : (v & 0x1F) | (v & 0xFF00) >> 3;
                unsigned speed = count ? 1350000u / count : 0;
                if (speed <= memsensors::max_rpm)
                    out.rpm[i] = uint16_t(speed);
            }
        } else if (chip.InWord(kNctRpm[i], v) && v <= memsensors::max_rpm) {
            out.rpm[i] = uint16_t(v);
        }
        if ((i < 5 || family->id >= kNctSixthPwm) && chip.In(kNctPwm[i], v))
            out.percent[i] = uint8_t((v * 100 + 127) / 255);
    }
    out.temps = input_count;
    out.cpu_temp = cpu_input ? 0 : memsensors::no_index;
    for (uint32_t i = 0; i < input_count; i++) {
        unsigned source = 0, v = 0;
        // (what feeds it is checked again: the board may have pointed it elsewhere)
        if ((!inputs[i].source || (chip.In(inputs[i].source, source) && (source & 0x1F) == inputs[i].want)) && chip.In(inputs[i].value, v))
            out.temp[i] = Believable(v);
    }
    return true;
}

bool SuperIo::ReadNct6683(Lpc& bus, Readings& out) const
{
    unsigned running = 0;
    if (!EcIn(bus, 0x180, running) || running == 0xFF || !(running & 0x80))
        return false;
    out.fans = memsensors::max_fans;
    for (uint32_t i = 0; i < out.fans; i++) {
        unsigned hi = 0, lo = 0, pwm = 0;
        if (EcIn(bus, 0x140 + 2 * i, hi) && EcIn(bus, 0x141 + 2 * i, lo) && (hi << 8 | lo) <= memsensors::max_rpm)
            out.rpm[i] = uint16_t(hi << 8 | lo);
        // Which output drives which header is known on MSI's boards only
        if (msi && EcIn(bus, 0x160 + i, pwm))
            out.percent[i] = uint8_t((pwm * 100 + 127) / 255);
    }
    out.temps = input_count;
    out.cpu_temp = cpu_input ? 0 : memsensors::no_index;
    for (uint32_t i = 0; i < input_count; i++) {
        unsigned source = 0, v = 0;
        if (EcIn(bus, inputs[i].source, source) && (source & 0x7F) == inputs[i].want && EcIn(bus, inputs[i].value, v))
            out.temp[i] = Believable(v);
    }
    return true;
}

} // namespace sensors
