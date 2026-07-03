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

#include "modulationcomputation.h"

#include "modulationclassifier.h"

ComputationResult ModulationComputation::process()
{
    if (sampleRate <= 0.0)
        return {"Modulation: unknown sample rate", std::nullopt};

    auto samples = complexSamples();
    if (samples.size() < 128)
        return {"Modulation: not enough samples selected", std::nullopt};

    auto result = ModulationClassifier::classify(samples, sampleRate);

    QString message = QString("Modulation: %1").arg(QString::fromStdString(result.label));
    if (result.type != ModulationType::Unknown)
        message += QString(" , est. SNR %1 dB").arg(result.features.snrDb, 0, 'f', 1);
    return {message, std::nullopt};
}
