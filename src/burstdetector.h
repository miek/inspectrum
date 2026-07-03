/*
 *  Copyright (C) 2026, Nicolas Guillaume <nicol@sguillau.me>
 *
 *  This file is part of inspectrum.
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <complex>
#include <functional>
#include <vector>

#include "samplesource.h"

struct Burst {
    size_t start;
    size_t end; // one past the last sample
    float peakPowerDb;
};

class BurstDetector
{
public:
    struct Params {
        double thresholdDb = 8.0; // above the estimated noise floor
        double minLengthMs = 0.1;
        double mergeGapMs = 0.3;
    };

    struct Result {
        std::vector<Burst> bursts;
        double noiseFloorDb = 0.0;
        bool cancelled = false;
    };

    // progress(done, total) is called periodically; returning false cancels the scan
    static Result detect(SampleSource<std::complex<float>> &src, double sampleRate,
                         const Params &params,
                         const std::function<bool(size_t, size_t)> &progress = nullptr);
};
