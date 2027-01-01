// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Janada Sroor

#include "fft_analyzer.h"
#include <algorithm>
#include <cmath>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace viospice {

FftResult FftAnalyzer::compute(const std::vector<double>& time,
                               const std::vector<double>& values,
                               FftWindow window,
                               int maxHarmonics) {
    FftResult res;
    const size_t count = std::min(time.size(), values.size());
    if (count < 4) return res;

    // Filter non-finite samples and ensure strictly non-decreasing time order
    std::vector<double> cleanTime;
    std::vector<double> cleanValues;
    cleanTime.reserve(count);
    cleanValues.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        if (!std::isfinite(time[i]) || !std::isfinite(values[i])) continue;
        if (!cleanTime.empty() && time[i] < cleanTime.back()) continue;
        cleanTime.push_back(time[i]);
        cleanValues.push_back(values[i]);
    }
    const size_t cleanCount = cleanTime.size();
    if (cleanCount < 4) return res;

    const double t_total = cleanTime.back() - cleanTime.front();
    if (!std::isfinite(t_total) || t_total <= 0.0) return res;

    // Power-of-2 Radix-2 FFT size (min 8192 for crisp harmonic resolution, capped at 65536)
    size_t n = 1;
    while (n < cleanCount && n < 65536) n <<= 1;
    if (n < 8192) n = 8192;

    const double dt = t_total / static_cast<double>(n - 1);
    const double fs = 1.0 / dt;
    if (!std::isfinite(dt) || !std::isfinite(fs) || dt <= 0.0 || fs <= 0.0) return res;

    const auto timeEnd = cleanTime.end();
    std::vector<double> interp_values(n);
    double meanVal = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double ti = cleanTime.front() + static_cast<double>(i) * dt;
        auto it = std::lower_bound(cleanTime.begin(), timeEnd, ti);
        double v = 0.0;
        if (it == cleanTime.begin()) {
            v = cleanValues.front();
        } else if (it == timeEnd) {
            v = cleanValues.back();
        } else {
            const size_t idx = static_cast<size_t>(std::distance(cleanTime.begin(), it));
            const double t1 = cleanTime[idx - 1], t2 = cleanTime[idx];
            const double v1 = cleanValues[idx - 1], v2 = cleanValues[idx];
            const double dtSeg = t2 - t1;
            v = (dtSeg > 0.0) ? (v1 + (v2 - v1) * (ti - t1) / dtSeg) : v1;
        }
        if (!std::isfinite(v)) v = 0.0;
        interp_values[i] = v;
        meanVal += v;
    }
    meanVal /= static_cast<double>(n);

    // Preserve exact DC component and remove DC before windowing to prevent DC sidelobe leakage
    std::vector<double> ac_values(n);
    for (size_t i = 0; i < n; ++i) {
        ac_values[i] = interp_values[i] - meanVal;
    }

    const double winSum = std::max(1e-12, apply_window(ac_values, window));

    std::vector<std::complex<double>> a(n);
    for (size_t i = 0; i < n; ++i) {
        a[i] = std::complex<double>(ac_values[i], 0.0);
    }

    fft(a, false);

    const size_t half_n = n / 2 + 1;
    res.frequencies.resize(half_n);
    res.magnitudes.resize(half_n);
    res.magLinear.resize(half_n);
    res.phases.resize(half_n);

    for (size_t i = 0; i < half_n; ++i) {
        res.frequencies[i] = static_cast<double>(i) * fs / static_cast<double>(n);
        double mag = 0.0;
        if (i == 0) {
            mag = std::abs(meanVal);
        } else if (i == n / 2) {
            mag = std::abs(a[i]) / winSum;
        } else {
            mag = std::abs(a[i]) * 2.0 / winSum; // Coherent-gain-corrected peak amplitude
        }
        res.magLinear[i] = mag;
        res.magnitudes[i] = 20.0 * std::log10(std::max(mag, 1e-15));
        res.phases[i] = std::arg(a[i]) * 180.0 / M_PI;
    }

    res.analysis = analyze_harmonics(res, fs, n, maxHarmonics);
    res.analysis.dcComponent = meanVal;
    return res;
}

void FftAnalyzer::fft(std::vector<std::complex<double>>& a, bool invert) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = 2.0 * M_PI / static_cast<double>(len) * (invert ? -1.0 : 1.0);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0);
            for (size_t j = 0; j < len / 2; j++) {
                const std::complex<double> u = a[i + j];
                const std::complex<double> v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
    if (invert) {
        for (std::complex<double>& x : a) x /= static_cast<double>(n);
    }
}

double FftAnalyzer::apply_window(std::vector<double>& data, FftWindow window) {
    const size_t n = data.size();
    if (n <= 1) return static_cast<double>(n);
    double sum = 0.0;
    const double invNm1 = 1.0 / static_cast<double>(n - 1);

    if (window == FftWindow::Rectangular) {
        return static_cast<double>(n);
    }

    for (size_t i = 0; i < n; ++i) {
        const double phase = 2.0 * M_PI * static_cast<double>(i) * invNm1;
        double w = 1.0;
        if (window == FftWindow::Hann) {
            w = 0.5 * (1.0 - std::cos(phase));
        } else {
            // 4-term Blackman-Harris (-92 dB sidelobe suppression for accurate THD)
            w = 0.35875
              - 0.48829 * std::cos(phase)
              + 0.14128 * std::cos(2.0 * phase)
              - 0.01168 * std::cos(3.0 * phase);
        }
        data[i] *= w;
        sum += w;
    }
    return sum;
}

HarmonicAnalysis FftAnalyzer::analyze_harmonics(const FftResult& res, double fs, size_t fftSize, int maxHarmonics) {
    HarmonicAnalysis out;
    out.sampleRateHz = fs;
    out.fftSize = fftSize;
    const size_t halfN = res.frequencies.size();
    if (halfN < 8 || fs <= 0.0) return out;

    const double df = fs / static_cast<double>(fftSize);

    // Find fundamental peak above DC sidelobe (start at bin 3)
    size_t fundBin = 3;
    double maxMag = -1.0;
    for (size_t i = 3; i + 1 < halfN; ++i) {
        if (res.magLinear[i] > maxMag) {
            maxMag = res.magLinear[i];
            fundBin = i;
        }
    }
    if (maxMag <= 1e-12) return out;

    // 3-point parabolic interpolation on log-magnitude for sub-bin frequency precision
    auto refinePeak = [&](size_t bin) -> std::pair<double, double> {
        if (bin == 0 || bin + 1 >= halfN) {
            return {res.frequencies[bin], res.magLinear[bin]};
        }
        const double a = res.magnitudes[bin - 1];
        const double b = res.magnitudes[bin];
        const double c = res.magnitudes[bin + 1];
        const double denom = a - 2.0 * b + c;
        double delta = 0.0;
        if (std::abs(denom) > 1e-12 && b >= a && b >= c) {
            delta = std::clamp(0.5 * (a - c) / denom, -0.5, 0.5);
        }
        const double refinedFreq = (static_cast<double>(bin) + delta) * df;
        // Parabolic peak amplitude in dB, clamped near bin peak
        const double refinedDb = b - 0.25 * (a - c) * delta;
        const double refinedLin = std::pow(10.0, refinedDb / 20.0);
        return {refinedFreq, std::max(res.magLinear[bin], refinedLin)};
    };

    const auto [f1, mag1] = refinePeak(fundBin);
    if (f1 <= 0.0 || mag1 <= 1e-12) return out;

    out.valid = true;
    out.fundamentalFreqHz = f1;
    out.fundamentalMag = mag1;
    out.fundamentalDb = 20.0 * std::log10(std::max(mag1, 1e-15));

    double harmSqSum = 0.0;
    const int limitH = std::max(2, maxHarmonics);
    for (int h = 1; h <= limitH; ++h) {
        const double targetF = static_cast<double>(h) * f1;
        if (targetF >= fs * 0.48) break;

        if (!std::isfinite(df) || df <= 0.0) break;
        const double binDouble = targetF / df;
        if (!std::isfinite(binDouble) || binDouble < 0.0 || binDouble >= static_cast<double>(halfN)) break;
        const size_t expectedBin = static_cast<size_t>(std::llround(binDouble));
        if (expectedBin >= halfN) break;

        const size_t searchRadius = (h == 1) ? 0 : std::max<size_t>(2, std::min<size_t>(8, expectedBin / 40));
        const size_t lo = (expectedBin > searchRadius) ? (expectedBin - searchRadius) : 1;
        const size_t hi = std::min(halfN - 1, expectedBin + searchRadius);

        size_t bestBin = expectedBin;
        double bestLin = -1.0;
        for (size_t b = lo; b <= hi; ++b) {
            if (res.magLinear[b] > bestLin) {
                bestLin = res.magLinear[b];
                bestBin = b;
            }
        }

        const auto [hf, hMag] = (h == 1) ? std::make_pair(f1, mag1) : refinePeak(bestBin);
        const double hDb = 20.0 * std::log10(std::max(hMag, 1e-15));

        HarmonicPeak pk;
        pk.order = h;
        pk.freqHz = hf;
        pk.magLinear = hMag;
        pk.magDb = hDb;
        pk.relDb = hDb - out.fundamentalDb;
        pk.phaseDeg = res.phases[bestBin];
        out.harmonics.push_back(pk);

        if (h >= 2) {
            harmSqSum += hMag * hMag;
        }
    }

    const double thdRatio = std::sqrt(harmSqSum) / std::max(mag1, 1e-15);
    out.thdPercent = thdRatio * 100.0;
    out.thdDb = 20.0 * std::log10(std::max(thdRatio, 1e-12));

    // SFDR: difference between fundamental and highest non-fundamental spur outside main lobe
    double maxSpurDb = -180.0;
    const size_t lobeGuard = std::max<size_t>(4, fundBin / 12);
    for (size_t i = 3; i + 1 < halfN; ++i) {
        if (i + lobeGuard >= fundBin && i <= fundBin + lobeGuard) continue;
        if (res.magnitudes[i] > maxSpurDb) {
            maxSpurDb = res.magnitudes[i];
        }
    }
    out.sfdrDb = std::max(0.0, out.fundamentalDb - maxSpurDb);
    return out;
}

} // namespace viospice
