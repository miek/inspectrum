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

#include "bandwidthcomputation.h"

ComputationResult BandwidthComputation::process()
{
    if (sampleRate <= 0.0)
        return {"Bandwidth: unknown sample rate", std::nullopt};

    auto samples = complexSamples();
    auto mag = powerSpectrum(samples.data(), samples.size());
    if (mag.empty())
        return {"Bandwidth: not enough samples", std::nullopt};
    size_t size = mag.size();

    // Reorder to frequency order
    std::vector<float> shifted(size);
    for (size_t i = 0; i < size; i++)
        shifted[i] = mag[(i + size / 2) % size];

    double total = 0.0;
    for (float v : shifted)
        total += v;
    if (total <= 0.0)
        return {"Bandwidth: no signal power", std::nullopt};

    double lowThreshold = 0.005 * total;
    double highThreshold = 0.995 * total;
    size_t lowIndex = 0;
    size_t highIndex = size - 1;
    double cumulative = 0.0;
    bool lowFound = false;
    for (size_t i = 0; i < size; i++) {
        cumulative += shifted[i];
        if (!lowFound && cumulative >= lowThreshold) {
            lowIndex = i;
            lowFound = true;
        }
        if (cumulative >= highThreshold) {
            highIndex = i;
            break;
        }
    }

    double binSpacing = sampleRate / size;
    double bandwidth = (highIndex - lowIndex) * binSpacing;

    QString message = QString("Occupied bandwidth (99%): %1Hz")
                          .arg(QString::fromStdString(formatSIValue(bandwidth)));
    return {message, bandwidth};
}
