// SPDX-License-Identifier: MPL-2.0
// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of
// the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Derived from LibreHardwareMonitor's LibreHardwareMonitorLib/Hardware/Motherboard/SuperIOHardware.cs
// (GetIteConfigurationsB) and Identification.cs, at its master of 2026-11-11 (commit 9e2d677),
// https://github.com/LibreHardwareMonitor/LibreHardwareMonitor.
// Copyright (C) LibreHardwareMonitor and Contributors.
// Partial Copyright (C) Michael Möller <mmoeller@openhardwaremonitor.org> and Contributors.
// What was done to it (by Lightswitch's contributors): each board's fan, fan control and temperature
// names were reduced to indexes, and its Model to the BIOS board names Identification.cs matches.
//
// The sensor helper's board table, included by superio.cpp inside kIteBoards: maker, board name as
// the BIOS reports it (upper case), the CPU temperature input, the CPU fan header, the CPU's second
// header (-1: none), whether the fan controls are paired with other headers, and which headers the
// table names as plain case fans with a control of the same name (one bit each: "System Fan #1" and the
// like, never one that may drive a pump, the power supply's or the chipset's). Each line names the
// Model and the line of its case in SuperIOHardware.cs.
    { Maker::ASUS, L"PRIME X370-PRO", 0, 0, 4, false, 0x00 }, // PRIME_X370_PRO, line 1407
    { Maker::ASUS, L"TUF X470-PLUS GAMING", 0, 0, -1, false, 0x00 }, // TUF_X470_PLUS_GAMING, line 1441
    { Maker::ASUS, L"ROG STRIX B450-F GAMING", 0, 0, -1, false, 0x00 }, // ROG_STRIX_B450_F_GAMING, line 1441
    { Maker::ASUS, L"ROG ZENITH EXTREME", 0, 0, -1, false, 0x00 }, // ROG_ZENITH_EXTREME, line 1470
    { Maker::ASUS, L"ROG STRIX X470-I GAMING", 0, 0, -1, false, 0x00 }, // ROG_STRIX_X470_I, line 1499
    { Maker::ASUS, L"TUF GAMING B450-PLUS II", 0, 0, 5, false, 0x00 }, // TUF_GAMING_B450_PLUS_II, line 1524
    { Maker::ECS, L"A890GXM-A", 0, 0, -1, false, 0x00 }, // A890GXM_A, line 1587
    { Maker::Gigabyte, L"H61M-DS2 REV 1.2", 2, 0, -1, false, 0x00 }, // H61M_DS2_REV_1_2, line 1631
    { Maker::Gigabyte, L"H61M-USB3-B3 REV 2.0", 2, 0, -1, false, 0x00 }, // H61M_USB3_B3_REV_2_0, line 1631
    { Maker::Gigabyte, L"H67A-UD3H-B3", 2, 0, -1, false, 0x00 }, // H67A_UD3H_B3, line 1646
    { Maker::Gigabyte, L"H67A-USB3-B3", 2, 0, -1, false, 0x00 }, // H67A_USB3_B3, line 1646
    { Maker::Gigabyte, L"B75M-D3H", 2, 0, -1, true, 0x02 }, // B75M_D3H, line 1664
    { Maker::Gigabyte, L"970A-DS3P", 1, 0, -1, false, 0x06 }, // _970A_DS3P, line 1683
    { Maker::Gigabyte, L"970A-DS3P FX", 1, 0, -1, false, 0x06 }, // _970A_DS3P, line 1683
    { Maker::Gigabyte, L"H81M-HD3", 2, 0, -1, false, 0x02 }, // H81M_HD3, line 1704
    { Maker::Gigabyte, L"H97-D3H-CF", 2, 0, 1, false, 0x1C }, // H97_D3H, line 1723
    { Maker::Gigabyte, L"Z170N-WIFI-CF", 2, 0, -1, false, 0x02 }, // Z170N_WIFI, line 1751
    { Maker::Gigabyte, L"AX370-GAMING K7", 2, 0, -1, false, 0x00 }, // AX370_Gaming_K7, line 1779
    { Maker::Gigabyte, L"AX370-GAMING 5", 2, 0, -1, false, 0x00 }, // AX370_Gaming_5, line 1779
    { Maker::Gigabyte, L"AB350-GAMING 3-CF", 2, 0, -1, false, 0x00 }, // AB350_Gaming_3, line 1779
    { Maker::Gigabyte, L"X399 AORUS GAMING 7", 2, 0, -1, false, 0x00 }, // X399_AORUS_Gaming_7, line 1807
    { Maker::Gigabyte, L"B450 AORUS PRO", 2, 0, 4, false, 0x0E }, // B450_AORUS_PRO, line 1832
    { Maker::Gigabyte, L"B450 AORUS PRO WIFI", 2, 0, 4, false, 0x0E }, // B450_AORUS_PRO, line 1832
    { Maker::Gigabyte, L"B450 GAMING X", 2, 0, -1, false, 0x0E }, // B450_GAMING_X, line 1861
    { Maker::Gigabyte, L"B450 AORUS ELITE", 2, 0, -1, false, 0x0E }, // B450_AORUS_ELITE, line 1861
    { Maker::Gigabyte, L"B450 AORUS ELITE V2", 2, 0, -1, false, 0x0E }, // B450_AORUS_ELITE, line 1861
    { Maker::Gigabyte, L"B450M AORUS ELITE", 2, 0, -1, false, 0x0E }, // B450M_AORUS_ELITE, line 1861
    { Maker::Gigabyte, L"B450M AORUS ELITE-CF", 2, 0, -1, false, 0x0E }, // B450M_AORUS_ELITE, line 1861
    { Maker::Gigabyte, L"B450M GAMING", 2, 0, -1, false, 0x06 }, // B450M_GAMING, line 1890
    { Maker::Gigabyte, L"B450M GAMING-CF", 2, 0, -1, false, 0x06 }, // B450M_GAMING, line 1890
    { Maker::Gigabyte, L"B450M AORUS M", 2, 0, -1, false, 0x06 }, // B450_AORUS_M, line 1890
    { Maker::Gigabyte, L"B450M AORUS M-CF", 2, 0, -1, false, 0x06 }, // B450_AORUS_M, line 1890
    { Maker::Gigabyte, L"B450M I AORUS PRO WIFI", 2, 0, -1, false, 0x02 }, // B450_I_AORUS_PRO_WIFI, line 1915
    { Maker::Gigabyte, L"B450M I AORUS PRO WIFI-CF", 2, 0, -1, false, 0x02 }, // B450_I_AORUS_PRO_WIFI, line 1915
    { Maker::Gigabyte, L"B450M DS3H", 2, 0, -1, false, 0x02 }, // B450M_DS3H, line 1915
    { Maker::Gigabyte, L"B450M DS3H WIFI", 2, 0, -1, false, 0x02 }, // B450M_DS3H, line 1915
    { Maker::Gigabyte, L"B450M DS3H-CF", 2, 0, -1, false, 0x02 }, // B450M_DS3H, line 1915
    { Maker::Gigabyte, L"B450M DS3H WIFI-CF", 2, 0, -1, false, 0x02 }, // B450M_DS3H, line 1915
    { Maker::Gigabyte, L"B450M DS3H V2", 2, 0, -1, false, 0x02 }, // B450M_DS3H, line 1915
    { Maker::Gigabyte, L"B450M DS3H V2-CF", 2, 0, -1, false, 0x02 }, // B450M_DS3H, line 1915
    { Maker::Gigabyte, L"B450M S2H", 2, 0, -1, false, 0x02 }, // B450M_S2H, line 1915
    { Maker::Gigabyte, L"B450M S2H V2", 2, 0, -1, false, 0x02 }, // B450M_S2H, line 1915
    { Maker::Gigabyte, L"B450M S2H-CF", 2, 0, -1, false, 0x02 }, // B450M_S2H, line 1915
    { Maker::Gigabyte, L"B450M S2H V2-CF", 2, 0, -1, false, 0x02 }, // B450M_S2H, line 1915
    { Maker::Gigabyte, L"B450M H", 2, 0, -1, false, 0x02 }, // B450M_H, line 1915
    { Maker::Gigabyte, L"B450M H-CF", 2, 0, -1, false, 0x02 }, // B450M_H, line 1915
    { Maker::Gigabyte, L"B450M K", 2, 0, -1, false, 0x02 }, // B450M_K, line 1915
    { Maker::Gigabyte, L"B450M K-CF", 2, 0, -1, false, 0x02 }, // B450M_K, line 1915
    { Maker::Gigabyte, L"X470 AORUS GAMING 7 WIFI-CF", 2, 0, -1, false, 0x00 }, // X470_AORUS_GAMING_7_WIFI, line 1941
    { Maker::Gigabyte, L"B560M AORUS ELITE", 2, 0, 4, false, 0x0E }, // B560M_AORUS_ELITE, line 1968
    { Maker::Gigabyte, L"B560M AORUS PRO", 2, 0, 4, false, 0x0E }, // B560M_AORUS_PRO, line 1968
    { Maker::Gigabyte, L"B560M AORUS PRO AX", 2, 0, 4, false, 0x0E }, // B560M_AORUS_PRO_AX, line 1968
    { Maker::Gigabyte, L"B560I AORUS PRO AX", 2, 0, 4, false, 0x0E }, // B560I_AORUS_PRO_AX, line 1968
    { Maker::Gigabyte, L"B650 EAGLE AX", 2, 0, 4, false, 0x0E }, // B650_EAGLE_AX, line 2001
    { Maker::Gigabyte, L"B650 AORUS ELITE", 2, 0, 5, false, 0x0E }, // B650_AORUS_ELITE, line 2001
    { Maker::Gigabyte, L"B650 AORUS ELITE AX", 2, 0, 5, false, 0x0E }, // B650_AORUS_ELITE_AX, line 2001
    { Maker::Gigabyte, L"B650 AORUS ELITE V2", 2, 0, 5, false, 0x0E }, // B650_AORUS_ELITE_V2, line 2001
    { Maker::Gigabyte, L"B650 AORUS ELITE AX V2", 2, 0, 5, false, 0x0E }, // B650_AORUS_ELITE_AX_V2, line 2001
    { Maker::Gigabyte, L"B650 AORUS ELITE AX ICE", 2, 0, 5, false, 0x0E }, // B650_AORUS_ELITE_AX_ICE, line 2001
    { Maker::Gigabyte, L"B650 GAMING X AX", 2, 0, 5, false, 0x0E }, // B650_GAMING_X_AX, line 2001
    { Maker::Gigabyte, L"B650E AORUS ELITE AX ICE", 2, 0, 5, false, 0x0E }, // B650E_AORUS_ELITE_AX_ICE, line 2001
    { Maker::Gigabyte, L"B650M AORUS PRO", 2, 0, 5, false, 0x0E }, // B650M_AORUS_PRO, line 2001
    { Maker::Gigabyte, L"B650M AORUS PRO AX", 2, 0, 5, false, 0x0E }, // B650M_AORUS_PRO_AX, line 2001
    { Maker::Gigabyte, L"B650M AORUS ELITE", 2, 0, 5, false, 0x0E }, // B650M_AORUS_ELITE, line 2001
    { Maker::Gigabyte, L"B650M AORUS ELITE AX", 2, 0, 5, false, 0x0E }, // B650M_AORUS_ELITE_AX, line 2001
    { Maker::Gigabyte, L"B650I AX", 2, 0, -1, false, 0x06 }, // B650I_AX, line 2061
    { Maker::Gigabyte, L"A620I AX", 2, 0, -1, false, 0x06 }, // B650I_AX, line 2061
    { Maker::Gigabyte, L"A320M-S2H-CF", 2, 0, -1, false, 0x02 }, // A320M_S2H_CF, line 2085
    { Maker::Gigabyte, L"B360M H", 2, 0, -1, false, 0x02 }, // B360M_H, line 2109
    { Maker::Gigabyte, L"B360 AORUS GAMING 3 WIFI-CF", 2, 0, 4, false, 0x06 }, // B360_AORUS_GAMING_3_WIFI_CF, line 2129
    { Maker::Gigabyte, L"X570 AORUS MASTER", 2, 0, 4, false, 0x06 }, // X570_AORUS_MASTER, line 2158
    { Maker::Gigabyte, L"X570 AORUS ULTRA", 2, 0, 4, false, 0x06 }, // X570_AORUS_ULTRA, line 2158
    { Maker::Gigabyte, L"X570 AORUS PRO", 2, 0, 4, false, 0x06 }, // X570_AORUS_PRO, line 2188
    { Maker::Gigabyte, L"X570 GAMING X", 2, 0, 4, false, 0x06 }, // X570_GAMING_X, line 2217
    { Maker::Gigabyte, L"Z390 M GAMING-CF", 2, 0, -1, false, 0x0E }, // Z390_M_GAMING, line 2244
    { Maker::Gigabyte, L"Z390 AORUS ULTRA", 2, 0, -1, false, 0x0E }, // Z390_AORUS_ULTRA, line 2244
    { Maker::Gigabyte, L"Z390 UD", 2, 0, -1, false, 0x0E }, // Z390_UD, line 2244
    { Maker::Gigabyte, L"Z390 AORUS PRO-CF", 2, 0, 4, false, 0x0E }, // Z390_AORUS_PRO, line 2275
    { Maker::Gigabyte, L"Z790 UD", 2, 0, 4, false, 0x06 }, // Z790_UD, line 2306
    { Maker::Gigabyte, L"Z790 UD AC", 2, 0, 4, false, 0x06 }, // Z790_UD_AC, line 2306
    { Maker::Gigabyte, L"Z790 GAMING X", 2, 0, 5, false, 0x0E }, // Z790_GAMING_X, line 2336
    { Maker::Gigabyte, L"Z790 GAMING X AX", 2, 0, 5, false, 0x0E }, // Z790_GAMING_X_AX, line 2336
    { Maker::Gigabyte, L"Z790 AORUS PRO X", 2, 0, 4, false, 0x06 }, // Z790_AORUS_PRO_X, line 2368
    { Maker::Gigabyte, L"Z790 AORUS PRO X WIFI7", 2, 0, 4, false, 0x06 }, // Z790_AORUS_PRO_X, line 2368
    { Maker::Gigabyte, L"Z690 AORUS PRO", 2, 0, 4, false, 0x06 }, // Z690_AORUS_PRO, line 2368
    { Maker::Gigabyte, L"Z690 AORUS ULTRA", 2, 0, 4, false, 0x06 }, // Z690_AORUS_ULTRA, line 2368
    { Maker::Gigabyte, L"Z690 AORUS MASTER", 2, 0, 4, false, 0x06 }, // Z690_AORUS_MASTER, line 2368
    { Maker::Gigabyte, L"X870 AORUS ELITE WIFI7", 2, 0, 4, false, 0x0E }, // X870_AORUS_ELITE_WIFI7, line 2400
    { Maker::Gigabyte, L"X870 AORUS ELITE WIFI7 ICE", 2, 0, 4, false, 0x0E }, // X870_AORUS_ELITE_WIFI7_ICE, line 2400
    { Maker::Gigabyte, L"Z690 GAMING X DDR4", 2, 0, 4, false, 0x0E }, // Z690_GAMING_X_DDR4, line 2430
    { Maker::Gigabyte, L"Z68A-D3H-B3", 2, 0, -1, false, 0x00 }, // Z68A_D3H_B3, line 2451
    { Maker::Gigabyte, L"P67A-UD3-B3", 2, 0, -1, false, 0x00 }, // P67A_UD3_B3, line 2469
    { Maker::Gigabyte, L"P67A-UD3R-B3", 2, 0, -1, false, 0x00 }, // P67A_UD3R_B3, line 2469
    { Maker::Gigabyte, L"P67A-UD4-B3", 2, 0, -1, false, 0x00 }, // P67A_UD4_B3, line 2469
    { Maker::Gigabyte, L"Z68AP-D3", 2, 0, -1, false, 0x00 }, // Z68AP_D3, line 2469
    { Maker::Gigabyte, L"Z68X-UD3H-B3", 2, 0, -1, false, 0x00 }, // Z68X_UD3H_B3, line 2469
    { Maker::Gigabyte, L"Z68XP-UD3R", 2, 0, -1, false, 0x00 }, // Z68XP_UD3R, line 2469
    { Maker::Gigabyte, L"Z68X-UD7-B3", 1, 0, -1, false, 0x00 }, // Z68X_UD7_B3, line 2492
    { Maker::Gigabyte, L"X79-UD3", 1, 0, -1, false, 0x06 }, // X79_UD3, line 2512
    { Maker::Gigabyte, L"B550 AORUS MASTER", 2, 0, 4, false, 0x0E }, // B550_AORUS_MASTER, line 2536
    { Maker::Gigabyte, L"B550 AORUS PRO", 2, 0, 4, false, 0x0E }, // B550_AORUS_PRO, line 2536
    { Maker::Gigabyte, L"B550 AORUS PRO V2", 2, 0, 4, false, 0x0E }, // B550_AORUS_PRO, line 2536
    { Maker::Gigabyte, L"B550 AORUS PRO AC", 2, 0, 4, false, 0x0E }, // B550_AORUS_PRO_AC, line 2536
    { Maker::Gigabyte, L"B550 AORUS PRO AX", 2, 0, 4, false, 0x0E }, // B550_AORUS_PRO_AX, line 2536
    { Maker::Gigabyte, L"B550 VISION D", 2, 0, 4, false, 0x0E }, // B550_VISION_D, line 2536
    { Maker::Gigabyte, L"B550 VISION D-P", 2, 0, 4, false, 0x0E }, // B550_VISION_D, line 2536
    { Maker::Gigabyte, L"B550 AORUS ELITE", 2, 0, 4, false, 0x0E }, // B550_AORUS_ELITE, line 2569
    { Maker::Gigabyte, L"B550 AORUS ELITE V2", 2, 0, 4, false, 0x0E }, // B550_AORUS_ELITE, line 2569
    { Maker::Gigabyte, L"B550 AORUS ELITE AX", 2, 0, 4, false, 0x0E }, // B550_AORUS_ELITE_AX, line 2569
    { Maker::Gigabyte, L"B550 AORUS ELITE AX V2", 2, 0, 4, false, 0x0E }, // B550_AORUS_ELITE_AX, line 2569
    { Maker::Gigabyte, L"B550 AORUS ELITE AX V3", 2, 0, 4, false, 0x0E }, // B550_AORUS_ELITE_AX, line 2569
    { Maker::Gigabyte, L"B550 GAMING X", 2, 0, 4, false, 0x0E }, // B550_GAMING_X, line 2569
    { Maker::Gigabyte, L"B550 GAMING X V2", 2, 0, 4, false, 0x0E }, // B550_GAMING_X, line 2569
    { Maker::Gigabyte, L"B550 UD AC", 2, 0, 4, false, 0x0E }, // B550_UD_AC, line 2569
    { Maker::Gigabyte, L"B550 UD AC-Y1", 2, 0, 4, false, 0x0E }, // B550_UD_AC, line 2569
    { Maker::Gigabyte, L"B550M AORUS PRO", 2, 0, 4, false, 0x0E }, // B550M_AORUS_PRO, line 2569
    { Maker::Gigabyte, L"B550M AORUS PRO-P", 2, 0, 4, false, 0x0E }, // B550M_AORUS_PRO, line 2569
    { Maker::Gigabyte, L"B550M AORUS PRO AX", 2, 0, 4, false, 0x0E }, // B550M_AORUS_PRO_AX, line 2569
    { Maker::Gigabyte, L"B550I AORUS PRO AX", 2, 0, -1, false, 0x06 }, // B550I_AORUS_PRO_AX, line 2603
    { Maker::Gigabyte, L"B550M AORUS ELITE", 2, 0, -1, false, 0x06 }, // B550M_AORUS_ELITE, line 2603
    { Maker::Gigabyte, L"B550M GAMING", 2, 0, -1, false, 0x06 }, // B550M_GAMING, line 2603
    { Maker::Gigabyte, L"B550M DS3H", 2, 0, -1, false, 0x06 }, // B550M_DS3H, line 2603
    { Maker::Gigabyte, L"B550M DS3H AC", 2, 0, -1, false, 0x06 }, // B550M_DS3H_AC, line 2603
    { Maker::Gigabyte, L"B550M S2H", 2, 0, -1, false, 0x06 }, // B550M_S2H, line 2603
    { Maker::Gigabyte, L"B550M H", 2, 0, -1, false, 0x06 }, // B550M_H, line 2603
    { Maker::Gigabyte, L"B660 DS3H DDR4-Y1", 2, 0, 4, false, 0x06 }, // B660_DS3H_DDR4, line 2633
    { Maker::Gigabyte, L"B660 DS3H DDR4", 2, 0, 4, false, 0x06 }, // B660_DS3H_DDR4, line 2633
    { Maker::Gigabyte, L"B660 DS3H AC DDR4-Y1", 2, 0, 4, false, 0x06 }, // B660_DS3H_AC_DDR4, line 2633
    { Maker::Gigabyte, L"B660 DS3H AC DDR4", 2, 0, 4, false, 0x06 }, // B660_DS3H_AC_DDR4, line 2633
    { Maker::Gigabyte, L"B660M DS3H AX DDR4", 0, 0, -1, false, 0x1C }, // B660M_DS3H_AX_DDR4, line 2663
    { Maker::Gigabyte, L"X670E AORUS XTREME", 2, 0, 4, false, 0x0E }, // X670E_AORUS_XTREME, line 2688
    { Maker::Gigabyte, L"X870E AORUS PRO", 2, 0, 4, false, 0x0E }, // X870E_AORUS_PRO, line 2688
    { Maker::Gigabyte, L"X870E AORUS PRO ICE", 2, 0, 4, false, 0x0E }, // X870E_AORUS_PRO_ICE, line 2688
    { Maker::Gigabyte, L"X870E AORUS XTREME AI TOP", 2, 0, 4, false, 0x0E }, // X870E_AORUS_XTREME_AI_TOP, line 2688
    { Maker::Gigabyte, L"X670 AORUS ELITE AX", 2, 0, 4, false, 0x0E }, // X670_AORUS_ELITE_AX, line 2720
    { Maker::Biostar, L"B660GTN", 2, 1, 2, false, 0x10 }, // B660GTN, line 2778
    { Maker::Biostar, L"X670E VALKYRIE", 0, 0, 1, false, 0x00 }, // X670E_Valkyrie, line 2805
    { Maker::Shuttle, L"FH67", 1, 1, -1, false, 0x00 }, // FH67, line 2859
