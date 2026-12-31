// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Janada Sroor

#pragma once

#include <vector>
#include <complex>
#include <cstddef>

namespace viospice {

enum class FftWindow {
    Hann = 0,
    BlackmanHarris,
    Rectangular
};

struct HarmonicPeak {
    int order = 0;          // 1 = fundamental, 2 = 2nd harmonic, ...
    double freqHz = 0.0;
    double magLinear = 0.0; // Peak amplitude in signal units (V, A, W)
    double magDb = -180.0;  // 20*log10(magLinear)
    double relDb = 0.0;     // Relative to fundamental (dBc)
    double phaseDeg = 0.0;
};

struct HarmonicAnalysis {
    bool valid = false;
    double dcComponent = 0.0;
    double fundamentalFreqHz = 0.0;
    double fundamentalMag = 0.0;
    double fundamentalDb = -180.0;
    double thdPercent = 0.0;
    double thdDb = -180.0;
    double sfdrDb = 0.0;
    double sampleRateHz = 0.0;
    size_t fftSize = 0;
    std::vector<HarmonicPeak> harmonics;
};

struct FftResult {
    std::vector<double> frequencies;
    std::vector<double> magnitudes; // dBV / dBA (coherent-gain corrected)
    std::vector<double> magLinear;  // Linear peak amplitude
    std::vector<double> phases;     // Degrees
    HarmonicAnalysis analysis;
};

class FftAnalyzer {
public:
    static FftResult compute(const std::vector<double>& time,
                             const std::vector<double>& values,
                             FftWindow window = FftWindow::BlackmanHarris,
                             int maxHarmonics = 15);

private:
    static void fft(std::vector<std::complex<double>>& a, bool invert);
    static double apply_window(std::vector<double>& data, FftWindow window);
    static HarmonicAnalysis analyze_harmonics(const FftResult& res, double fs, size_t fftSize, int maxHarmonics);
};

} // namespace viospice
