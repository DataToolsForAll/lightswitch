// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#ifndef LIGHTING_AMDGPU_HPP_
#define LIGHTING_AMDGPU_HPP_

#include "NvidiaDdc.hpp"

namespace amdgpu {

/**
 * Readings from AMD's display library (atiadlxx.dll, part of the Radeon driver): temperature,
 * clocks and load of the first Radeon adapter. Fills in what it can find into `out`, leaving
 * the rest alone (name and memory come from DXGI). False when there is no AMD driver.
 */
bool GetGpuStats(nvddc::GpuStats& out);

} // namespace amdgpu

#endif // LIGHTING_AMDGPU_HPP_
