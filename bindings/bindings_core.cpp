/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file bindings_core.cpp
 * @brief nanobind Python bindings for the headless VioSpice solver.
 *
 * Usage from Python:
 *     import vspice
 *     value, ok = vspice.parse_spice_number("4.7u")
 *     results = vspice.SimResults()
 *     wf = vspice.SimWaveform("V(out)", [0,1,2], [0, 1.5, 3.0])
 *     arr = wf.y  # numpy array (zero-copy view)
 */

#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/complex.h>
#include <nanobind/stl/function.h>
#include <nanobind/stl/optional.h>
#include <nanobind/ndarray.h>
#include <nanobind/trampoline.h>

#include "sim_value_parser.h"
#include "sim_results.h"
#include "sim_netlist.h"
#include "sim_math.h"
#include "sim_model_parser.h"
#include "sim_meas_evaluator.h"
#include "raw_data_parser.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <filesystem>
#include <fstream>
#include <array>
#include <algorithm>
#include <atomic>
#include <ctime>

#include <chrono>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <poll.h>
#include <signal.h>
#include <fcntl.h>
#endif

namespace fs = std::filesystem;

namespace nb = nanobind;

// ---------------------------------------------------------------------------
// Helper: convert std::vector<double> to a numpy ndarray (copies data, safe)
// ---------------------------------------------------------------------------
static nb::ndarray<double, nb::numpy> vec_to_ndarray(const std::vector<double>& v) {
    if (v.empty()) {
        return nb::ndarray<double, nb::numpy>(nullptr, {0}, {});
    }
    auto* buf = new std::vector<double>(v);
    return nb::ndarray<double, nb::numpy>(
        buf->data(), {buf->size()}, {},
        nb::capsule(buf, [](void* p) noexcept { delete static_cast<std::vector<double>*>(p); })
    );
}

// ---------------------------------------------------------------------------
// parse_spice_number — standalone function
// ---------------------------------------------------------------------------
static std::tuple<double, bool> parse_spice_number(const std::string& text) {
    double value = 0.0;
    bool ok = SimValueParser::parseSpiceNumber(text, value);
    return {value, ok};
}

NB_MODULE(_core, m) {
    // -----------------------------------------------------------------------
    // Module docstring
    // -----------------------------------------------------------------------
    m.doc() = R"(
VioSpice headless solver — Python bindings via nanobind.

Core features:
  - SPICE number parser (engineering suffixes, micro/omega variants)
  - Waveform data structures with zero-copy numpy views
  - Simulation results container
  - Measurement evaluators (.meas statements)
  - RF / S-parameter utilities
    )";

    // -----------------------------------------------------------------------
    // Standalone functions
    // -----------------------------------------------------------------------
    m.def("parse_spice_number", &parse_spice_number,
          nb::arg("text"),
          R"(Parse a SPICE-style number string (e.g. '4.7u', '1k', '2meg').

Returns (value: float, ok: bool).
)");

    m.def("format_spice_number",
          [](double value, int precision) {
              // Re-implement here since the original is in the Qt-heavy file
              if (value == 0.0) return std::string("0");
              std::string sign = value < 0 ? "-" : "";
              double abs_val = std::abs(value);
              struct Suffix { double scale; const char* s; };
              static const Suffix suffixes[] = {
                  {1e12, "t"}, {1e9, "g"}, {1e6, "meg"}, {1e3, "k"},
                  {1.0, ""}, {1e-3, "m"}, {1e-6, "u"},
                  {1e-9, "n"}, {1e-12, "p"}, {1e-15, "f"},
              };
              double chosen_scale = 1.0;
              const char* chosen_suffix = "";
              for (const auto& s : suffixes) {
                  double scaled = abs_val / s.scale;
                  if (scaled >= 1.0 && scaled < 1000.0) {
                      chosen_scale = s.scale;
                      chosen_suffix = s.s;
                      break;
                  }
              }
              char buf[64];
              const int clamped_prec = std::max(1, std::min(precision, 15));
              snprintf(buf, sizeof(buf), "%.*g", clamped_prec, abs_val / chosen_scale);
              // Strip trailing zeros
              std::string out(buf);
              if (out.find('.') != std::string::npos) {
                  while (out.back() == '0') out.pop_back();
                  if (out.back() == '.') out.pop_back();
              }
              return sign + out + chosen_suffix;
          },
          nb::arg("value"), nb::arg("precision") = 6,
          "Format a float with SPICE engineering suffixes.");

    // -----------------------------------------------------------------------
    // Enums
    // -----------------------------------------------------------------------
    nb::enum_<SimAnalysisType>(m, "SimAnalysisType")
        .value("OP", SimAnalysisType::OP)
        .value("Transient", SimAnalysisType::Transient)
        .value("AC", SimAnalysisType::AC)
        .value("DC", SimAnalysisType::DC)
        .value("MonteCarlo", SimAnalysisType::MonteCarlo)
        .value("Sensitivity", SimAnalysisType::Sensitivity)
        .value("ParametricSweep", SimAnalysisType::ParametricSweep)
        .value("Noise", SimAnalysisType::Noise)
        .value("Distortion", SimAnalysisType::Distortion)
        .value("Optimization", SimAnalysisType::Optimization)
        .value("FFT", SimAnalysisType::FFT)
        .value("RealTime", SimAnalysisType::RealTime)
        .value("SParameter", SimAnalysisType::SParameter);

    nb::enum_<SimIntegrationMethod>(m, "SimIntegrationMethod")
        .value("BackwardEuler", SimIntegrationMethod::BackwardEuler)
        .value("Trapezoidal", SimIntegrationMethod::Trapezoidal)
        .value("Gear2", SimIntegrationMethod::Gear2);

    nb::enum_<SimTransientStorageMode>(m, "SimTransientStorageMode")
        .value("Full", SimTransientStorageMode::Full)
        .value("Strided", SimTransientStorageMode::Strided)
        .value("AutoDecimate", SimTransientStorageMode::AutoDecimate);

    // -----------------------------------------------------------------------
    // SParameterPoint
    // -----------------------------------------------------------------------
    nb::class_<SParameterPoint>(m, "SParameterPoint")
        .def_rw("frequency", &SParameterPoint::frequency)
        .def_rw("s11", &SParameterPoint::s11)
        .def_rw("s12", &SParameterPoint::s12)
        .def_rw("s21", &SParameterPoint::s21)
        .def_rw("s22", &SParameterPoint::s22);

    // -----------------------------------------------------------------------
    // SimWaveform — with zero-copy numpy arrays
    // -----------------------------------------------------------------------
    nb::class_<SimWaveform>(m, "SimWaveform")
        .def(nb::init<>(),
             "Default constructor (empty waveform).")
        .def(nb::init<std::string, std::vector<double>, std::vector<double>>(),
             nb::arg("name"), nb::arg("x_data"), nb::arg("y_data"),
             "Construct a waveform with name, x-data, and y-data.")
        .def_rw("name", &SimWaveform::name)
        .def_prop_rw("x",
            [](const SimWaveform& w) -> nb::object { return nb::cast(w.xData); },
            [](SimWaveform& w, const std::vector<double>& v) { w.xData = v; },
            "X-axis data as list (time or frequency).")
        .def_prop_rw("y",
            [](const SimWaveform& w) -> nb::object { return nb::cast(w.yData); },
            [](SimWaveform& w, const std::vector<double>& v) { w.yData = v; },
            "Y-axis data as list (voltage/current magnitude).")
        .def_prop_rw("phase",
            [](const SimWaveform& w) -> nb::object { return nb::cast(w.yPhase); },
            [](SimWaveform& w, const std::vector<double>& v) { w.yPhase = v; },
            "Phase data (degrees) for AC analysis.")
        .def("stats",
            [](const SimWaveform& w) -> std::map<std::string, double> {
                if (w.yData.empty()) return {{"count", 0}};
                double sum = 0, sq_sum = 0, mn = w.yData[0], mx = w.yData[0];
                for (double v : w.yData) {
                    sum += v; sq_sum += v * v;
                    if (v < mn) mn = v; if (v > mx) mx = v;
                }
                double n = static_cast<double>(w.yData.size());
                return {
                    {"count", n},
                    {"min", mn},
                    {"max", mx},
                    {"avg", sum / n},
                    {"rms", std::sqrt(sq_sum / n)},
                    {"pp", mx - mn},
                };
            },
            "Compute summary statistics (min, max, avg, rms, pp).")
        .def("__repr__",
            [](const SimWaveform& w) {
                char buf[128];
                snprintf(buf, sizeof(buf), "<SimWaveform '%s' points=%zu>",
                         w.name.c_str(), w.yData.size());
                return std::string(buf);
            });

    // -----------------------------------------------------------------------
    // SimResults
    // -----------------------------------------------------------------------
    nb::class_<SimResults>(m, "SimResults")
        .def(nb::init<>())
        .def_rw("schema_version", &SimResults::schemaVersion)
        .def_rw("analysis_type", &SimResults::analysisType)
        .def_rw("x_axis_name", &SimResults::xAxisName)
        .def_rw("y_axis_name", &SimResults::yAxisName)
        .def_prop_rw("waveforms",
            [](const SimResults& r) -> nb::object { return nb::cast(r.waveforms); },
            [](SimResults& r, const std::vector<SimWaveform>& v) { r.waveforms = v; },
            "List of SimWaveform objects.")
        .def_prop_rw("node_voltages",
            [](const SimResults& r) -> nb::object { return nb::cast(r.nodeVoltages); },
            [](SimResults& r, const std::map<std::string, double>& v) { r.nodeVoltages = v; },
            "Node voltages map.")
        .def_prop_rw("branch_currents",
            [](const SimResults& r) -> nb::object { return nb::cast(r.branchCurrents); },
            [](SimResults& r, const std::map<std::string, double>& v) { r.branchCurrents = v; },
            "Branch currents map.")
        .def_prop_rw("diagnostics",
            [](const SimResults& r) -> nb::object { return nb::cast(r.diagnostics); },
            [](SimResults& r, const std::vector<std::string>& v) { r.diagnostics = v; },
            "Diagnostic messages.")
        .def_prop_rw("s_parameter_results",
            [](const SimResults& r) -> nb::object { return nb::cast(r.sParameterResults); },
            [](SimResults& r, const std::vector<SParameterPoint>& v) { r.sParameterResults = v; },
            "S-parameter results.")
        .def_prop_rw("rf_z0",
            [](const SimResults& r) -> double { return r.rfZ0; },
            [](SimResults& r, double v) { r.rfZ0 = v; },
            "Reference impedance.")
        .def("is_schema_compatible", &SimResults::isSchemaCompatible)
        .def("to_dict",
            [](const SimResults& r) -> nb::object {
                nb::dict result;
                result["analysis_type"] = nb::cast(static_cast<int>(r.analysisType));
                result["waveform_count"] = (int)r.waveforms.size();
                result["node_count"] = (int)r.nodeVoltages.size();
                result["branch_count"] = (int)r.branchCurrents.size();
                result["diagnostics"] = nb::cast(r.diagnostics);
                return nb::cast(result);
            },
            "Return a compact Python dict with summary info.");

    // -----------------------------------------------------------------------
    // SimAnalysisConfig (minimal binding for key fields)
    // -----------------------------------------------------------------------
    nb::class_<SimAnalysisConfig>(m, "SimAnalysisConfig")
        .def(nb::init<>())
        .def_prop_rw("type",
            [](const SimAnalysisConfig& c) { return c.type; },
            [](SimAnalysisConfig& c, SimAnalysisType v) { c.type = v; })
        .def_prop_rw("t_stop",
            [](const SimAnalysisConfig& c) { return c.tStop; },
            [](SimAnalysisConfig& c, double v) { c.tStop = v; })
        .def_prop_rw("t_start",
            [](const SimAnalysisConfig& c) { return c.tStart; },
            [](SimAnalysisConfig& c, double v) { c.tStart = v; })
        .def_prop_rw("t_step",
            [](const SimAnalysisConfig& c) { return c.tStep; },
            [](SimAnalysisConfig& c, double v) { c.tStep = v; })
        .def_prop_rw("f_start",
            [](const SimAnalysisConfig& c) { return c.fStart; },
            [](SimAnalysisConfig& c, double v) { c.fStart = v; })
        .def_prop_rw("f_stop",
            [](const SimAnalysisConfig& c) { return c.fStop; },
            [](SimAnalysisConfig& c, double v) { c.fStop = v; })
        .def_prop_rw("f_points",
            [](const SimAnalysisConfig& c) { return c.fPoints; },
            [](SimAnalysisConfig& c, int v) { c.fPoints = v; })
        .def_prop_rw("rf_z0",
            [](const SimAnalysisConfig& c) { return c.rfZ0; },
            [](SimAnalysisConfig& c, double v) { c.rfZ0 = v; })
        .def_prop_rw("integration_method",
            [](const SimAnalysisConfig& c) { return c.integrationMethod; },
            [](SimAnalysisConfig& c, SimIntegrationMethod v) { c.integrationMethod = v; })
        .def_prop_rw("rel_tol",
            [](const SimAnalysisConfig& c) { return c.relTol; },
            [](SimAnalysisConfig& c, double v) { c.relTol = v; })
        .def_prop_rw("abs_tol",
            [](const SimAnalysisConfig& c) { return c.absTol; },
            [](SimAnalysisConfig& c, double v) { c.absTol = v; });

    // -----------------------------------------------------------------------
    // SimComponentType enum
    // -----------------------------------------------------------------------
    nb::enum_<SimComponentType>(m, "SimComponentType")
        .value("Resistor", SimComponentType::Resistor)
        .value("Capacitor", SimComponentType::Capacitor)
        .value("Inductor", SimComponentType::Inductor)
        .value("VoltageSource", SimComponentType::VoltageSource)
        .value("CurrentSource", SimComponentType::CurrentSource)
        .value("Diode", SimComponentType::Diode)
        .value("BJT_NPN", SimComponentType::BJT_NPN)
        .value("BJT_PNP", SimComponentType::BJT_PNP)
        .value("MOSFET_NMOS", SimComponentType::MOSFET_NMOS)
        .value("MOSFET_PMOS", SimComponentType::MOSFET_PMOS)
        .value("JFET_NJF", SimComponentType::JFET_NJF)
        .value("JFET_PJF", SimComponentType::JFET_PJF)
        .value("OpAmpMacro", SimComponentType::OpAmpMacro)
        .value("Switch", SimComponentType::Switch)
        .value("TransmissionLine", SimComponentType::TransmissionLine)
        .value("SubcircuitInstance", SimComponentType::SubcircuitInstance)
        .value("VCVS", SimComponentType::VCVS)
        .value("VCCS", SimComponentType::VCCS)
        .value("CCVS", SimComponentType::CCVS)
        .value("CCCS", SimComponentType::CCCS)
        .value("B_VoltageSource", SimComponentType::B_VoltageSource)
        .value("B_CurrentSource", SimComponentType::B_CurrentSource);

    // -----------------------------------------------------------------------
    // ToleranceDistribution enum
    // -----------------------------------------------------------------------
    nb::enum_<ToleranceDistribution>(m, "ToleranceDistribution")
        .value("Uniform", ToleranceDistribution::Uniform)
        .value("Gaussian", ToleranceDistribution::Gaussian)
        .value("WorstCase", ToleranceDistribution::WorstCase);

    // -----------------------------------------------------------------------
    // SimNode
    // -----------------------------------------------------------------------
    nb::class_<SimNode>(m, "SimNode")
        .def(nb::init<>())
        .def(nb::init<int, std::string>(), nb::arg("id"), nb::arg("name"))
        .def_rw("id", &SimNode::id)
        .def_rw("name", &SimNode::name)
        .def("__repr__", [](const SimNode& n) {
            char buf[64];
            snprintf(buf, sizeof(buf), "<SimNode id=%d name='%s'>", n.id, n.name.c_str());
            return std::string(buf);
        });

    // -----------------------------------------------------------------------
    // SimModel
    // -----------------------------------------------------------------------
    nb::class_<SimModel>(m, "SimModel")
        .def(nb::init<>())
        .def(nb::init<std::string, SimComponentType>(),
             nb::arg("name"), nb::arg("type"))
        .def_rw("name", &SimModel::name)
        .def_rw("type", &SimModel::type)
        .def_prop_rw("params",
            [](const SimModel& m) -> nb::object { return nb::cast(m.params); },
            [](SimModel& m, const std::map<std::string, double>& v) { m.params = v; },
            "Model parameters (e.g. IS, BF, VTO for transistors).")
        .def("__repr__", [](const SimModel& m) {
            return "<SimModel '" + m.name + "' type=" + std::to_string(static_cast<int>(m.type)) +
                   " params=" + std::to_string(m.params.size()) + ">";
        });

    // -----------------------------------------------------------------------
    // SimTolerance
    // -----------------------------------------------------------------------
    nb::class_<SimTolerance>(m, "SimTolerance")
        .def(nb::init<>())
        .def(nb::init<double, ToleranceDistribution>(),
             nb::arg("value"), nb::arg("distribution"))
        .def_rw("value", &SimTolerance::value)
        .def_rw("distribution", &SimTolerance::distribution)
        .def_rw("lot_id", &SimTolerance::lotId)
        .def("__repr__", [](const SimTolerance& t) {
            return "<SimTolerance " + std::to_string(t.value * 100) + "%>";
        });

    // -----------------------------------------------------------------------
    // SimComponentInstance
    // -----------------------------------------------------------------------
    nb::class_<SimComponentInstance>(m, "SimComponentInstance")
        .def(nb::init<>())
        .def(nb::init<std::string, SimComponentType, std::vector<int>>(),
             nb::arg("name"), nb::arg("type"), nb::arg("nodes"),
             "Create a component instance (e.g. R1, Q1, V1).")
        .def_rw("name", &SimComponentInstance::name)
        .def_rw("type", &SimComponentInstance::type)
        .def_rw("nodes", &SimComponentInstance::nodes)
        .def_prop_rw("params",
            [](const SimComponentInstance& c) -> nb::object { return nb::cast(c.params); },
            [](SimComponentInstance& c, const std::map<std::string, double>& v) { c.params = v; },
            "Numeric parameters (e.g. resistance, capacitance).")
        .def_prop_rw("param_expressions",
            [](const SimComponentInstance& c) -> nb::object { return nb::cast(c.paramExpressions); },
            [](SimComponentInstance& c, const std::map<std::string, std::string>& v) { c.paramExpressions = v; },
            "Symbolic parameter expressions (e.g. '{RVAL*1.2}').")
        .def_prop_rw("tolerances",
            [](const SimComponentInstance& c) -> nb::object { return nb::cast(c.tolerances); },
            [](SimComponentInstance& c, const std::map<std::string, SimTolerance>& v) { c.tolerances = v; },
            "Parameter tolerances for Monte Carlo / sensitivity analysis.")
        .def_rw("model_name", &SimComponentInstance::modelName)
        .def_rw("subcircuit_name", &SimComponentInstance::subcircuitName)
        .def("__repr__", [](const SimComponentInstance& c) {
            return "<SimComponent '" + c.name + "' type=" + std::to_string(static_cast<int>(c.type)) +
                   " nodes=" + std::to_string(c.nodes.size()) + ">";
        })
        .def("to_spice", [](const SimComponentInstance& c) -> std::string {
            // Generate a simple SPICE netlist line
            std::string line = c.name;
            for (int n : c.nodes) line += " " + std::to_string(n);
            // Add key parameters
            for (const auto& [k, v] : c.params) {
                char buf[64];
                snprintf(buf, sizeof(buf), " %s=%.6g", k.c_str(), v);
                line += buf;
            }
            return line;
        }, "Generate a SPICE netlist line for this component.");

    // -----------------------------------------------------------------------
    // SimSubcircuit
    // -----------------------------------------------------------------------
    nb::class_<SimSubcircuit>(m, "SimSubcircuit")
        .def(nb::init<>())
        .def(nb::init<std::string, std::vector<std::string>>(),
             nb::arg("name"), nb::arg("pin_names"),
             "Create a subcircuit definition.")
        .def_rw("name", &SimSubcircuit::name)
        .def_rw("pin_names", &SimSubcircuit::pinNames)
        .def_prop_rw("components",
            [](const SimSubcircuit& s) -> nb::object { return nb::cast(s.components); },
            [](SimSubcircuit& s, const std::vector<SimComponentInstance>& v) { s.components = v; },
            "Components inside the subcircuit.")
        .def_prop_rw("models",
            [](const SimSubcircuit& s) -> nb::object { return nb::cast(s.models); },
            [](SimSubcircuit& s, const std::map<std::string, SimModel>& v) { s.models = v; },
            "Models used inside the subcircuit.")
        .def_prop_rw("parameters",
            [](const SimSubcircuit& s) -> nb::object { return nb::cast(s.parameters); },
            [](SimSubcircuit& s, const std::map<std::string, double>& v) { s.parameters = v; },
            "Subcircuit parameters.")
        .def("__repr__", [](const SimSubcircuit& s) {
            return "<SimSubcircuit '" + s.name + "' pins=" + std::to_string(s.pinNames.size()) +
                   " comps=" + std::to_string(s.components.size()) + ">";
        });

    // -----------------------------------------------------------------------
    // SimNetlist
    // -----------------------------------------------------------------------
    nb::class_<SimNetlist>(m, "SimNetlist")
        .def(nb::init<>(), "Create an empty netlist.")
        .def("add_node", &SimNetlist::addNode,
             nb::arg("name"),
             "Add a named node. Returns the node ID (0 = ground).")
        .def("ground_node", &SimNetlist::groundNode,
             "Return the ground node ID (always 0).")
        .def("add_component", &SimNetlist::addComponent,
             nb::arg("comp"),
             "Add a component instance to the netlist.")
        .def("add_model", &SimNetlist::addModel,
             nb::arg("model"),
             "Add a SPICE model definition.")
        .def("add_subcircuit", &SimNetlist::addSubcircuit,
             nb::arg("sub"),
             "Add a subcircuit definition.")
        .def("set_parameter", &SimNetlist::setParameter,
             nb::arg("name"), nb::arg("value"),
             "Set a global parameter (e.g. TEMP, RVAL).")
        .def("get_parameter", &SimNetlist::getParameter,
             nb::arg("name"), nb::arg("default_val") = 0.0,
             "Get a global parameter value.")
        .def("add_auto_probe", &SimNetlist::addAutoProbe,
             nb::arg("signal_name"),
             "Mark a signal for automatic probing during simulation.")
        .def("flatten", &SimNetlist::flatten,
             "Expand all subcircuits into primitive components.")
        .def("evaluate_expressions", &SimNetlist::evaluateExpressions,
             "Resolve all parameter expressions into numeric values.")
        .def_prop_rw("analysis",
            [](SimNetlist& n) -> const SimAnalysisConfig& { return n.analysis(); },
            [](SimNetlist& n, const SimAnalysisConfig& v) { n.setAnalysis(v); },
            nb::rv_policy::reference_internal,
            "Simulation analysis configuration.")
        .def_prop_rw("components",
            [](const SimNetlist& n) -> nb::object { return nb::cast(n.components()); },
            [](SimNetlist& n, const std::vector<SimComponentInstance>& v) {
                n.mutableComponents() = v;
            },
            "All component instances in the netlist.")
        .def_prop_rw("models",
            [](const SimNetlist& n) -> nb::object { return nb::cast(n.models()); },
            [](SimNetlist& n, const std::map<std::string, SimModel>& v) {
                n.mutableModels() = v;
            },
            "All model definitions.")
        .def_prop_rw("subcircuits",
            [](const SimNetlist& n) -> nb::object { return nb::cast(n.subcircuits()); },
            [](SimNetlist& n, const std::map<std::string, SimSubcircuit>& v) {
                n.mutableSubcircuits() = v;
            },
            "All subcircuit definitions.")
        .def("auto_probes",
            [](const SimNetlist& n) -> nb::object { return nb::cast(n.autoProbes()); },
            "Signals to probe during simulation (read-only).")
        .def("diagnostics",
            [](const SimNetlist& n) -> nb::object { return nb::cast(n.diagnostics()); },
            "Diagnostic messages from netlist parsing (read-only).")
        .def("node_count", &SimNetlist::nodeCount,
             "Total number of nodes in the netlist.")
        .def("find_node", &SimNetlist::findNode,
             nb::arg("name"),
             "Find a node ID by name. Returns -1 if not found.")
        .def("node_name", &SimNetlist::nodeName,
             nb::arg("id"),
             "Get a node name by ID.")
        .def("find_model",
            [](const SimNetlist& n, const std::string& name) -> nb::object {
                const SimModel* m = n.findModel(name);
                if (!m) return nb::none();
                return nb::cast(*m);  // Return a copy
            },
            nb::arg("name"),
            "Find a model by name, or None.")
        .def("find_subcircuit",
            [](const SimNetlist& n, const std::string& name) -> nb::object {
                const SimSubcircuit* s = n.findSubcircuit(name);
                if (!s) return nb::none();
                return nb::cast(*s);  // Return a copy
            },
            nb::arg("name"),
            "Find a subcircuit by name, or None.")
        .def("to_dict",
            [](const SimNetlist& n) -> nb::object {
                nb::dict result;
                result["nodes"] = n.nodeCount();
                result["components"] = (int)n.components().size();
                result["models"] = (int)n.models().size();
                result["subcircuits"] = (int)n.subcircuits().size();
                result["diagnostics"] = nb::cast(n.diagnostics());
                return nb::cast(result);
            },
            "Return a compact Python dict with netlist summary.")
        .def("__repr__", [](const SimNetlist& n) {
            return "<SimNetlist nodes=" + std::to_string(n.nodeCount()) +
                   " comps=" + std::to_string(n.components().size()) +
                   " models=" + std::to_string(n.models().size()) + ">";
        });

    // -----------------------------------------------------------------------
    // MeasFunction enum
    // -----------------------------------------------------------------------
    nb::enum_<MeasFunction>(m, "MeasFunction")
        .value("FIND", MeasFunction::FIND)
        .value("DERIV", MeasFunction::DERIV)
        .value("PARAM", MeasFunction::PARAM)
        .value("MAX", MeasFunction::MAX)
        .value("MIN", MeasFunction::MIN)
        .value("PP", MeasFunction::PP)
        .value("AVG", MeasFunction::AVG)
        .value("RMS", MeasFunction::RMS)
        .value("N", MeasFunction::N)
        .value("INTEG", MeasFunction::INTEG)
        .value("MIN_AT", MeasFunction::MIN_AT)
        .value("MAX_AT", MeasFunction::MAX_AT)
        .value("FIRST", MeasFunction::FIRST)
        .value("LAST", MeasFunction::LAST)
        .value("DUTY", MeasFunction::DUTY)
        .value("SLEWRATE", MeasFunction::SLEWRATE)
        .value("SLEWRATE_FALL", MeasFunction::SLEWRATE_FALL)
        .value("SLEWRATE_RISE", MeasFunction::SLEWRATE_RISE)
        .value("FREQ", MeasFunction::FREQ)
        .value("PERIOD", MeasFunction::PERIOD)
        .value("TRIG_TARG", MeasFunction::TRIG_TARG)
        .value("Unknown", MeasFunction::Unknown);

    // -----------------------------------------------------------------------
    // MeasTrigger
    // -----------------------------------------------------------------------
    nb::class_<MeasTrigger>(m, "MeasTrigger")
        .def(nb::init<>())
        .def_rw("signal", &MeasTrigger::signal)
        .def_rw("lhs_expr", &MeasTrigger::lhsExpr)
        .def_rw("rhs_expr", &MeasTrigger::rhsExpr)
        .def_rw("value", &MeasTrigger::value)
        .def_rw("index", &MeasTrigger::index)
        .def_rw("rising", &MeasTrigger::rising)
        .def_rw("use_rise_fall", &MeasTrigger::useRiseFall)
        .def_rw("use_cross", &MeasTrigger::useCross)
        .def_rw("use_last", &MeasTrigger::useLast)
        .def_rw("td", &MeasTrigger::td)
        .def_rw("cross", &MeasTrigger::cross);

    // -----------------------------------------------------------------------
    // MeasStatement
    // -----------------------------------------------------------------------
    nb::class_<MeasStatement>(m, "MeasStatement")
        .def(nb::init<>())
        .def_rw("analysis_type", &MeasStatement::analysisType)
        .def_rw("name", &MeasStatement::name)
        .def_rw("function", &MeasStatement::function)
        .def_rw("signal", &MeasStatement::signal)
        .def_rw("expr", &MeasStatement::expr)
        .def_rw("has_at", &MeasStatement::hasAt)
        .def_rw("at", &MeasStatement::at)
        .def_rw("has_when", &MeasStatement::hasWhen)
        .def_rw("when", &MeasStatement::when)
        .def_rw("trig", &MeasStatement::trig)
        .def_rw("targ", &MeasStatement::targ)
        .def_rw("has_trig_targ", &MeasStatement::hasTrigTarg)
        .def_rw("has_from", &MeasStatement::hasFrom)
        .def_rw("has_to", &MeasStatement::hasTo)
        .def_rw("from", &MeasStatement::from)
        .def_rw("to", &MeasStatement::to)
        .def_rw("line_number", &MeasStatement::lineNumber)
        .def_rw("source_name", &MeasStatement::sourceName)
        .def("__repr__", [](const MeasStatement& s) {
            return "<MeasStatement '" + s.name + "' func=" + std::to_string(static_cast<int>(s.function)) + ">";
        });

    // -----------------------------------------------------------------------
    // MeasResult
    // -----------------------------------------------------------------------
    nb::class_<MeasResult>(m, "MeasResult")
        .def(nb::init<>())
        .def_rw("name", &MeasResult::name)
        .def_rw("value", &MeasResult::value)
        .def_rw("valid", &MeasResult::valid)
        .def_rw("quantity_label", &MeasResult::quantityLabel)
        .def_rw("display_unit", &MeasResult::displayUnit)
        .def_rw("error", &MeasResult::error)
        .def("__repr__", [](const MeasResult& r) {
            std::string tag = r.valid ? std::to_string(r.value) : "INVALID";
            return "<MeasResult '" + r.name + "' " + tag +
                   (r.valid ? "" : " error='" + r.error + "'") + ">";
        });

    // -----------------------------------------------------------------------
    // SimMeasEvaluator
    // -----------------------------------------------------------------------
    m.def("meas_parse",
          [](const std::string& line, int line_number, const std::string& source_name) -> std::tuple<MeasStatement, bool> {
              MeasStatement stmt;
              bool ok = SimMeasEvaluator::parse(line, line_number, source_name, stmt);
              return {stmt, ok};
          },
          nb::arg("line"), nb::arg("line_number") = 0, nb::arg("source_name") = "",
          R"(Parse a .meas statement line.

Returns (MeasStatement, ok: bool).
)");

    m.def("meas_evaluate",
          [](const std::vector<MeasStatement>& statements,
             const SimResults& results,
             const std::string& analysis_type) -> std::vector<MeasResult> {
              return SimMeasEvaluator::evaluate(statements, results, analysis_type);
          },
          nb::arg("statements"), nb::arg("results"), nb::arg("analysis_type"),
          R"(Evaluate .meas statements against simulation results.

Only evaluates statements matching the given analysis type (e.g. 'tran', 'ac').
Returns a list of MeasResult.
)");

    // -----------------------------------------------------------------------
    // SimParseDiagnosticSeverity enum
    // -----------------------------------------------------------------------
    nb::enum_<SimParseDiagnosticSeverity>(m, "SimParseDiagnosticSeverity")
        .value("Info", SimParseDiagnosticSeverity::Info)
        .value("Warning", SimParseDiagnosticSeverity::Warning)
        .value("Error", SimParseDiagnosticSeverity::Error);

    // -----------------------------------------------------------------------
    // SimParseDiagnostic
    // -----------------------------------------------------------------------
    nb::class_<SimParseDiagnostic>(m, "SimParseDiagnostic")
        .def(nb::init<>())
        .def_rw("severity", &SimParseDiagnostic::severity)
        .def_rw("line", &SimParseDiagnostic::line)
        .def_rw("source", &SimParseDiagnostic::source)
        .def_rw("message", &SimParseDiagnostic::message)
        .def_rw("text", &SimParseDiagnostic::text)
        .def("__repr__", [](const SimParseDiagnostic& d) {
            return "<Diagnostic L" + std::to_string(d.line) + " " + d.message + ">";
        });

    // -----------------------------------------------------------------------
    // SimModelParseOptions
    // -----------------------------------------------------------------------
    nb::class_<SimModelParseOptions>(m, "SimModelParseOptions")
        .def(nb::init<>())
        .def_rw("source_name", &SimModelParseOptions::sourceName)
        .def_rw("active_lib_section", &SimModelParseOptions::activeLibSection)
        .def_rw("strict", &SimModelParseOptions::strict);

    // -----------------------------------------------------------------------
    // SimModelParser
    // -----------------------------------------------------------------------
    nb::class_<SimModelParser>(m, "SimModelParser")
        .def_static("parse_model_line",
            [](const std::string& line,
               int line_number,
               const std::string& source_name) -> std::tuple<bool, std::map<std::string, SimModel>, std::vector<SimParseDiagnostic>> {
                SimNetlist tmp;
                std::map<std::string, SimModel> models;
                std::vector<SimParseDiagnostic> diags;
                bool ok = SimModelParser::parseModelLine(tmp, models, line, line_number, source_name, &diags);
                return {ok, models, diags};
            },
            nb::arg("line"),
            nb::arg("line_number") = 0, nb::arg("source_name") = "",
            "Parse a single .model line. Returns (ok, models_dict, diagnostics).")
        .def_static("parse_library",
            [](SimNetlist& netlist,
               const std::string& content,
               const SimModelParseOptions& options) -> std::tuple<bool, std::vector<SimParseDiagnostic>> {
                std::vector<SimParseDiagnostic> diags;
                bool ok = SimModelParser::parseLibrary(netlist, content, options, &diags);
                return {ok, diags};
            },
            nb::arg("netlist"), nb::arg("content"), nb::arg("options") = SimModelParseOptions(),
            R"(Parse a SPICE library string containing .model, .subckt, and other definitions.

Returns (ok: bool, diagnostics: list[SimParseDiagnostic]).
)");

    // -----------------------------------------------------------------------
    // Simulation Runner — shells out to viora netlist-run + parses .raw
    // -----------------------------------------------------------------------
    m.def("run_simulation",
          [](const std::string& netlist_text,
             const std::string& analysis,
             const std::string& stop_time,
             const std::string& step_time,
             const std::string& viora_path,
             int timeout_seconds) -> nb::dict {
              nb::dict result;

              // Write netlist to temp file
              std::error_code ec;
              fs::path tmp_dir = fs::temp_directory_path(ec);
              if (ec) { tmp_dir = "."; }
              
              fs::path tmpfile;
#ifdef _WIN32
              static std::atomic<int> counter{0};
              bool created_tmp = false;
              for (int attempt = 0; attempt < 16 && !created_tmp; ++attempt) {
                  std::string filename = "vspice_" + std::to_string(GetCurrentProcessId()) + "_" +
                                         std::to_string(std::time(nullptr)) + "_" + std::to_string(counter++) + ".cir";
                  fs::path candidate = tmp_dir / filename;
                  HANDLE h = CreateFileA(candidate.string().c_str(), GENERIC_WRITE, 0, nullptr,
                                         CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
                  if (h != INVALID_HANDLE_VALUE) {
                      DWORD written = 0;
                      BOOL wok = WriteFile(h, netlist_text.data(), static_cast<DWORD>(netlist_text.size()), &written, nullptr);
                      CloseHandle(h);
                      if (!wok || written != netlist_text.size()) {
                          fs::remove(candidate, ec);
                          result["ok"] = false;
                          result["error"] = "Failed to write temp file: " + candidate.string();
                          return result;
                      }
                      tmpfile = candidate;
                      created_tmp = true;
                  }
              }
              if (!created_tmp) {
                  result["ok"] = false;
                  result["error"] = "Failed to create unique temp file";
                  return result;
              }
#else
              std::string tmpl_str = (tmp_dir / "vspice_XXXXXX.cir").string();
              int tfd = ::mkstemps(tmpl_str.data(), 4);
              if (tfd < 0) {
                  result["ok"] = false;
                  result["error"] = "Failed to create temp file: " + tmpl_str;
                  return result;
              }
              size_t total_written = 0;
              while (total_written < netlist_text.size()) {
                  ssize_t w = ::write(tfd, netlist_text.data() + total_written, netlist_text.size() - total_written);
                  if (w < 0) {
                      if (errno == EINTR) continue;
                      break;
                  }
                  total_written += static_cast<size_t>(w);
              }
              ::close(tfd);
              tmpfile = tmpl_str;
              if (total_written != netlist_text.size()) {
                  fs::remove(tmpfile, ec);
                  result["ok"] = false;
                  result["error"] = "Failed to write temp file: " + tmpfile.string();
                  return result;
              }
#endif

              // Derive raw file path
              fs::path raw_path = tmpfile;
              raw_path.replace_extension(".raw");

              // Find viora
              std::string cmd = viora_path;
              if (cmd.empty()) {
#ifdef _WIN32
                  std::array<std::string, 2> names = {"viospice.exe", "viora.exe"};
#else
                  std::array<std::string, 2> names = {"viospice", "viora"};
#endif
                  
                  // Try current dir and common build subdirs first
                  const char* search_roots[] = { ".", "build", "build-debug", "build-asan", "bin", nullptr };
                  for (int i = 0; search_roots[i]; ++i) {
                      for (const auto& name : names) {
                          fs::path p = fs::path(search_roots[i]) / name;
                          if (fs::exists(p)) { cmd = p.string(); break; }
                      }
                      if (!cmd.empty()) break;
                  }

                  if (cmd.empty()) {
                      // Try to find in PATH
                      const char* path_env = std::getenv("PATH");
                      if (path_env) {
                          std::string path_str(path_env);
#ifdef _WIN32
                          char delim = ';';
#else
                          char delim = ':';
#endif
                          std::stringstream ss(path_str);
                          std::string item;
                          while (std::getline(ss, item, delim)) {
                              for (const auto& name : names) {
                                  fs::path p = fs::path(item) / name;
                                  if (fs::exists(p)) { cmd = p.string(); break; }
                              }
                              if (!cmd.empty()) break;
                          }
                      }
                  }
              }

              if (cmd.empty()) {
                  fs::remove(tmpfile, ec);
                  result["ok"] = false;
                  result["error"] = "viora not found. Install it or pass viora_path.";
                  return result;
              }

              // Validate arguments (defense-in-depth)
              auto isValidSpiceNum = [](const std::string& s) -> bool {
                  if (s.empty()) return false;
                  for (char c : s) {
                      if (!std::isalnum(c) && c != '.' && c != '-' && c != '+')
                          return false;
                  }
                  return true;
              };

              if (!isValidSpiceNum(stop_time) || !isValidSpiceNum(step_time)) {
                  fs::remove(tmpfile, ec);
                  result["ok"] = false;
                  result["error"] = "Invalid time parameter";
                  return result;
              }

              // Validate analysis type against whitelist
              if (analysis != "tran" && analysis != "op" && analysis != "ac") {
                  fs::remove(tmpfile, ec);
                  result["ok"] = false;
                  result["error"] = "Invalid analysis type (must be tran, op, or ac)";
                  return result;
              }

              // Build argument list for direct execution (no shell)
              std::vector<std::string> args;
              args.push_back(cmd);
              args.push_back("netlist-run");
              args.push_back(tmpfile.string());
              if (analysis == "tran") {
                  args.push_back("--tran");
                  args.push_back("--stop");
                  args.push_back(stop_time);
                  args.push_back("--step");
                  args.push_back(step_time);
              } else if (analysis == "op") {
                  args.push_back("--op");
              } else if (analysis == "ac") {
                  args.push_back("--ac");
              }

              // Execute without shell to prevent injection, enforcing timeout_seconds
              std::string output;
              int rc = -1;
              bool timed_out = false;
              const int effective_timeout = timeout_seconds > 0 ? timeout_seconds : 30;
#ifdef _WIN32
              // Windows: use CreateProcessA directly (no cmd.exe shell) with quoted args
              auto quoteWinArg = [](const std::string& arg) -> std::string {
                  std::string q = "\"";
                  size_t backslashes = 0;
                  for (char c : arg) {
                      if (c == '\\') {
                          ++backslashes;
                      } else if (c == '"') {
                          q.append(backslashes * 2 + 1, '\\');
                          q.push_back('"');
                          backslashes = 0;
                      } else {
                          q.append(backslashes, '\\');
                          backslashes = 0;
                          q.push_back(c);
                      }
                  }
                  q.append(backslashes * 2, '\\');
                  q.push_back('"');
                  return q;
              };
              std::string run_cmd;
              for (size_t i = 0; i < args.size(); ++i) {
                  if (i > 0) run_cmd += ' ';
                  run_cmd += quoteWinArg(args[i]);
              }
              SECURITY_ATTRIBUTES sa{};
              sa.nLength = sizeof(sa);
              sa.bInheritHandle = TRUE;
              HANDLE hReadPipe = nullptr, hWritePipe = nullptr;
              if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0)) {
                  fs::remove(tmpfile, ec);
                  result["ok"] = false;
                  result["error"] = "Failed to create pipe";
                  return result;
              }
              SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);
              STARTUPINFOA si{};
              si.cb = sizeof(si);
              si.dwFlags = STARTF_USESTDHANDLES;
              si.hStdOutput = hWritePipe;
              si.hStdError = hWritePipe;
              PROCESS_INFORMATION pi{};
              std::vector<char> cmdBuf(run_cmd.begin(), run_cmd.end());
              cmdBuf.push_back('\0');
              BOOL ok = CreateProcessA(cmd.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
              CloseHandle(hWritePipe);
              if (!ok) {
                  CloseHandle(hReadPipe);
                  fs::remove(tmpfile, ec);
                  result["ok"] = false;
                  result["error"] = "Failed to start viora process";
                  return result;
              }
              constexpr size_t kMaxSimOutputBytes = 4 * 1024 * 1024;
              bool output_truncated = false;
              auto append_output = [&](const char* data, size_t n) {
                  if (output.size() < kMaxSimOutputBytes) {
                      const size_t avail = kMaxSimOutputBytes - output.size();
                      output.append(data, std::min(n, avail));
                      if (n > avail) output_truncated = true;
                  } else {
                      output_truncated = true;
                  }
              };
              auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(effective_timeout);
              char buf[4096];
              {
                  nb::gil_scoped_release gil_release;
                  while (true) {
                      DWORD avail = 0;
                      if (PeekNamedPipe(hReadPipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                          DWORD bytesRead = 0;
                          if (ReadFile(hReadPipe, buf, sizeof(buf) - 1, &bytesRead, nullptr) && bytesRead > 0) {
                              append_output(buf, bytesRead);
                          }
                      } else {
                          DWORD waitRes = WaitForSingleObject(pi.hProcess, 50);
                          if (waitRes == WAIT_OBJECT_0) {
                              while (PeekNamedPipe(hReadPipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                                  DWORD bytesRead = 0;
                                  if (ReadFile(hReadPipe, buf, sizeof(buf) - 1, &bytesRead, nullptr) && bytesRead > 0) {
                                      append_output(buf, bytesRead);
                                  } else break;
                              }
                              break;
                          }
                          if (std::chrono::steady_clock::now() >= deadline) {
                              timed_out = true;
                              TerminateProcess(pi.hProcess, 1);
                              WaitForSingleObject(pi.hProcess, 2000);
                              break;
                          }
                      }
                  }
                  DWORD exitCode = 1;
                  if (GetExitCodeProcess(pi.hProcess, &exitCode)) rc = static_cast<int>(exitCode);
                  CloseHandle(hReadPipe);
                  CloseHandle(pi.hProcess);
                  CloseHandle(pi.hThread);
              }
              if (output_truncated) output += "\n...[output truncated]";
#else
              // POSIX: use pipe+fork+execvp — no shell involved, with poll() timeout
              int pipefd[2];
              if (::pipe(pipefd) != 0) {
                  fs::remove(tmpfile, ec);
                  result["ok"] = false;
                  result["error"] = "Failed to create pipe";
                  return result;
              }

              pid_t pid = fork();
              if (pid < 0) {
                  ::close(pipefd[0]);
                  ::close(pipefd[1]);
                  fs::remove(tmpfile, ec);
                  result["ok"] = false;
                  result["error"] = "Failed to fork process";
                  return result;
              }

              if (pid == 0) {
                  // Child: redirect stdout+stderr to pipe, exec directly
                  ::close(pipefd[0]);
                  dup2(pipefd[1], STDOUT_FILENO);
                  dup2(pipefd[1], STDERR_FILENO);
                  ::close(pipefd[1]);

                  std::vector<char*> c_args;
                  for (auto& a : args) c_args.push_back(a.data());
                  c_args.push_back(nullptr);
                  execvp(c_args[0], c_args.data());
                  _exit(127); // exec failed
              }

              // Parent: read output from pipe with deadline (GIL released)
              ::close(pipefd[1]);
              int flags = ::fcntl(pipefd[0], F_GETFL, 0);
              if (flags >= 0) ::fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

              constexpr size_t kMaxSimOutputBytes = 4 * 1024 * 1024;
              bool output_truncated = false;
              auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(effective_timeout);
              char buf[4096];
              {
                  nb::gil_scoped_release gil_release;
                  while (true) {
                      auto now = std::chrono::steady_clock::now();
                      if (now >= deadline) {
                          timed_out = true;
                          ::kill(pid, SIGKILL);
                          break;
                      }
                      auto remaining_ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                      struct pollfd pfd{};
                      pfd.fd = pipefd[0];
                      pfd.events = POLLIN;
                      int pr = ::poll(&pfd, 1, static_cast<int>(std::min<long long>(remaining_ms, 250)));
                      if (pr > 0) {
                          ssize_t n = ::read(pipefd[0], buf, sizeof(buf) - 1);
                          if (n > 0) {
                              const size_t got = static_cast<size_t>(n);
                              if (output.size() < kMaxSimOutputBytes) {
                                  const size_t avail = kMaxSimOutputBytes - output.size();
                                  output.append(buf, std::min(got, avail));
                                  if (got > avail) output_truncated = true;
                              } else {
                                  output_truncated = true;
                              }
                          } else if (n == 0) {
                              break; // EOF
                          }
                      } else if (pr < 0 && errno != EINTR) {
                          break;
                      }
                  }
                  ::close(pipefd[0]);

                  int status = 0;
                  waitpid(pid, &status, 0);
                  rc = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
              }
              if (output_truncated) output += "\n...[output truncated]";
#endif
              if (timed_out) {
                  fs::remove(tmpfile, ec);
                  fs::remove(raw_path, ec);
                  result["ok"] = false;
                  result["error"] = "Simulation timed out after " + std::to_string(effective_timeout) + " seconds";
                  result["output"] = output;
                  return result;
              }

              // Parse results
              if (fs::exists(raw_path)) {
                  RawData raw;
                  std::string raw_err;
                  if (RawDataParser::loadRawAscii(raw_path.string(), &raw, &raw_err)) {
                      SimResults res = raw.toSimResults();
                      result["ok"] = true;
                      result["waveforms"] = nb::cast(res.waveforms);
                      result["nodes"] = nb::cast(res.nodeVoltages);
                      result["branches"] = nb::cast(res.branchCurrents);
                  } else {
                      result["ok"] = false;
                      result["error"] = "Failed to parse .raw results: " + raw_err;
                      result["output"] = output;
                  }
              } else {
                  result["ok"] = false;
                  result["error"] = "Simulation did not produce a .raw file (exit code " + std::to_string(rc) + ")";
                  result["output"] = output;
              }

              // Cleanup
              fs::remove(tmpfile, ec);
              fs::remove(raw_path, ec);

              return result;
          },
          nb::arg("netlist_text"),
          nb::arg("analysis") = "tran",
          nb::arg("stop_time") = "100u",
          nb::arg("step_time") = "1u",
          nb::arg("viora_path") = "",
          nb::arg("timeout_seconds") = 30,
          R"(Run a simulation using the viora command-line tool.

This shells out to the 'viora' binary, runs the simulation, and parses the resulting .raw file.
)");

    // -----------------------------------------------------------------------
    // Callback Bridge — C++ can invoke Python functions
    // -----------------------------------------------------------------------

    // Global callback registry (cleared via atexit before Py_Finalize completes)
    static std::map<std::string, nb::callable> g_callbacks;
    static std::mutex g_cb_mutex;
    nb::module_::import_("atexit").attr("register")(nb::cpp_function([]() {
        std::map<std::string, nb::callable> local;
        {
            std::lock_guard<std::mutex> lock(g_cb_mutex);
            local.swap(g_callbacks);
        }
        // Destroy Python callables after releasing g_cb_mutex while GIL is alive.
        local.clear();
    }));

    m.def("register_callback",
          [](const std::string& name, nb::callable callback) {
              nb::callable displaced;
              {
                  std::lock_guard<std::mutex> lock(g_cb_mutex);
                  auto it = g_callbacks.find(name);
                  if (it != g_callbacks.end()) {
                      displaced = std::move(it->second);
                      it->second = std::move(callback);
                  } else {
                      g_callbacks.emplace(name, std::move(callback));
                  }
              }
              // displaced destroyed here outside g_cb_mutex
          },
          nb::arg("name"), nb::arg("callback"),
          R"(Register a Python callable by name.

The callback can later be invoked by C++ code (e.g., when a menu item
is clicked or a simulation finishes).

Example:
    vspice.register_callback("on_sim_done", lambda: print("Done!"))
)");

    m.def("unregister_callback",
          [](const std::string& name) {
              nb::callable displaced;
              {
                  std::lock_guard<std::mutex> lock(g_cb_mutex);
                  auto it = g_callbacks.find(name);
                  if (it != g_callbacks.end()) {
                      displaced = std::move(it->second);
                      g_callbacks.erase(it);
                  }
              }
              // displaced destroyed here outside g_cb_mutex
          },
          nb::arg("name"),
          "Remove a previously registered callback.");

    m.def("invoke_callback",
          [](const std::string& name, nb::tuple args, nb::dict kwargs) -> nb::object {
              nb::callable cb;
              {
                  std::lock_guard<std::mutex> lock(g_cb_mutex);
                  auto it = g_callbacks.find(name);
                  if (it == g_callbacks.end()) {
                      throw std::runtime_error("Callback not found: " + name);
                  }
                  cb = it->second;
              }
              return cb(*args, **kwargs);
          },
          nb::arg("name"), nb::arg("args") = nb::make_tuple(), nb::arg("kwargs") = nb::dict(),
          R"(Invoke a registered Python callback by name.

This is primarily used internally by C++ code (e.g., when a menu item
triggers). But you can also call it manually.
)");

    m.def("list_callbacks",
          []() -> std::vector<std::string> {
              std::lock_guard<std::mutex> lock(g_cb_mutex);
              std::vector<std::string> names;
              for (const auto& [k, v] : g_callbacks) names.push_back(k);
              return names;
          },
          "Return a list of registered callback names.");

    // -----------------------------------------------------------------------
    // CallbackHandle — a lightweight wrapper that C++ code can store
    // -----------------------------------------------------------------------
    struct CallbackHandle {
        std::string name;
        bool exists() const {
            std::lock_guard<std::mutex> lock(g_cb_mutex);
            return g_callbacks.find(name) != g_callbacks.end();
        }
        nb::object operator()(nb::tuple args, nb::dict kwargs) const {
            nb::callable cb;
            {
                std::lock_guard<std::mutex> lock(g_cb_mutex);
                auto it = g_callbacks.find(name);
                if (it == g_callbacks.end()) {
                    throw std::runtime_error("Callback not found: " + name);
                }
                cb = it->second;
            }
            return cb(*args, **kwargs);
        }
    };

    nb::class_<CallbackHandle>(m, "CallbackHandle")
        .def_rw("name", &CallbackHandle::name)
        .def("exists", &CallbackHandle::exists,
             "Check if the callback still exists.")
        .def("invoke",
             [](CallbackHandle& self, nb::tuple args, nb::dict kwargs) {
                 return self(args, kwargs);
             },
             nb::arg("args") = nb::make_tuple(), nb::arg("kwargs") = nb::dict(),
             "Invoke the callback with given arguments.")
        .def("__call__",
             [](CallbackHandle& self, nb::tuple args, nb::dict kwargs) {
                 return self(args, kwargs);
             },
             nb::arg("args") = nb::make_tuple(), nb::arg("kwargs") = nb::dict(),
             "Allow calling the handle directly: handle(arg1, arg2)")
        .def("__repr__",
             [](const CallbackHandle& h) {
                 return "<CallbackHandle '" + h.name + "'>";
             });

    m.def("get_callback_handle",
          [](const std::string& name) -> std::optional<CallbackHandle> {
              std::lock_guard<std::mutex> lock(g_cb_mutex);
              if (g_callbacks.find(name) == g_callbacks.end()) {
                  return std::nullopt;
              }
              return CallbackHandle{name};
          },
          nb::arg("name"),
          "Get a CallbackHandle for a registered callback (or None if not found).");
}
