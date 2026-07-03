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

// Feature-based modulation classifier. The selection is conditioned first:
// the noise floor is estimated from a low quantile of the spectrum, the
// occupied band is measured on the floor-subtracted spectrum (a raw 99%
// band would balloon at low SNR), and the band is cropped around its
// centroid — which removes the carrier offset and decimates, boosting SNR.
// A decision tree then runs on classic discriminators: sustained
// instantaneous-frequency modes (multi-scale, mass-filtered) give FSK and
// its order; spectral lines in z^1/z^2/z^4/z^8 — locally whitened so smooth
// spectral humps don't count, and position-checked since a regenerated
// carrier must sit at the band center — give ASK, BPSK, QPSK and 8PSK; an
// off-center line or line pair in z^2 catches MSK/GMSK-style h=0.5 FSK;
// Gaussian statistics (kurtosis ~3, C42 ~0) flag OFDM. Thresholds were
// tuned against the labeled testsignals/ dataset (evaluate_classifier.py).

#include "modulationclassifier.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "../fft.h"
#include "../util.h"

namespace {

size_t nextPow2(size_t n)
{
    size_t size = 1;
    while (size < n)
        size <<= 1;
    return size;
}

std::vector<std::complex<float>> forwardFFT(const std::vector<std::complex<float>> &in)
{
    std::vector<std::complex<float>> out(in.size());
    FFT fft((int)in.size());
    fft.process(out.data(), (void *)in.data());
    return out;
}

std::vector<std::complex<float>> inverseFFT(std::vector<std::complex<float>> in)
{
    for (auto &v : in)
        v = std::conj(v);
    auto out = forwardFFT(in);
    float scale = 1.0f / in.size();
    for (auto &v : out)
        v = std::conj(v) * scale;
    return out;
}

float quantile(std::vector<float> v, double q)
{
    if (v.empty())
        return 0.0f;
    size_t k = std::min(v.size() - 1, (size_t)(q * v.size()));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

// Local maxima of a smoothed histogram that are tall enough and separated
// from every higher retained peak by a valley below half their own height.
std::vector<int> findModes(const std::vector<float> &h)
{
    int n = (int)h.size();
    std::vector<int> cand;
    for (int i = 0; i < n; i++) {
        if (h[i] <= 0)
            continue;
        if (i > 0 && h[i - 1] > h[i])
            continue;
        if (i + 1 < n && h[i + 1] >= h[i]) // strict on the right to break plateaus
            continue;
        cand.push_back(i);
    }
    std::sort(cand.begin(), cand.end(), [&](int a, int b) { return h[a] > h[b]; });

    std::vector<int> kept;
    float maxH = cand.empty() ? 0.0f : h[cand[0]];
    for (int c : cand) {
        if (h[c] < 0.15f * maxH)
            break;
        bool separated = true;
        for (int k : kept) {
            int lo = std::min(c, k);
            int hi = std::max(c, k);
            float valley = *std::min_element(h.begin() + lo, h.begin() + hi + 1);
            if (valley > 0.5f * h[c]) {
                separated = false;
                break;
            }
        }
        if (separated)
            kept.push_back(c);
    }
    std::sort(kept.begin(), kept.end());
    return kept;
}

std::vector<float> smoothedHistogram(const std::vector<float> &values, float lo, float hi,
                                     int bins)
{
    std::vector<float> hist(bins, 0.0f);
    if (hi <= lo)
        return hist;
    for (float v : values) {
        int b = (int)((v - lo) / (hi - lo) * bins);
        if (b >= 0 && b < bins)
            hist[b] += 1.0f;
    }
    for (int pass = 0; pass < 2; pass++) {
        std::vector<float> out(bins, 0.0f);
        for (int i = 0; i < bins; i++) {
            float acc = hist[i];
            int cnt = 1;
            if (i > 0) { acc += hist[i - 1]; cnt++; }
            if (i + 1 < bins) { acc += hist[i + 1]; cnt++; }
            out[i] = acc / cnt;
        }
        hist = std::move(out);
    }
    return hist;
}

// Histogram modes that hold a meaningful share of the sample mass (a mode
// must be a dwell level, not a transition artifact)
struct ModeSet {
    int count = 0;
    double loHz = 0.0, hiHz = 0.0; // outermost mode positions
    double binHz = 0.0;
};

ModeSet massFilteredModes(const std::vector<float> &values, float lo, float hi, int bins)
{
    ModeSet ms;
    auto hist = smoothedHistogram(values, lo, hi, bins);
    double total = 0.0;
    for (float v : hist)
        total += v;
    if (total <= 0.0)
        return ms;

    ms.binHz = (hi - lo) / bins;
    std::vector<int> kept;
    for (int m : findModes(hist)) {
        double mass = 0.0;
        for (int i = std::max(0, m - 3); i <= std::min(bins - 1, m + 3); i++)
            mass += hist[i];
        if (mass >= 0.12 * total)
            kept.push_back(m);
    }
    ms.count = (int)kept.size();
    if (!kept.empty()) {
        ms.loHz = lo + (kept.front() + 0.5) * ms.binHz;
        ms.hiHz = lo + (kept.back() + 0.5) * ms.binHz;
    }
    return ms;
}

struct SpectralLine {
    double freqHz = 0.0; // offset from the band center
    float score = 0.0;   // locally-whitened power
};

struct LineSpectrum {
    double score = 0.0;     // strongest line's whitened power
    int lineCount = 0;      // distinct strong lines
    double spacingHz = 0.0; // outermost strong-line spacing
    double binHz = 0.0;
    SpectralLine first, second; // two strongest lines
};

// Welch-averaged, frequency-ordered power spectrum, whitened by block-median
// CFAR so only narrow spectral lines score high — smooth humps whiten away.
LineSpectrum analyzeLines(const std::vector<std::complex<float>> &z, double rate)
{
    LineSpectrum ls;
    if (z.size() < 16)
        return ls;

    size_t K = std::max<size_t>(1, std::min<size_t>(8, z.size() / 2048));
    size_t segLen = z.size() / K;
    size_t P = nextPow2(segLen);
    ls.binHz = rate / P;

    std::vector<float> pw(P, 0.0f);
    {
        FFT fft((int)P);
        std::vector<std::complex<float>> in(P), out(P);
        for (size_t s = 0; s < K; s++) {
            std::fill(in.begin(), in.end(), std::complex<float>(0.0f, 0.0f));
            std::copy(z.begin() + s * segLen, z.begin() + (s + 1) * segLen, in.begin());
            fft.process(out.data(), in.data());
            for (size_t i = 0; i < P; i++)
                pw[(i + P / 2) % P] += std::norm(out[i]);
        }
    }

    // Whiten by per-block medians
    const size_t block = 128;
    std::vector<float> w(P);
    for (size_t b0 = 0; b0 < P; b0 += block) {
        size_t b1 = std::min(b0 + block, P);
        std::vector<float> seg(pw.begin() + b0, pw.begin() + b1);
        float med = std::max(quantile(seg, 0.5), 1e-30f);
        for (size_t i = b0; i < b1; i++)
            w[i] = pw[i] / med;
    }

    float maxw = *std::max_element(w.begin(), w.end());
    ls.score = maxw;

    // Cluster strong whitened bins (adjacent within 3) into distinct lines
    float lineThresh = std::max(0.25f * maxw, 20.0f);
    std::vector<SpectralLine> lines;
    long lastBin = -10;
    for (size_t i = 0; i < P; i++) {
        if (w[i] < lineThresh)
            continue;
        if ((long)i - lastBin > 3) {
            lines.push_back({((double)i - (double)P / 2) * rate / P, w[i]});
        } else if (!lines.empty() && w[i] > lines.back().score) {
            lines.back() = {((double)i - (double)P / 2) * rate / P, w[i]};
        }
        lastBin = i;
    }
    ls.lineCount = (int)lines.size();
    if (!lines.empty()) {
        ls.spacingHz = lines.back().freqHz - lines.front().freqHz;
        auto byScore = lines;
        std::sort(byScore.begin(), byScore.end(),
                  [](const SpectralLine &a, const SpectralLine &b) { return a.score > b.score; });
        ls.first = byScore[0];
        if (byScore.size() > 1)
            ls.second = byScore[1];
    }
    return ls;
}

// Cyclic-prefix detector: a repeated prefix (OFDM) leaves a distinct peak
// in the autocorrelation magnitude at the FFT-length lag.
void cyclicPrefixMetric(const std::vector<std::complex<float>> &y, double &score, double &peak)
{
    score = 0.0;
    peak = 0.0;
    size_t L = y.size();
    if (L < 64)
        return;
    size_t P = nextPow2(2 * L);
    std::vector<std::complex<float>> in(P, {0.0f, 0.0f});
    std::copy(y.begin(), y.end(), in.begin());
    auto Y = forwardFFT(in);
    for (auto &v : Y)
        v = std::complex<float>(std::norm(v), 0.0f);
    auto acf = inverseFFT(std::move(Y));
    double a0 = std::abs(acf[0]);
    if (a0 <= 0.0)
        return;
    std::vector<float> mags;
    size_t maxLag = L / 3;
    mags.reserve(maxLag);
    double best = 0.0;
    for (size_t l = 4; l < maxLag; l++) {
        // Compensate the linear-ACF taper
        float m = std::abs(acf[l]) / (float)(1.0 - (double)l / L);
        mags.push_back(m);
        best = std::max(best, (double)m);
    }
    if (mags.empty())
        return;
    double med = std::max((double)quantile(mags, 0.5), 1e-30);
    score = best / med;
    peak = best / a0;
}

double kurtosis(const std::vector<float> &v)
{
    if (v.size() < 8)
        return 0.0;
    double mean = 0.0;
    for (float x : v)
        mean += x;
    mean /= v.size();
    double m2 = 0.0, m4 = 0.0;
    for (float x : v) {
        double d = x - mean;
        m2 += d * d;
        m4 += d * d * d * d;
    }
    m2 /= v.size();
    m4 /= v.size();
    if (m2 <= 0.0)
        return 0.0;
    return m4 / (m2 * m2);
}

} // namespace

ModulationResult ModulationClassifier::classify(const std::vector<std::complex<float>> &samples,
                                                double sampleRate)
{
    ModulationResult res;
    res.name = "unknown";
    res.label = "unknown";
    auto &F = res.features;

    const size_t N = samples.size();
    if (N < 128 || sampleRate <= 0.0) {
        res.label = "not enough samples";
        return res;
    }

    // --- Conditioning ---
    const size_t S = nextPow2(N);
    std::vector<std::complex<float>> padded(S, {0.0f, 0.0f});
    std::copy(samples.begin(), samples.end(), padded.begin());
    auto X = forwardFFT(padded);

    // Frequency-ordered power spectrum, box-smoothed for band estimation
    std::vector<float> pw(S);
    for (size_t i = 0; i < S; i++)
        pw[i] = std::norm(X[(i + S / 2) % S]);
    std::vector<float> pws(S, 0.0f);
    {
        const int r = 4;
        double acc = 0.0;
        int cnt = 0;
        for (int i = 0; i < (int)std::min<size_t>(S, r); i++) {
            acc += pw[i];
            cnt++;
        }
        for (int i = 0; i < (int)S; i++) {
            if (i + r < (int)S) { acc += pw[i + r]; cnt++; }
            if (i - r - 1 >= 0) { acc -= pw[i - r - 1]; cnt--; }
            pws[i] = (float)(acc / cnt);
        }
    }

    // Noise floor per bin from a low quantile of the smoothed spectrum, so
    // it stays a noise estimate even when the signal occupies most of the
    // band (OFDM). The 0.55 rescales the 10% quantile of the averaged
    // exponential bins back to a mean.
    double noiseFloor = quantile(pws, 0.10) / 0.55;

    // Occupied band and centroid on the floor-subtracted spectrum
    std::vector<float> sig(S);
    double total = 0.0;
    for (size_t i = 0; i < S; i++) {
        sig[i] = std::max(pws[i] - 1.3f * (float)noiseFloor, 0.0f);
        total += sig[i];
    }
    if (total <= 0.0) {
        res.label = "no signal power";
        return res;
    }

    size_t loK = 0, hiK = S - 1;
    {
        double cum = 0.0;
        bool lowFound = false;
        for (size_t i = 0; i < S; i++) {
            cum += sig[i];
            if (!lowFound && cum >= 0.01 * total) {
                loK = i;
                lowFound = true;
            }
            if (cum >= 0.99 * total) {
                hiK = i;
                break;
            }
        }
    }
    F.bandwidthHz = (double)(hiK - loK) * sampleRate / S;
    F.occupiedFraction = (double)(hiK - loK) / S;

    double wsum = 0.0, wk = 0.0;
    for (size_t i = loK; i <= hiK; i++) {
        wsum += sig[i];
        wk += sig[i] * (double)i;
    }
    size_t kc = (size_t)std::lround(wk / std::max(wsum, 1e-30));

    // Crop window: 2x the occupied band, centered on the centroid, so FSK
    // plateaus keep a few samples per symbol after the implied decimation
    size_t halfBand = std::max(hiK - kc, kc - loK);
    size_t M = nextPow2(std::max<size_t>(4 * halfBand + 8, 256));
    M = std::min(M, S);

    // In-band SNR estimate
    double inBand = 0.0;
    for (size_t i = (kc > M / 2 ? kc - M / 2 : 0); i < std::min(kc + M / 2, S); i++)
        inBand += pw[i];
    double noiseRatio = std::min(0.95, noiseFloor * M / std::max(inBand, 1e-30));
    F.snrDb = 10.0 * std::log10((1.0 - noiseRatio) / std::max(noiseRatio, 1e-6));

    // Band-crop + IFFT = downmix to the centroid and decimate
    std::vector<std::complex<float>> Z(M, {0.0f, 0.0f});
    for (size_t j = 0; j < M; j++) {
        long f = (long)kc - (long)M / 2 + (long)j; // shifted coords
        if (f < 0 || f >= (long)S)
            continue;
        long r = f - (long)kc;                        // offset from the new DC
        size_t w = (size_t)((r + (long)M) % (long)M); // wrapped order
        Z[w] = X[(f + S / 2) % S];
    }
    auto y = inverseFFT(std::move(Z));
    const double rate2 = sampleRate * M / S;
    const size_t L = std::max<size_t>((size_t)((double)N * M / S), 16);
    y.resize(std::min(y.size(), L));

    // --- Features ---
    std::vector<float> amp(y.size());
    double meanPow = 0.0, meanAmp = 0.0;
    for (size_t i = 0; i < y.size(); i++) {
        amp[i] = std::abs(y[i]);
        meanPow += (double)amp[i] * amp[i];
        meanAmp += amp[i];
    }
    meanPow /= y.size();
    meanAmp /= y.size();
    if (meanAmp <= 0.0) {
        res.label = "no signal power";
        return res;
    }

    double varAmp = 0.0;
    for (float a : amp)
        varAmp += (a - meanAmp) * (a - meanAmp);
    varAmp /= amp.size();
    // Subtract the expected noise contribution to the envelope variance
    double varSig = std::max(varAmp - 0.5 * noiseRatio * meanPow, 0.0);
    F.envSigma = std::sqrt(varSig) / meanAmp;

    // Instantaneous frequency, gated on envelope to reject noise-only
    // samples and median-filtered (window 3) to reject single-sample
    // transition spikes (PSK phase steps) while keeping FSK plateaus
    std::vector<float> instFreq;
    {
        std::vector<float> raw;
        raw.reserve(y.size());
        for (size_t i = 0; i + 1 < y.size(); i++) {
            if (amp[i] < 0.5f * meanAmp || amp[i + 1] < 0.5f * meanAmp)
                continue;
            float dphi = std::arg(y[i + 1] * std::conj(y[i]));
            raw.push_back(dphi * (float)(rate2 / Tau));
        }
        for (size_t i = 1; i + 1 < raw.size(); i++) {
            float a = raw[i - 1], b = raw[i], c = raw[i + 1];
            instFreq.push_back(std::max(std::min(a, b), std::min(std::max(a, b), c)));
        }
    }

    // Frequency dwell modes, multi-scale: the samples-per-symbol is
    // unknown, so try several boxcar smoothing lengths and keep the scale
    // that resolves the most sustained modes. Noise smears the histogram at
    // short scales; smoothing past the symbol length smears real modes.
    ModeSet fBest;
    if (instFreq.size() >= 64) {
        for (size_t w = 1; w <= 64; w *= 4) {
            if (instFreq.size() / w < 64)
                break;
            std::vector<float> f;
            if (w == 1) {
                f = instFreq;
            } else {
                f.reserve(instFreq.size() / w);
                for (size_t i = 0; i + w <= instFreq.size(); i += w) {
                    float acc = 0.0f;
                    for (size_t j = 0; j < w; j++)
                        acc += instFreq[i + j];
                    f.push_back(acc / w);
                }
            }
            std::vector<float> sortedF(f);
            std::sort(sortedF.begin(), sortedF.end());
            float fLo = sortedF[sortedF.size() / 1000];
            float fHi = sortedF[sortedF.size() - 1 - sortedF.size() / 1000];
            float span = std::max(fHi - fLo, (float)(rate2 * 1e-4));
            fLo -= 0.05f * span;
            fHi += 0.05f * span;
            auto ms = massFilteredModes(f, fLo, fHi, 64);
            if (ms.count > fBest.count)
                fBest = ms;
        }
    }
    F.freqModes = fBest.count;
    if (fBest.count >= 2)
        F.freqDeviationHz = 0.5 * (fBest.hiHz - fBest.loHz);

    // Envelope histogram modes (for ASK order), gated on plateau samples so
    // pulse-shaping transitions don't smear the levels
    {
        std::vector<float> plateau;
        plateau.reserve(amp.size());
        for (size_t i = 1; i + 1 < amp.size(); i++) {
            if (std::abs(amp[i + 1] - amp[i - 1]) < 0.1f * meanAmp)
                plateau.push_back(amp[i]);
        }
        if (plateau.size() < 32)
            plateau = amp;
        std::vector<float> sortedA(plateau);
        std::sort(sortedA.begin(), sortedA.end());
        float aHi = sortedA[sortedA.size() - 1 - sortedA.size() / 200];
        auto hist = smoothedHistogram(plateau, 0.0f, aHi * 1.05f, 48);
        F.ampModes = (int)findModes(hist).size();
    }

    // Phase-normalized signal for the nonlinearity line tests
    std::vector<std::complex<float>> z1(y.size()), z2(y.size()), z4(y.size()), z8(y.size());
    for (size_t i = 0; i < y.size(); i++) {
        z1[i] = y[i];
        std::complex<float> u = amp[i] > 0.3f * meanAmp
                                    ? y[i] / amp[i]
                                    : std::complex<float>(0.0f, 0.0f);
        auto u2 = u * u;
        auto u4 = u2 * u2;
        z2[i] = u2;
        z4[i] = u4;
        z8[i] = u4 * u4;
    }
    auto ls1 = analyzeLines(z1, rate2);
    auto ls2 = analyzeLines(z2, rate2);
    auto ls4 = analyzeLines(z4, rate2);
    auto ls8 = analyzeLines(z8, rate2);
    F.line1 = ls1.score;
    F.line2 = ls2.score;
    F.line4 = ls4.score;
    F.line8 = ls8.score;
    F.line1FreqHz = ls1.first.freqHz;
    F.line2FreqHz = ls2.first.freqHz;
    F.line4FreqHz = ls4.first.freqHz;
    F.line8FreqHz = ls8.first.freqHz;
    F.line2Count = ls2.lineCount;
    F.line2SpacingHz = ls2.spacingHz;

    // Gaussianity
    {
        std::vector<float> re(y.size()), im(y.size());
        for (size_t i = 0; i < y.size(); i++) {
            re[i] = y[i].real();
            im[i] = y[i].imag();
        }
        F.iqKurtosis = 0.5 * (kurtosis(re) + kurtosis(im));

        std::complex<double> meanY(0.0, 0.0);
        for (auto v : y)
            meanY += std::complex<double>(v);
        meanY /= (double)y.size();
        double c21 = 0.0, m4 = 0.0;
        std::complex<double> c20(0.0, 0.0);
        for (auto vf : y) {
            std::complex<double> v = std::complex<double>(vf) - meanY;
            double p = std::norm(v);
            c21 += p;
            m4 += p * p;
            c20 += v * v;
        }
        c21 /= y.size();
        m4 /= y.size();
        c20 /= (double)y.size();
        if (c21 > 0.0)
            F.c42n = (m4 - std::norm(c20) - 2.0 * c21 * c21) / (c21 * c21);
    }

    cyclicPrefixMetric(y, F.cpScore, F.cpPeak);

    // --- Decision tree ---
    const double lineStrong = 30.0;

    // A regenerated carrier must sit at the band center (the downmix removed
    // the CFO); modulation tones sit away from it
    auto nearDC = [rate2, &F](const LineSpectrum &ls, double bwFrac) {
        double tol = std::max({0.015 * rate2, 6.0 * ls.binHz, bwFrac * F.bandwidthHz});
        return std::abs(ls.first.freqHz) < tol;
    };
    // A line is "dominant" if no second line rivals it
    auto dominant = [](const LineSpectrum &ls) {
        return ls.lineCount == 1 || ls.second.score < 0.3f * ls.first.score;
    };

    auto setResult = [&res](ModulationType t, const std::string &name, const std::string &label) {
        res.type = t;
        res.name = name;
        res.label = label;
    };

    auto fskLabel = [&](int order, double devHz) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%dFSK (deviation ±%sHz)", order,
                 formatSIValue((float)devHz).c_str());
        return std::string(buf);
    };

    // OFDM: cyclic-prefix repetition leaves an autocorrelation peak; checked
    // before the noise guard since full-band OFDM looks like noise otherwise
    if (F.cpScore > 8.0 && F.cpPeak > 0.03 && F.iqKurtosis > 2.6 && F.iqKurtosis < 3.5 &&
        std::abs(F.c42n) < 0.4) {
        setResult(ModulationType::OFDM, "ofdm", "OFDM (cyclic prefix detected)");
        return res;
    }

    // Noise-only: after floor subtraction a real signal leaves a distinct
    // band; noise "occupies" nearly everything with no structure
    if (F.occupiedFraction > 0.95 && F.line1 < lineStrong && F.line2 < lineStrong) {
        res.label = "noise-like (no signal found?)";
        return res;
    }

    // Unmodulated carrier: nearly all power in a few bins
    if (hiK - loK <= 4 && F.line1 > lineStrong) {
        setResult(ModulationType::Carrier, "carrier", "unmodulated carrier");
        return res;
    }

    // FSK: sustained instantaneous-frequency modes. Three modes count as
    // 2FSK: the middle one is the transition bump of smoothed h<=1 pulses.
    bool mskPair = ls2.lineCount == 2 && F.line2 > lineStrong &&
                   ls2.second.score > std::max(0.35f * ls2.first.score, 25.0f) &&
                   std::abs(ls2.first.freqHz + ls2.second.freqHz) <
                       std::max(0.2 * std::abs(ls2.first.freqHz - ls2.second.freqHz),
                                6.0 * ls2.binHz);
    bool bpskSignature = F.line2 > 2.0 * lineStrong && dominant(ls2) && nearDC(ls2, 0.1) &&
                         F.iqKurtosis < 3.0;
    if (F.freqModes >= 2 && F.freqDeviationHz > 4.0 * fBest.binHz && F.envSigma < 0.15 &&
        !bpskSignature) {
        // Partial-response CPM (GMSK-like) dwells at intermediate frequencies
        // and can mimic four modes, but squares to a single symmetric line
        // pair; a true 4FSK squares to four tone lines
        if (F.freqModes >= 4 && !mskPair) {
            setResult(ModulationType::FSK4, "fsk4", fskLabel(4, F.freqDeviationHz));
        } else {
            setResult(ModulationType::FSK2, "fsk2", fskLabel(2, F.freqDeviationHz));
        }
        return res;
    }

    // MSK/GMSK-style h=0.5 FSK, tones too close to resolve as frequency
    // modes: the squared signal shows a symmetric line *pair* — or a single
    // *off-center* line when the data dwells mostly on one tone
    if (F.envSigma < 0.15 && F.line2 > lineStrong) {
        if (mskPair) {
            setResult(ModulationType::FSK2, "fsk2", fskLabel(2, ls2.spacingHz / 4.0));
            return res;
        }
        if (!nearDC(ls2, 0.1)) {
            setResult(ModulationType::FSK2, "fsk2",
                      fskLabel(2, std::abs(ls2.first.freqHz) / 2.0));
            return res;
        }
    }
    if (F.envSigma < 0.3 && mskPair) {
        setResult(ModulationType::FSK2, "fsk2", fskLabel(2, ls2.spacingHz / 4.0));
        return res;
    }

    // ASK: residual carrier line at the band center plus a strongly varying
    // envelope; order from the envelope histogram
    if (F.line1 > lineStrong && dominant(ls1) && nearDC(ls1, 0.1) && F.envSigma > 0.4) {
        if (F.ampModes >= 3) {
            setResult(ModulationType::ASK4, "ask4", "4ASK");
        } else {
            setResult(ModulationType::OOK2ASK, "ook", "OOK / 2ASK");
        }
        return res;
    }

    // PSK: a line at the band center appears at the lowest power that
    // regenerates the carrier (in order, since z^2M inherits the z^M line).
    // A constant-envelope signal whose direct spectral line dwarfs the
    // regenerated one is a dominant tone (CW or one-sided FSK), not PSK.
    // ...either the direct line dwarfs the regenerated one, or the z^m line
    // sits exactly at m times the z^1 tone frequency (a tone raised to the
    // m-th power; a true regenerated carrier lands at DC regardless of any
    // z^1 pattern line)
    auto cwLike = [&F, &ls1](double lineM, double m, const LineSpectrum &lsM) {
        if (F.envSigma >= 0.15)
            return false;
        if (F.line1 > 3.0 * lineM)
            return true;
        return ls1.score > 60.0 &&
               std::abs(m * ls1.first.freqHz - lsM.first.freqHz) < 6.0 * lsM.binHz;
    };
    if (F.line2 > lineStrong && dominant(ls2) && nearDC(ls2, 0.1) && F.c42n < -0.25 &&
        !cwLike(F.line2, 2.0, ls2)) {
        setResult(ModulationType::BPSK, "bpsk", "BPSK");
        return res;
    }
    if (F.line4 > lineStrong && dominant(ls4) && nearDC(ls4, 0.25) && F.c42n < -0.25 &&
        !cwLike(F.line4, 4.0, ls4)) {
        setResult(ModulationType::QPSK, "qpsk", "QPSK");
        return res;
    }
    if (F.line8 > 25.0 && nearDC(ls8, 0.25) && F.c42n < -0.25 && !cwLike(F.line8, 8.0, ls8)) {
        setResult(ModulationType::PSK8, "psk8", "8PSK");
        return res;
    }

    // OFDM: Gaussian-like in every statistic, but band-limited
    if (F.iqKurtosis > 2.6 && F.iqKurtosis < 3.5 && std::abs(F.c42n) < 0.4 &&
        F.envSigma > 0.35) {
        setResult(ModulationType::OFDM, "ofdm", "OFDM / noise-like multicarrier");
        return res;
    }

    res.label = "unknown";
    return res;
}
