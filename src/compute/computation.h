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
#include <memory>
#include <optional>
#include <vector>

#include <QString>

#include "abstractsamplesource.h"
#include "util.h"

struct ComputationResult {
    QString statusMessage;
    std::optional<double> result;
};

class Computation
{
public:
    Computation(std::shared_ptr<AbstractSampleSource> src,
                range_t<size_t> range, double sampleRate);
    virtual ~Computation() = default;

    virtual QString name() const = 0;
    virtual bool canProcess() const = 0;
    virtual ComputationResult process() = 0;

protected:
    std::shared_ptr<AbstractSampleSource> src;
    range_t<size_t> range;
    double sampleRate;

    bool isFloat() const;
    bool isComplex() const;

    std::vector<float> floatSamples() const;
    std::vector<std::complex<float>> complexSamples() const;

    // Zero-padded to the next power of two. Bin 0 is DC; bin spacing sampleRate/size.
    static std::vector<float> powerSpectrum(const std::complex<float> *data, size_t n);

    // Fractional bin offset of the true peak relative to peakBin, in [-0.5, 0.5].
    static double parabolicOffset(const std::vector<float> &mag, size_t peakBin);

    static size_t nextPow2(size_t n);
};
