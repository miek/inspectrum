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

#include "computation.h"

#include <typeindex>

#include "fft.h"
#include "samplesource.h"

Computation::Computation(std::shared_ptr<AbstractSampleSource> src,
                         range_t<size_t> range, double sampleRate)
    : src(src), range(range), sampleRate(sampleRate)
{
}

bool Computation::isFloat() const
{
    return src && src->sampleType() == typeid(float);
}

bool Computation::isComplex() const
{
    return src && src->sampleType() == typeid(std::complex<float>);
}

std::vector<float> Computation::floatSamples() const
{
    auto floatSrc = std::dynamic_pointer_cast<SampleSource<float>>(src);
    if (!floatSrc)
        return {};

    size_t start = range.minimum;
    size_t count = floatSrc->count();
    if (start >= count)
        return {};
    size_t length = std::min(range.maximum - range.minimum, count - start);
    if (length == 0)
        return {};

    auto samples = floatSrc->getSamples(start, length);
    if (!samples)
        return {};
    return std::vector<float>(samples.get(), samples.get() + length);
}

std::vector<std::complex<float>> Computation::complexSamples() const
{
    auto complexSrc = std::dynamic_pointer_cast<SampleSource<std::complex<float>>>(src);
    if (!complexSrc)
        return {};

    size_t start = range.minimum;
    size_t count = complexSrc->count();
    if (start >= count)
        return {};
    size_t length = std::min(range.maximum - range.minimum, count - start);
    if (length == 0)
        return {};

    auto samples = complexSrc->getSamples(start, length);
    if (!samples)
        return {};
    return std::vector<std::complex<float>>(samples.get(), samples.get() + length);
}

std::vector<float> Computation::powerSpectrum(const std::complex<float> *data, size_t n)
{
    if (n == 0)
        return {};

    size_t size = nextPow2(n);
    std::vector<std::complex<float>> in(size, {0.0f, 0.0f});
    std::copy(data, data + n, in.begin());

    std::vector<std::complex<float>> out(size);
    FFT fft(size);
    fft.process(out.data(), in.data());

    std::vector<float> mag(size);
    for (size_t i = 0; i < size; i++)
        mag[i] = std::norm(out[i]);
    return mag;
}

double Computation::parabolicOffset(const std::vector<float> &mag, size_t peakBin)
{
    if (peakBin == 0 || peakBin + 1 >= mag.size())
        return 0.0;

    double left = mag[peakBin - 1];
    double centre = mag[peakBin];
    double right = mag[peakBin + 1];
    double denom = left - 2.0 * centre + right;
    if (denom == 0.0)
        return 0.0;

    double offset = 0.5 * (left - right) / denom;

    if (offset < -0.5 || offset > 0.5)
        return 0.0;
    return offset;
}

size_t Computation::nextPow2(size_t n)
{
    size_t size = 1;
    while (size < n)
        size <<= 1;
    return size;
}
