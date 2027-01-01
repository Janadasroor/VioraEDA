/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "raw_data_parser.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

std::string toUpper(std::string_view s) {
    std::string out(s.size(), '\0');
    std::transform(s.begin(), s.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return out;
}

std::string trim(const std::string& s) {
    auto start = s.begin();
    while (start != s.end() && std::isspace(static_cast<unsigned char>(*start))) ++start;
    auto end = s.end();
    while (end != start && std::isspace(static_cast<unsigned char>(*(end - 1)))) --end;
    return std::string(start, end);
}

std::string toLower(std::string_view s) {
    std::string out(s.size(), '\0');
    std::transform(s.begin(), s.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string normalizeWaveformName(const std::string& rawName) {
    std::string name = trim(rawName);
    if (name.empty()) return rawName;

    // Handle V(net) or I(net) wrappers first so v(v1#input_impedance) stays V(V1#INPUT_IMPEDANCE)
    if (name.size() >= 4 && (name[1] == '(') && name.back() == ')') {
        char type = std::toupper(static_cast<unsigned char>(name[0]));
        std::string inner = toUpper(name.substr(2, name.size() - 3));
        return std::string(1, type) + "(" + inner + ")";
    }

    // Handle v1#branch -> I(V1) only when the suffix after '#' is literally "branch"
    size_t hashPos = name.find('#');
    if (hashPos != std::string::npos) {
        std::string before = name.substr(0, hashPos);
        std::string after = toLower(name.substr(hashPos + 1));
        if (after == "branch") {
            return "I(" + toUpper(before) + ")";
        }
    }

    // Handle @ref[param] -> I(REF) for common current parameters
    if (name.size() > 3 && name[0] == '@' && name.find('[') != std::string::npos && name.back() == ']') {
        size_t openBracket = name.find('[');
        std::string ref = toUpper(name.substr(1, openBracket - 1));
        std::string param = toLower(name.substr(openBracket + 1, name.size() - openBracket - 2));
        if (param == "i" || param == "id" || param == "ic" || param == "ib" || param == "ie") {
            // For transistors, we might want to keep the suffix, but for most, I(REF) is what's probed
            if (param == "ic") return "I(" + ref + "(C))";
            if (param == "ib") return "I(" + ref + "(B))";
            if (param == "ie") return "I(" + ref + "(E))";
            return "I(" + ref + ")";
        }
    }

    return toUpper(name);
}

// Tokenize a line into whitespace-separated tokens
std::vector<std::string> tokenize(std::string_view line) {
    std::vector<std::string> tokens;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        if (i == line.size()) break;
        size_t start = i;
        while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        tokens.emplace_back(line.substr(start, i - start));
    }
    return tokens;
}

bool parseDouble(std::string_view sv, double& out) {
    std::string str(sv);
    size_t pos = 0;
    try {
        out = std::stod(str, &pos);
        while (pos < str.size() && std::isspace(static_cast<unsigned char>(str[pos]))) ++pos;
        return pos == str.size();
    } catch (...) {
        return false;
    }
}

} // anonymous namespace

bool RawDataParser::loadRawAscii(const std::string& path, RawData* out, std::string* error) {
    if (!out) return false;

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        if (error) *error = "Could not open raw file: " + path;
        return false;
    }

    RawData data;
    std::string line;
    bool collectingData = false;
    bool isComplex = false;
    bool isBinaryFormat = false;
    int numVariables = 0;
    int numPoints = 0;
    std::vector<std::string> varNames;

    auto readHeaderLine = [&]() -> std::string {
        std::string l;
        if (std::getline(file, l)) {
            return trim(l);
        }
        return "";
    };

    while (file) {
        line = readHeaderLine();
        if (line.empty()) {
            if (file.eof()) break;
            continue;
        }

        if (line.rfind("No. Variables:", 0) == 0) {
            std::string sub = trim(line.substr(14));
            char* endptr = nullptr;
            long val = std::strtol(sub.c_str(), &endptr, 10);
            if (endptr != sub.c_str() && val >= 0 && val <= 5000) {
                numVariables = static_cast<int>(val);
            } else {
                if (error) *error = "Invalid or out-of-range variable count in raw file.";
                return false;
            }
        } else if (line.rfind("No. Points:", 0) == 0) {
            std::string sub = trim(line.substr(11));
            char* endptr = nullptr;
            long val = std::strtol(sub.c_str(), &endptr, 10);
            if (endptr != sub.c_str() && val >= 0 && val <= 100000000L) {
                numPoints = static_cast<int>(val);
            } else {
                if (error) *error = "Invalid or out-of-range point count in raw file.";
                return false;
            }
        } else if (line.rfind("Command:", 0) == 0) {
            auto hasWord = [](const std::string& hay, const std::string& word) -> bool {
                size_t pos = 0;
                while ((pos = hay.find(word, pos)) != std::string::npos) {
                    const bool leftOk = (pos == 0) || !std::isalnum(static_cast<unsigned char>(hay[pos - 1]));
                    const size_t end = pos + word.size();
                    const bool rightOk = (end == hay.size()) || !std::isalnum(static_cast<unsigned char>(hay[end]));
                    if (leftOk && rightOk) return true;
                    pos = end;
                }
                return false;
            };
            std::string cmd = toLower(trim(line.substr(8)));
            if (hasWord(cmd, "tran") || hasWord(cmd, "transient")) data.analysisType = SimAnalysisType::Transient;
            else if (hasWord(cmd, "net") || hasWord(cmd, "sp")) data.analysisType = SimAnalysisType::SParameter;
            else if (hasWord(cmd, "ac")) data.analysisType = SimAnalysisType::AC;
            else if (hasWord(cmd, "dc")) data.analysisType = SimAnalysisType::DC;
            else if (hasWord(cmd, "op")) data.analysisType = SimAnalysisType::OP;
            else if (hasWord(cmd, "noise")) data.analysisType = SimAnalysisType::Noise;
        } else if (line.rfind("Plotname:", 0) == 0) {
            auto hasWord = [](const std::string& hay, const std::string& word) -> bool {
                size_t pos = 0;
                while ((pos = hay.find(word, pos)) != std::string::npos) {
                    const bool leftOk = (pos == 0) || !std::isalnum(static_cast<unsigned char>(hay[pos - 1]));
                    const size_t end = pos + word.size();
                    const bool rightOk = (end == hay.size()) || !std::isalnum(static_cast<unsigned char>(hay[end]));
                    if (leftOk && rightOk) return true;
                    pos = end;
                }
                return false;
            };
            std::string plotName = toLower(trim(line.substr(9)));
            if (hasWord(plotName, "transient")) data.analysisType = SimAnalysisType::Transient;
            else if (hasWord(plotName, "ac")) data.analysisType = SimAnalysisType::AC;
            else if (hasWord(plotName, "dc")) data.analysisType = SimAnalysisType::DC;
            else if (hasWord(plotName, "op") || plotName.find("operating point") != std::string::npos) data.analysisType = SimAnalysisType::OP;
            else if (hasWord(plotName, "noise")) data.analysisType = SimAnalysisType::Noise;
        } else if (line.rfind("Title:", 0) == 0) {
            std::string title = toLower(trim(line.substr(6)));
            if (data.analysisType == SimAnalysisType::OP) {
                if (title.find("transient") != std::string::npos) data.analysisType = SimAnalysisType::Transient;
                else if (title.find("ac analysis") != std::string::npos) data.analysisType = SimAnalysisType::AC;
                else if (title.find("dc transfer") != std::string::npos) data.analysisType = SimAnalysisType::DC;
            }
        } else if (line.rfind("Flags:", 0) == 0) {
            std::string flags = toLower(line);
            if (flags.find("complex") != std::string::npos) isComplex = true;
        } else if (line.rfind("Variables:", 0) == 0) {
            if (numVariables <= 0 || numVariables > 5000) {
                if (error) *error = "Invalid or too many variables in raw file (>5000).";
                return false;
            }
            for (int i = 0; i < numVariables; ++i) {
                std::string vLine = readHeaderLine();
                auto parts = tokenize(vLine);
                if (parts.size() >= 2) {
                    std::string name = normalizeWaveformName(parts[1]);
                    varNames.push_back(name);
                    
                    // Auto-detect S-Parameters based on variable names, but only if not transient/dc/etc.
                    if ((name == "S(1,1)" || name == "S11" || name == "S(2,1)" || name == "S21") &&
                        (data.analysisType == SimAnalysisType::OP || data.analysisType == SimAnalysisType::SParameter || data.analysisType == SimAnalysisType::AC)) {
                        data.analysisType = SimAnalysisType::SParameter;
                    }
                } else if (parts.size() == 1 && i == 0) {
                    varNames.push_back("time");
                }
            }
        } else if (line.rfind("Values:", 0) == 0) {
            collectingData = true;
            isBinaryFormat = false;
            break;
        } else if (line.rfind("Binary:", 0) == 0) {
            collectingData = true;
            isBinaryFormat = true;
            break;
        }
    }

    if (!collectingData || varNames.empty() || numVariables <= 0 || numVariables > 5000 ||
        static_cast<int>(varNames.size()) != numVariables) {
        if (error) {
            std::ostringstream oss;
            oss << "Raw file had invalid or mismatched metadata: declared Vars=" << numVariables
                << ", parsed=" << varNames.size();
            *error = oss.str();
        }
        return false;
    }

    data.numVariables = numVariables;
    data.numPoints = numPoints;
    data.varNames = std::move(varNames);

    try {
        if (numVariables > 0) {
            data.y.resize(numVariables - 1);
            data.yPhase.resize(numVariables - 1);
            data.hasPhase.resize(numVariables - 1, false);
            
            // Hard limit to 100M points to prevent OOM/mimalloc corruption
            if (numPoints > 0 && numPoints < 100000000) {
                // reserve() is only an optimization: cap the TOTAL preallocation
                // across all vectors. Without this, `No. Variables: 5000` with
                // `No. Points: 99999999` attempts ~5000 x 100M x 8B x 3 vectors
                // (multi-TB). Each vector gets a share of the budget; geometric
                // push_back growth (with the bad_alloc catch below) covers more.
                constexpr long long kMaxTotalReserve = 64000000; // doubles (~512MB)
                const long long vecCount = 1 + 2 * static_cast<long long>(data.y.size());
                const long long perVec = vecCount > 0
                    ? std::max<long long>(1024, kMaxTotalReserve / vecCount) : 0;
                const auto n = static_cast<size_t>(std::min<long long>(numPoints, perVec));
                data.x.reserve(n);
                for (int i = 0; i < (int)data.y.size(); ++i) data.y[i].reserve(n);
                for (int i = 0; i < (int)data.yPhase.size(); ++i) data.yPhase[i].reserve(n);
            } else if (numPoints >= 100000000) {
                 if (error) *error = "Simulation results exceed 100 million points. Aborting to prevent crash.";
                 return false;
            }

            if (isBinaryFormat) {
                // S-parameter data is always complex — force complex reading
                bool forceComplex = isComplex || (data.analysisType == SimAnalysisType::SParameter);

                // The header reader already consumed the marker line's own
                // newline, so the stream sits at the payload start — unless
                // the writer left a blank line behind. A leading \n/\r here is
                // ambiguous (blank line vs first payload byte 0x0A/0x0D, which
                // would shift every 8-byte read by one and silently corrupt
                // the dataset), so disambiguate by size: the payload must be
                // exactly numPoints complete rows.
                if (numPoints > 0 && (file.peek() == '\n' || file.peek() == '\r')) {
                    const auto cur = file.tellg();
                    file.seekg(0, std::ios::end);
                    const auto end = file.tellg();
                    file.seekg(cur);
                    if (cur != std::streampos(-1) && end != std::streampos(-1)) {
                        const std::streamsize rowBytes =
                            (std::streamsize)(1 + (forceComplex ? 1 : 0) +
                                (numVariables - 1) * (forceComplex ? 2 : 1)) *
                            (std::streamsize)sizeof(double);
                        const std::streamsize remaining = end - cur;
                        const std::streamsize expect = (std::streamsize)numPoints * rowBytes;
                        if (remaining == expect + 1 || remaining == expect + 2) {
                            // Exactly one blank line (LF or CRLF): skip it.
                            char c; file.get(c);
                            if (c == '\r' && file.peek() == '\n') file.get(c);
                        }
                        // else: the byte is payload — leave the stream untouched.
                    }
                }

                int pointsParsed = 0;
                // Row-sized scratch: a truncated file must discard the partial
                // trailing row, never commit half of it (unchecked reads would
                // otherwise inject garbage doubles as valid data).
                std::vector<double> scratch(numVariables > 1 ? (size_t)(numVariables - 1) : 0);
                std::vector<double> scratchPhase(scratch.size());
                while (file) {
                    double xVal;
                    if (!file.read(reinterpret_cast<char*>(&xVal), sizeof(double))) break;

                    if (forceComplex) {
                        double xValImag = 0.0;
                        if (!file.read(reinterpret_cast<char*>(&xValImag), sizeof(double))) break;
                        // Frequency is always real, so we just use the real part.
                        (void)xValImag;
                    }

                    bool rowComplete = true;
                    for (int v = 1; v < numVariables; ++v) {
                        if (forceComplex) {
                            double re, im;
                            if (!file.read(reinterpret_cast<char*>(&re), sizeof(double)) ||
                                !file.read(reinterpret_cast<char*>(&im), sizeof(double))) {
                                rowComplete = false;
                                break;
                            }
                            scratch[v - 1] = std::hypot(re, im);
                            scratchPhase[v - 1] = std::atan2(im, re) * 180.0 / 3.14159265358979323846;
                        } else {
                            double val;
                            if (!file.read(reinterpret_cast<char*>(&val), sizeof(double))) {
                                rowComplete = false;
                                break;
                            }
                            scratch[v - 1] = val;
                        }
                    }
                    if (!rowComplete) break; // truncated trailing row: discard

                    data.x.push_back(xVal);
                    for (int v = 1; v < numVariables; ++v) {
                        data.y[v - 1].push_back(scratch[v - 1]);
                        if (forceComplex) {
                            data.yPhase[v - 1].push_back(scratchPhase[v - 1]);
                            data.hasPhase[v - 1] = true;
                        }
                    }
                    pointsParsed++;
                    if (numPoints > 0 && pointsParsed >= numPoints) break;
                }
                data.numPoints = pointsParsed;
            } else {
                int pointsParsed = 0;
                std::string token;

                // Row-sized scratch shared with the binary path above: a short
                // (truncated) trailing row is discarded whole. Committing it
                // partially would shift every following value into the wrong
                // column and desynchronize the dataset.
                std::vector<double> asciiScratch(numVariables > 1 ? (size_t)(numVariables - 1) : 0);
                std::vector<double> asciiScratchPhase(asciiScratch.size());
                std::vector<char> asciiScratchComplex(asciiScratch.size(), 0);
                auto parseComplex = [&](const std::string& t, double& mag, double& phase, bool& isComplexVal) -> bool {
                    std::string s = t;
                    if (s.size() >= 2 && s.front() == '(' && s.back() == ')') s = s.substr(1, s.size() - 2);
                    size_t commaPos = s.find(',');
                    if (commaPos != std::string::npos) {
                        double re = 0.0, im = 0.0;
                        if (!parseDouble(s.substr(0, commaPos), re) ||
                            !parseDouble(s.substr(commaPos + 1), im)) {
                            return false;
                        }
                        mag = std::hypot(re, im);
                        phase = std::atan2(im, re) * 180.0 / 3.14159265358979323846;
                        isComplexVal = true;
                        return true;
                    }
                    if (!parseDouble(s, mag)) {
                        return false;
                    }
                    phase = 0.0;
                    isComplexVal = false;
                    return true;
                };

                auto isPointIndexToken = [](const std::string& s) -> bool {
                    if (s.empty()) return false;
                    for (char ch : s) {
                        if (!std::isdigit(static_cast<unsigned char>(ch))) return false;
                    }
                    return true;
                };

                while (file >> token) {
                    // Validate leading point index; do not silently consume a value token as an index
                    if (!isPointIndexToken(token)) break;
                    if (!(file >> token)) break; // This is the X value

                    double xVal = 0.0;
                    bool xOk = false;
                    size_t commaPos = token.find(',');
                    if (commaPos != std::string::npos) {
                        xOk = parseDouble(token.substr(0, commaPos), xVal);
                    } else {
                        xOk = parseDouble(token, xVal);
                    }
                    if (!xOk) break;

                    bool rowComplete = true;
                    for (int v = 1; v < numVariables; ++v) {
                        if (!(file >> token)) { rowComplete = false; break; }
                        double mag = 0.0, phase = 0.0;
                        bool isComplexVal = false;
                        if (!parseComplex(token, mag, phase, isComplexVal)) {
                            rowComplete = false;
                            break;
                        }

                        asciiScratch[v - 1] = mag;
                        asciiScratchPhase[v - 1] = phase;
                        asciiScratchComplex[v - 1] = isComplexVal ? 1 : 0;
                    }
                    if (!rowComplete) break; // short trailing row: discard whole

                    data.x.push_back(xVal);
                    for (int v = 1; v < numVariables; ++v) {
                        data.y[v - 1].push_back(asciiScratch[v - 1]);
                        data.yPhase[v - 1].push_back(asciiScratchPhase[v - 1]);
                        if (asciiScratchComplex[v - 1]) data.hasPhase[v - 1] = true;
                    }
                    pointsParsed++;
                    if (numPoints > 0 && pointsParsed >= numPoints) break;
                }
                data.numPoints = pointsParsed;
            }
        }
    } catch (const std::bad_alloc&) {
        if (error) *error = "Memory allocation failed for simulation results.";
        return false;
    }

    *out = std::move(data);
    return true;
}

SimResults RawData::toSimResults() const {
    SimResults res;
    res.analysisType = analysisType;
    res.xAxisName = varNames.empty() ? "time" : varNames[0];

    if (!varNames.empty()) {
        std::string axisName = toUpper(trim(varNames[0]));
        if (axisName == "TIME" && res.analysisType == SimAnalysisType::OP && numPoints > 1) {
            res.analysisType = SimAnalysisType::Transient;
        } else if ((axisName == "FREQ" || axisName == "FREQUENCY") && res.analysisType == SimAnalysisType::OP && numPoints > 1) {
            res.analysisType = SimAnalysisType::AC;
        }
    }

    if (numPoints <= 0) return res;

    std::vector<double> stdX(x.begin(), x.end());

    for (size_t i = 1; i < varNames.size(); ++i) {
        const std::string& rawName = varNames[i];
        const std::string name = normalizeWaveformName(rawName);
        SimWaveform w;
        w.name = name;
        w.xData = stdX;

        if (i - 1 < y.size()) {
            w.yData = std::vector<double>(y[i - 1].begin(), y[i - 1].end());
            if (i - 1 < yPhase.size() && i - 1 < hasPhase.size() && hasPhase[i - 1]) {
                w.yPhase = std::vector<double>(yPhase[i - 1].begin(), yPhase[i - 1].end());
            }
        }
        res.waveforms.push_back(std::move(w));

        if (numPoints == 1 && i - 1 < y.size()) {
            double val = y[i-1].empty() ? 0.0 : y[i-1][0];
            if (name.size() > 2 && name.substr(0, 2) == "V(") {
                std::string node = name.substr(2);
                if (!node.empty() && node.back() == ')') node.pop_back();
                res.nodeVoltages[node] = val;
            } else if (name.size() > 2 && name.substr(0, 2) == "I(") {
                std::string branch = name.substr(2);
                if (!branch.empty() && branch.back() == ')') branch.pop_back();
                res.branchCurrents[branch] = val;
            }
        }
    }

    if (res.analysisType == SimAnalysisType::SParameter) {
        // Clamp to actually-parsed data: a truncated file can deliver fewer
        // rows than the header claimed, and toSimResults must never index
        // past the ragged vectors.
        const size_t nPts = numPoints > 0 ? std::min<size_t>((size_t)numPoints, x.size()) : 0;
        res.sParameterResults.resize(nPts);
        for (size_t p = 0; p < nPts; ++p) {
            res.sParameterResults[p].frequency = x[p];
        }

        for (size_t i = 1; i < varNames.size(); ++i) {
            const std::string name = normalizeWaveformName(varNames[i]);
            // Match S(1,1), S(2,1)... or S11, S21...
            bool isS11 = (name == "S(1,1)" || name == "S11");
            bool isS21 = (name == "S(2,1)" || name == "S21");
            bool isS12 = (name == "S(1,2)" || name == "S12");
            bool isS22 = (name == "S(2,2)" || name == "S22");

            if (isS11 || isS21 || isS12 || isS22) {
                if (i - 1 >= y.size() || i - 1 >= hasPhase.size() || i - 1 >= yPhase.size()) continue;
                for (size_t p = 0; p < nPts; ++p) {
                    if (p >= y[i-1].size()) break;
                    double mag = y[i-1][p];
                    double phase = (hasPhase[i - 1] && p < yPhase[i - 1].size()) ? yPhase[i - 1][p] : 0.0;
                    std::complex<double> val;
                    if (mag >= 0.0) {
                        val = std::polar(mag, phase * (3.14159265358979323846 / 180.0));
                    } else {
                        val = std::polar(-mag, (phase + 180.0) * (3.14159265358979323846 / 180.0));
                    }
                    if (isS11) res.sParameterResults[p].s11 = val;
                    else if (isS21) res.sParameterResults[p].s21 = val;
                    else if (isS12) res.sParameterResults[p].s12 = val;
                    else if (isS22) res.sParameterResults[p].s22 = val;
                }
            }
        }
    }

    return res;
}

SimResults::Snapshot SimResults::interpolateAt(double t) const {
    Snapshot snap;
    for (const auto& wave : waveforms) {
        // Guard both axes and clamp to their common prefix: a ragged wave
        // (y shorter than x) must not deref/index past yData.
        if (wave.xData.empty() || wave.yData.empty()) continue;
        const size_t n = std::min(wave.xData.size(), wave.yData.size());

        double val = 0.0;
        if (t <= wave.xData.front()) {
            val = wave.yData.front();
        } else if (t >= wave.xData[n - 1]) {
            val = wave.yData[n - 1];
        } else {
            auto it = std::lower_bound(wave.xData.begin(), wave.xData.begin() + n, t);
            size_t i1 = std::distance(wave.xData.begin(), it);
            if (i1 == 0) {
                val = wave.yData.front();
            } else if (i1 >= n) {
                val = wave.yData[n - 1];
            } else {
                size_t i0 = i1 - 1;
                double x0 = wave.xData[i0];
                double x1 = wave.xData[i1];
                double y0 = wave.yData[i0];
                double y1 = wave.yData[i1];
                if (std::abs(x1 - x0) < 1e-18) {
                    val = y0;
                } else {
                    double factor = (t - x0) / (x1 - x0);
                    val = y0 + factor * (y1 - y0);
                }
            }
        }

        if (wave.name.size() > 3 && (wave.name.substr(0, 2) == "V(" || wave.name.substr(0, 2) == "v(")) {
            std::string node = wave.name.substr(2, wave.name.size() - 3);
            snap.nodeVoltages[node] = val;
        } else if (wave.name.size() > 3 && (wave.name.substr(0, 2) == "I(" || wave.name.substr(0, 2) == "i(")) {
            std::string branch = wave.name.substr(2, wave.name.size() - 3);
            snap.branchCurrents[branch] = val;
        }
    }
    return snap;
}
