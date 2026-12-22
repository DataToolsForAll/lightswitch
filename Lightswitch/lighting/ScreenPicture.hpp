// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
/* A picture drawn for one LCD, made to fit another of a slightly different width. */
#ifndef LIGHTING_SCREENPICTURE_HPP_
#define LIGHTING_SCREENPICTURE_HPP_

#include <cstdint>
#include <memory>
#include <vector>

namespace lianli {

/// Used on one thread, which it readies for Windows' imaging library at the first picture (never,
/// where every LCD has the width the pictures are drawn in) and leaves as it was at its end
class PictureFitter
{
public:
    using Jpeg = std::shared_ptr<const std::vector<uint8_t>>;
    PictureFitter() = default;
    ~PictureFitter();
    PictureFitter(const PictureFitter&) = delete;
    PictureFitter& operator=(const PictureFitter&) = delete;

    /// `jpeg` as wide as asked and as tall as it was, a baseline JPEG of at most 512000 bytes. The
    /// last one is kept. Null when it can't be read or made small enough.
    Jpeg Fit(const Jpeg& jpeg, unsigned width);
    /// Lets go of Windows' imaging library: on the thread that used it
    void Release();

private:
    struct Imaging;
    Imaging* imaging = nullptr;
    Jpeg source, fitted;
};

} // namespace lianli

#endif // LIGHTING_SCREENPICTURE_HPP_
