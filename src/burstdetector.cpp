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

#include "burstdetector.h"

#include <algorithm>
#include <cmath>
#include <utility>

BurstDetector::Result BurstDetector::detect(SampleSource<std::complex<float>> &src,
                                            double sampleRate, const Params &params,
                                            const std::function<bool(size_t, size_t)> &progress)
{
    Result result;
    const size_t total = src.count();
    if (total == 0 || sampleRate <= 0.0)
        return result;

    // Envelope is block-averaged power; the block size grows with file size so
    // the envelope stays bounded (~16M blocks max) even for 100GB+ captures.
    size_t blockSize = 16;
    const size_t maxBlocks = size_t(1) << 24;
    while (total / blockSize > maxBlocks)
        blockSize *= 2;

    std::vector<float> blockPower;
    blockPower.reserve((total + blockSize - 1) / blockSize);

    const size_t chunkSize = std::max(blockSize, ((size_t(1) << 20) / blockSize) * blockSize);
    for (size_t pos = 0; pos < total; pos += chunkSize) {
        if (progress && !progress(pos, total)) {
            result.cancelled = true;
            return result;
        }
        size_t length = std::min(chunkSize, total - pos);
        auto samples = src.getSamples(pos, length);
        if (samples == nullptr)
            break;
        for (size_t i = 0; i < length; i += blockSize) {
            size_t n = std::min(blockSize, length - i);
            float acc = 0.0f;
            for (size_t j = 0; j < n; j++)
                acc += std::norm(samples[i + j]);
            blockPower.push_back(acc / n);
        }
    }
    if (progress)
        progress(total, total);

    if (blockPower.empty())
        return result;

    // Noise floor estimate: 20th percentile of the envelope. This assumes the
    // channel is idle at least ~20% of the time; on a continuously occupied
    // capture the threshold ends up above the signal and nothing is detected.
    std::vector<float> sorted(blockPower);
    size_t k = sorted.size() / 5;
    std::nth_element(sorted.begin(), sorted.begin() + k, sorted.end());
    float noiseFloor = std::max(sorted[k], 1e-20f);
    result.noiseFloorDb = 10.0 * std::log10(noiseFloor);

    const float threshold = noiseFloor * std::pow(10.0f, (float)params.thresholdDb / 10.0f);

    const size_t minLenBlocks =
        std::max<size_t>(1, std::llround(params.minLengthMs * 1e-3 * sampleRate / blockSize));
    const size_t mergeGapBlocks =
        (size_t)std::llround(params.mergeGapMs * 1e-3 * sampleRate / blockSize);

    // Raw above-threshold intervals, in block indices
    std::vector<std::pair<size_t, size_t>> intervals;
    bool inBurst = false;
    size_t burstStart = 0;
    for (size_t i = 0; i < blockPower.size(); i++) {
        bool above = blockPower[i] > threshold;
        if (above && !inBurst) {
            inBurst = true;
            burstStart = i;
        } else if (!above && inBurst) {
            inBurst = false;
            intervals.emplace_back(burstStart, i);
        }
    }
    if (inBurst)
        intervals.emplace_back(burstStart, blockPower.size());

    // Merge intervals separated by short gaps, then drop the too-short ones
    std::vector<std::pair<size_t, size_t>> merged;
    for (const auto &interval : intervals) {
        if (!merged.empty() && interval.first - merged.back().second <= mergeGapBlocks)
            merged.back().second = interval.second;
        else
            merged.push_back(interval);
    }

    for (const auto &m : merged) {
        if (m.second - m.first < minLenBlocks)
            continue;
        float peak = *std::max_element(blockPower.begin() + m.first, blockPower.begin() + m.second);
        Burst burst;
        burst.start = m.first * blockSize;
        burst.end = std::min(m.second * blockSize, total);
        burst.peakPowerDb = 10.0f * std::log10(std::max(peak, 1e-20f));
        result.bursts.push_back(burst);
    }

    return result;
}
