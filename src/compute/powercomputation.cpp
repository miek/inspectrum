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

#include "powercomputation.h"

#include <cmath>

ComputationResult PowerComputation::process()
{
    double sumPower = 0.0;
    size_t n = 0;

    if (isComplex()) {
        auto samples = complexSamples();
        n = samples.size();
        for (auto &s : samples)
            sumPower += std::norm(s);
    } else {
        auto samples = floatSamples();
        n = samples.size();
        for (float s : samples)
            sumPower += (double)s * s;
    }

    if (n == 0)
        return {"Power: no samples selected", std::nullopt};

    double meanPower = sumPower / n;
    double rms = std::sqrt(meanPower);
    double powerDb = (meanPower > 0.0) ? 10.0 * std::log10(meanPower) : -INFINITY;

    QString message = QString("Power: %1 dBFS   RMS %2")
                          .arg(powerDb, 0, 'f', 1)
                          .arg(QString::fromStdString(formatSIValue(rms)));
    return {message, powerDb};
}
