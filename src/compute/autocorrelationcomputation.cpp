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

#include "autocorrelationcomputation.h"

#include <cmath>

#include "fft.h"

ComputationResult AutocorrelationComputation::process()
{
    if (sampleRate <= 0.0)
        return {"Autocorrelation: unknown sample rate", std::nullopt};

    // Build a real envelope signal from either source type.
    std::vector<float> signal;
    if (isComplex()) {
        auto samples = complexSamples();
        for (auto &s : samples)
            signal.push_back(std::abs(s));
    } else {
        signal = floatSamples();
    }

    size_t n = signal.size();
    if (n < 8)
        return {"Autocorrelation: not enough samples", std::nullopt};

    // Remove DC so the autocorrelation reflects variation, not the mean level.
    double mean = 0.0;
    for (float v : signal)
        mean += v;
    mean /= n;

    size_t size = nextPow2(2 * n);
    std::vector<std::complex<float>> padded(size, {0.0f, 0.0f});
    for (size_t i = 0; i < n; i++)
        padded[i] = std::complex<float>(signal[i] - (float)mean, 0.0f);

    auto power = powerSpectrum(padded.data(), size);
    std::vector<std::complex<float>> powerC(size);
    for (size_t i = 0; i < size; i++)
        powerC[i] = std::complex<float>(power[i], 0.0f);

    std::vector<std::complex<float>> corrC(size);
    FFT fft(size);
    fft.process(corrC.data(), powerC.data());

    size_t maxLag = n / 2;
    if (maxLag < 2)
        return {"Autocorrelation: not enough samples", std::nullopt};

    // Skip the zero-lag main lobe
    size_t startLag = 1;
    for (size_t lag = 1; lag < maxLag; lag++) {
        if (corrC[lag].real() < 0.0f) {
            startLag = lag;
            break;
        }
    }

    size_t peakLag = 0;
    float peakValue = -INFINITY;
    for (size_t lag = startLag; lag < maxLag; lag++) {
        if (corrC[lag].real() > peakValue) {
            peakValue = corrC[lag].real();
            peakLag = lag;
        }
    }

    if (peakLag == 0 || peakValue <= 0.0f)
        return {"Autocorrelation: no repeating period found", std::nullopt};

    double period = peakLag / sampleRate;
    QString message = QString("Autocorrelation period: %1s (%2Hz)")
                          .arg(QString::fromStdString(formatSIValue(period)))
                          .arg(QString::fromStdString(formatSIValue(1.0 / period)));
    return {message, period};
}
