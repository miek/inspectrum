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

#include "symbolratecomputation.h"

#include <cmath>

ComputationResult SymbolRateComputation::process()
{
    if (sampleRate <= 0.0)
        return {"Symbol rate: unknown sample rate", std::nullopt};

    std::vector<float> metric;
    if (isComplex()) {
        auto samples = complexSamples();
        for (size_t i = 1; i < samples.size(); i++)
            metric.push_back(std::abs(samples[i] - samples[i - 1]));
    } else {
        auto samples = floatSamples();
        for (size_t i = 1; i < samples.size(); i++)
            metric.push_back(std::abs(samples[i] - samples[i - 1]));
    }

    float rate = estimateRate(std::move(metric));
    if (rate <= 0.0f)
        return {"Symbol rate: no clear peak found", std::nullopt};

    QString message = QString("Estimated symbol rate: %1Bd")
                          .arg(QString::fromStdString(formatSIValue(rate)));
    return {message, rate};
}

float SymbolRateComputation::estimateRate(std::vector<float> metric) const
{
    size_t n = metric.size();
    if (n < 4)
        return 0.0f;

    // Remove DC
    double mean = 0.0;
    for (float v : metric)
        mean += v;
    mean /= n;

    std::vector<std::complex<float>> signal(n);
    for (size_t i = 0; i < n; i++)
        signal[i] = std::complex<float>(metric[i] - (float)mean, 0.0f);

    auto mag = powerSpectrum(signal.data(), n);
    if (mag.empty())
        return 0.0f;
    size_t size = mag.size();

    size_t startBin = 2;
    size_t endBin = size / 2;
    if (startBin >= endBin)
        return 0.0f;

    size_t peakBin = startBin;
    float peakValue = mag[startBin];
    for (size_t i = startBin + 1; i < endBin; i++) {
        if (mag[i] > peakValue) {
            peakValue = mag[i];
            peakBin = i;
        }
    }

    double offset = parabolicOffset(mag, peakBin);
    return (float)((peakBin + offset) * sampleRate / size);
}
