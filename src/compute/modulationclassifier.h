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
#include <string>
#include <vector>

enum class ModulationType {
    Unknown,
    Carrier,
    OOK2ASK,
    ASK4,
    BPSK,
    QPSK,
    PSK8,
    FSK2,
    FSK4,
    OFDM,
};

struct ModulationFeatures {
    double snrDb = 0.0;
    double bandwidthHz = 0.0;      // 99% occupied bandwidth
    double occupiedFraction = 0.0; // occupied band / sample rate
    double envSigma = 0.0;         // noise-corrected sigma/mean of the envelope
    int freqModes = 0;             // sustained instantaneous-frequency modes
    double freqDeviationHz = 0.0;  // half the outer-mode separation
    int ampModes = 0;              // envelope histogram modes
    // Locally-whitened spectral-line scores of z^m, where z is the
    // phase-normalized conditioned signal (z^1 uses the raw envelope), with
    // the strongest line's frequency offset from the band center
    double line1 = 0.0, line2 = 0.0, line4 = 0.0, line8 = 0.0;
    double line1FreqHz = 0.0, line2FreqHz = 0.0, line4FreqHz = 0.0, line8FreqHz = 0.0;
    int line2Count = 0;            // distinct strong lines in the z^2 spectrum
    double line2SpacingHz = 0.0;   // outermost line spacing in the z^2 spectrum
    double iqKurtosis = 0.0;       // kurtosis of Re/Im (3 = Gaussian)
    double c42n = 0.0;             // normalized fourth-order cumulant C42/C21^2
    double cpScore = 0.0;          // cyclic-prefix ACF peak / median (OFDM)
    double cpPeak = 0.0;           // that peak normalized by ACF(0)
};

struct ModulationResult {
    ModulationType type = ModulationType::Unknown;
    std::string name;  // canonical token, e.g. "fsk2"
    std::string label; // human-readable, e.g. "2FSK (deviation ±6kHz)"
    ModulationFeatures features;
};

class ModulationClassifier
{
public:
    static ModulationResult classify(const std::vector<std::complex<float>> &samples,
                                     double sampleRate);
};
