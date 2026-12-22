// SPDX-License-Identifier: MPL-2.0
// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of
// the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Derived from LibreHardwareMonitor's LibreHardwareMonitorLib/Hardware/Motherboard/SuperIOHardware.cs
// (GetNuvotonConfigurationF and GetNuvotonConfigurationD) and Identification.cs, at its master of
// 2026-12-22 (commit ca27553), https://github.com/LibreHardwareMonitor/LibreHardwareMonitor.
// Copyright (C) LibreHardwareMonitor and Contributors.
// Partial Copyright (C) Michael Moeller <mmoeller@openhardwaremonitor.org> and Contributors.
// What was done to it (by Lightswitch's contributors): each board's fan names were reduced to two
// indexes, and its Model to the BIOS board names Identification.cs matches.
//
// The sensor helper's table of boards with a Nuvoton chip of the NCT6775 family, included by
// superio.cpp inside kNuvotonBoards: maker, board name as the BIOS reports it (upper case), the CPU
// fan's tachometer, the CPU's second header (-1: none named). A board that isn't here gets the
// chip's own name for the input: its second tachometer is the pin called CPUFANIN.
    { Maker::ASUS, L"P8P67", 1, -1 }, // P8P67, line 3280
    { Maker::ASUS, L"P8P67 REV 3.1", 1, -1 }, // P8P67, line 3280
    { Maker::ASUS, L"P8P67 EVO", 1, -1 }, // P8P67_EVO, line 3281
    { Maker::ASUS, L"P8P67 PRO", 1, -1 }, // P8P67_PRO, line 3282
    { Maker::ASUS, L"P8P67-M PRO", 1, -1 }, // P8P67_M_PRO, line 3303
    { Maker::ASRock, L"H61M-DGS", 1, -1 }, // H61M_DGS, line 3390
    { Maker::ASRock, L"B85M-DGS", 1, -1 }, // B85M_DGS, line 3411
    { Maker::ASRock, L"AB350 PRO4", 1, 2 }, // AB350_Pro4, line 3547
    { Maker::ASRock, L"AB350M PRO4", 1, 2 }, // AB350M_Pro4, line 3548
    { Maker::ASRock, L"AB350M", 1, 2 }, // AB350M, line 3549
    { Maker::ASRock, L"FATAL1TY AB350 GAMING K4", 1, 2 }, // Fatal1ty_AB350_Gaming_K4, line 3550
    { Maker::ASRock, L"AB350M-HDV", 1, 2 }, // AB350M_HDV, line 3551
    { Maker::ASRock, L"B450 STEEL LEGEND", 1, 2 }, // B450_Steel_Legend, line 3552
    { Maker::ASRock, L"B450M STEEL LEGEND", 1, 2 }, // B450M_Steel_Legend, line 3553
    { Maker::ASRock, L"B450 PRO4", 1, 2 }, // B450_Pro4, line 3554
    { Maker::ASRock, L"B450M PRO4", 1, 2 }, // B450M_Pro4, line 3555
    { Maker::ASRock, L"B450M PRO4 R2.0", 1, 3 }, // B450M_Pro4_R2_0, line 3593
    { Maker::ASRock, L"B550M PRO4", 1, 2 }, // B550M_Pro4, line 3627
    { Maker::ASRock, L"X570 TAICHI", 1, -1 }, // X570_Taichi, line 3689
    { Maker::ASRock, L"X570 PHANTOM GAMING-ITX/TB3", 0, -1 }, // X570_Phantom_Gaming_ITX, line 3728
    { Maker::ASRock, L"Z690 EXTREME WIFI 6E", 1, -1 }, // Z690_Extreme, line 3759
    { Maker::ASRock, L"Z690 EXTREME", 1, -1 }, // Z690_Extreme, line 3759
    { Maker::ASRock, L"Z690 STEEL LEGEND WIFI 6E", 1, -1 }, // Z690_Steel_Legend, line 3796
    { Maker::ASRock, L"Z690 STEEL LEGEND", 1, -1 }, // Z690_Steel_Legend, line 3796
    { Maker::ASRock, L"Z790 PRO RS", 1, -1 }, // Z790_Pro_RS, line 3834
    { Maker::ASRock, L"Z790 PRO RS WIFI", 1, -1 }, // Z790_Pro_RS, line 3834
    { Maker::ASRock, L"X570 PHANTOM GAMING 4", 1, -1 }, // X570_Phantom_Gaming_4, line 3871
    { Maker::ASRock, L"Z790 NOVA WIFI", 1, -1 }, // Z790_Nova_WiFi, line 3959
    { Maker::ASRock, L"B650M-C", 1, -1 }, // B650M_C, line 4009
    { Maker::ASRock, L"B650M-CW", 1, -1 }, // B650M_C, line 4009
    { Maker::ASRock, L"B650M-CX", 1, -1 }, // B650M_C, line 4009
    { Maker::ASRock, L"B650M-CWX", 1, -1 }, // B650M_C, line 4009
    { Maker::ASRock, L"B850M STEEL LEGEND WIFI", 1, 0 }, // B850M_STEEL_LEGEND_WIFI, line 4040
    { Maker::ASRock, L"X870E TAICHI", 1, 3 }, // X870E_TAICHI, line 4067
    { Maker::ASRock, L"X870E TAICHI LITE", 1, 3 }, // X870E_TAICHI, line 4067
    { Maker::ASRock, L"X870E NOVA WIFI", 1, 3 }, // X870E_NOVA_WIFI, line 4098
    { Maker::ASUS, L"P8Z77-V", 1, -1 }, // P8Z77_V, line 4238
    { Maker::ASUS, L"ROG MAXIMUS X APEX", 1, 4 }, // ROG_MAXIMUS_X_APEX, line 4268
    { Maker::ASUS, L"Z170-A", 1, 5 }, // Z170_A, line 4304
    { Maker::ASUS, L"B150M-C", 1, -1 }, // B150M_C, line 4341
    { Maker::ASUS, L"B150M-C D3", 1, -1 }, // B150M_C_D3, line 4342
    { Maker::ASUS, L"TUF GAMING X570-PLUS (WI-FI)", 1, 6 }, // TUF_GAMING_X570_PLUS_WIFI, line 4373
    { Maker::ASUS, L"TUF GAMING B760M-PLUS WIFI D4", 1, 2 }, // TUF_GAMING_B760M_PLUS_WIFI_D4, line 4453
    { Maker::ASUS, L"ROG CROSSHAIR VIII HERO", 1, 6 }, // ROG_CROSSHAIR_VIII_HERO, line 4492
    { Maker::ASUS, L"ROG CROSSHAIR VIII HERO (WI-FI)", 1, 6 }, // ROG_CROSSHAIR_VIII_HERO_WIFI, line 4493
    { Maker::ASUS, L"ROG CROSSHAIR VIII DARK HERO", 1, 6 }, // ROG_CROSSHAIR_VIII_DARK_HERO, line 4494
    { Maker::ASUS, L"ROG CROSSHAIR VIII FORMULA", 1, 6 }, // ROG_CROSSHAIR_VIII_FORMULA, line 4495
    { Maker::ASUS, L"ROG MAXIMUS XI FORMULA", 1, 6 }, // ROG_MAXIMUS_XI_FORMULA, line 4551
    { Maker::ASUS, L"ROG MAXIMUS XI HERO", 1, 6 }, // ROG_MAXIMUS_XI_HERO, line 4552
    { Maker::ASUS, L"ROG MAXIMUS XI HERO (WI-FI)", 1, 6 }, // ROG_MAXIMUS_XI_HERO, line 4552
    { Maker::ASUS, L"ROG MAXIMUS XII FORMULA", 1, 6 }, // ROG_MAXIMUS_XII_Z490_FORMULA, line 4591
    { Maker::ASUS, L"ROG MAXIMUS X HERO (WI-FI AC)", 1, 4 }, // ROG_MAXIMUS_X_HERO_WIFI_AC, line 4634
    { Maker::ASUS, L"ROG MAXIMUS Z690 FORMULA", 1, 6 }, // ROG_MAXIMUS_Z690_FORMULA, line 4668
    { Maker::ASUS, L"ROG MAXIMUS Z690 HERO", 1, 6 }, // ROG_MAXIMUS_Z690_HERO, line 4711
    { Maker::ASUS, L"ROG MAXIMUS Z690 EXTREME GLACIAL", 1, -1 }, // ROG_MAXIMUS_Z690_EXTREME_GLACIAL, line 4756
    { Maker::ASUS, L"ROG MAXIMUS Z790 DARK HERO", 1, 6 }, // ROG_MAXIMUS_Z790_DARK_HERO, line 4831
    { Maker::ASUS, L"ROG STRIX B760-I GAMING WIFI", 1, 5 }, // ROG_STRIX_B760_I_GAMING_WIFI, line 4873
    { Maker::ASUS, L"ROG STRIX Z790-E GAMING WIFI II", 1, 6 }, // ROG_STRIX_Z790_E_GAMING_WIFI_II, line 4910
    { Maker::ASUS, L"TUF GAMING A620M-PLUS", 1, -1 }, // TUF_GAMING_A620M_PLUS, line 5135
    { Maker::ASUS, L"PRIME B650-PLUS", 1, 4 }, // PRIME_B650_PLUS, line 5176
    { Maker::ASUS, L"ROG STRIX X870E-E GAMING WIFI", 1, 6 }, // ROG_STRIX_X870E_E_GAMING_WIFI, line 5279
    { Maker::ASUS, L"ROG STRIX X870E-E GAMING WIFI7 R2", 1, 6 }, // ROG_STRIX_X870E_E_GAMING_WIFI, line 5279
    { Maker::ASUS, L"PRIME X870-P", 1, 6 }, // PRIME_X870_P, line 5330
    { Maker::ASUS, L"ROG STRIX X870-I GAMING WIFI", 1, 6 }, // ROG_STRIX_X870_I_GAMING_WIFI, line 5363
    { Maker::ASUS, L"ROG CROSSHAIR X870E APEX", 1, 6 }, // ROG_CROSSHAIR_X870E_APEX, line 5391
    { Maker::ASUS, L"ROG CROSSHAIR X870E HERO", 1, 6 }, // ROG_CROSSHAIR_X870E_HERO, line 5449
    { Maker::ASUS, L"PROART B760-CREATOR D4", 1, 5 }, // PROART_B760_CREATOR_D4, line 5507
    { Maker::ASUS, L"ROG STRIX B850-A GAMING WIFI", 0, 1 }, // ROG_STRIX_B850_A_GAMING_WIFI, line 5549
    { Maker::ASUS, L"TUF GAMING B850-BTF WIFI W", 0, 1 }, // TUF_GAMING_B850_BTF_WIFI_W, line 5550
    { Maker::ASUS, L"TUF GAMING X870-PRO WIFI7 W NEO", 1, 6 }, // TUF_GAMING_X870_PRO_WIFI7_W_NEO, line 5551
    { Maker::ASUS, L"ROG STRIX B850-E GAMING WIFI", 1, 6 }, // ROG_STRIX_B850_E_GAMING_WIFI, line 5599
    { Maker::ASUS, L"ROG STRIX B850-I GAMING WIFI", 1, 6 }, // ROG_STRIX_B850_I_GAMING_WIFI, line 5635
    { Maker::ASUS, L"TUF GAMING B850M-PLUS II", 1, 4 }, // TUF_GAMING_B850M_PLUS_II, line 5669
    { Maker::MSI, L"B360M PRO-VDH (MS-7B24)", 1, -1 }, // B360M_PRO_VDH, line 5743
    { Maker::MSI, L"B450-A PRO (MS-7B86)", 1, 0 }, // B450A_PRO, line 5771
    { Maker::MSI, L"Z270 PC MATE", 1, 0 }, // Z270_PC_MATE, line 5807
    { Maker::MSI, L"Z270 PC MATE (MS-7A72)", 1, 0 }, // Z270_PC_MATE, line 5807
    { Maker::MSI, L"MPG X570 GAMING PLUS (MS-7C37)", 1, 0 }, // X570_Gaming_Plus, line 5840
    { Maker::MSI, L"MEG X570 UNIFY", 1, 0 }, // X570_MS7C35, line 5885
    { Maker::MSI, L"MEG X570 UNIFY (MS-7C35)", 1, 0 }, // X570_MS7C35, line 5885
    { Maker::MSI, L"MEG X570 ACE", 1, 0 }, // X570_MS7C35, line 5885
    { Maker::MSI, L"MEG X570 ACE (MS-7C35)", 1, 0 }, // X570_MS7C35, line 5885
    { Maker::MSI, L"MPG Z390 GAMING EDGE AC (MS-7B17)", 1, 0 }, // Z390_GAMING_EDGE_AC, line 5932
