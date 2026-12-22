// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* Where the parts of the lighting engine meet: key colors with smart lights and scenes, and looks
 * that an earlier version changed (Lightswitch/lighting/Lighting.hpp, ReadyScenes.hpp,
 * LookAdoption.hpp). */

#include "lighting/LookAdoption.hpp"
#include "lighting/ReadyScenes.hpp"

#include <cstdio>

namespace {

using namespace lighting;

int failed = 0;

void Check(bool ok, const char* what)
{
    if (!ok) {
        failed++;
        std::printf("FAIL: engine: %s\n", what);
    }
}

void LooksFromEarlierVersions()
{
    using adoption::FollowsMain;
    Look main, level = main;
    main.color = level.color = 0x336699;
    level.brightness = 20;
    Check(FollowsMain(main, level) && FollowsMain(main, main), "the main look at the level of the device's own keys");
    Look own = level;
    own.color = 0xFF0000;
    Check(!FollowsMain(main, own), "a color somebody chose in a version that doesn't know the mark is his own");
    own = level;
    own.effect = Effect::Rainbow;
    Check(!FollowsMain(main, own), "and so is an effect");
}

} // namespace

int EngineTests()
{
    LooksFromEarlierVersions();
    return failed;
}
