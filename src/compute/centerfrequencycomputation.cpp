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

#include "centerfrequencycomputation.h"

ComputationResult CenterFrequencyComputation::process()
{
    if (sampleRate <= 0.0)
        return {"Center frequency: unknown sample rate", std::nullopt};

    auto samples = complexSamples();
    auto mag = powerSpectrum(samples.data(), samples.size());
    if (mag.empty())
        return {"Center frequency: not enough samples", std::nullopt};
    size_t size = mag.size();

    size_t peakBin = 0;
    float peakValue = mag[0];
    for (size_t i = 1; i < size; i++) {
        if (mag[i] > peakValue) {
            peakValue = mag[i];
            peakBin = i;
        }
    }

    double offset = parabolicOffset(mag, peakBin);
    double bin = peakBin + offset;
    
    if (bin >= size / 2.0)
        bin -= size;
    double frequency = bin * sampleRate / size;

    QString message = QString("Center frequency offset: %1Hz")
                          .arg(QString::fromStdString(formatSIValue(frequency)));
    return {message, frequency};
}
