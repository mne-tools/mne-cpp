//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_eog_regression_io_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_eog_regression and write_eog_regression against MNE-Python 1.13.2.
 *
 * The expected values were generated with MNE-Python 1.13.2 (data/make_eog_regression_oracle.py): an
 * EOGRegression fitted and saved by MNE-Python on 4 s of the MNE sample data, the data and MNE-Python's apply()
 * of the model to them (eog_data.h5), and what read_eog_regression reads (eog_oracle.json). The models MNE-CPP
 * writes were read back by MNE-Python and applied to the same data (make_eog_regression_oracle.py --verify,
 * mnecpp_written_oracle.json and mnecpp_written_applied.h5).
 *
 * MNE-Python bug documented here (not implemented): read_eog_regression of MNE-Python 1.13.2 leaves info_ a
 * dict, so apply() of a model read from a file fails; MNE-CPP restores the info and applies the model.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/h5io_variants.h"
#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/info.h>
#include <mne/core/projection.h>
#include <mne/dsp/artifacts/eog_regression.h>
#include <mne/dsp/artifacts/eog_regression_io.h>
#include <mne/io/hdf5/h5io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <functional>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

const std::filesystem::path kData = EOG_TEST_DATA_DIR;

/** Applied data agree with MNE-Python's to this fraction of each channel's largest value (BLAS and Eigen sum differently). */
constexpr double kTolerance = 1e-12;

JSONDocument load(const char* name)
{
    return JSONDocument::from_json(read_text_file(kData / name).value_or(std::string()));
}

std::vector<std::string> strings_of(const JSONValue& array)
{
    std::vector<std::string> out;
    for (const JSONValue& v : array.to_array()) {
        out.emplace_back(v.to_string());
    }
    return out;
}

/** What MNE-Python read (an oracle entry) against a regression MNE-CPP holds; empty if they agree. */
std::string check(const EOGRegression& reg, const JSONObject& o)
{
    const JSONArray& coef = o["coef_"].to_object()["data"].to_array();
    if (reg.coefficients().size() != std::ssize(coef)) {
        return "coef_ differs in shape";
    }
    for (Eigen::Index r = 0; r < reg.coefficients().rows(); ++r) {
        for (Eigen::Index c = 0; c < reg.coefficients().cols(); ++c) {
            if (reg.coefficients()(r, c) != coef[static_cast<std::size_t>(r * reg.coefficients().cols() + c)].to_double()) {
                return "coef_ differs";
            }
        }
    }
    if (reg.targetNames() != strings_of(o["targets"]) || reg.eogNames() != strings_of(o["artifacts"])) {
        return "the data or artifact channels differ";
    }
    if (reg.info() == nullptr || reg.info()->ch_names != strings_of(o["ch_names"]) || reg.info()->sfreq != static_cast<float>(o["sfreq"].to_double())) {
        return "info_ differs";
    }
    std::vector<std::string> projs;
    for (const Projection& p : reg.info()->projs) {
        projs.push_back(p.desc);
    }
    return projs == strings_of(o["projs"]) ? std::string() : "the projectors of info_ differ";
}

/** The largest difference per channel relative to the channel's largest value. */
double relative_error(const Eigen::MatrixXd& got, const Eigen::MatrixXd& expected)
{
    if (got.rows() != expected.rows() || got.cols() != expected.cols()) {
        return INFINITY;
    }
    double error = 0.0;
    for (Eigen::Index r = 0; r < got.rows(); ++r) {
        const double scale = std::max(expected.row(r).cwiseAbs().maxCoeff(), 1e-300);
        error = std::max(error, (got.row(r) - expected.row(r)).cwiseAbs().maxCoeff() / scale);
    }
    return error;
}

struct Data
{
    Eigen::MatrixXd data;
    Eigen::MatrixXd applied;
};

Data load_data()
{
    const H5ioValue file = read_h5io(kData / "eog_data.h5", "h5io").value();
    return {file.find("data")->toMatrix().value(), file.find("applied")->toMatrix().value()};
}

Eigen::MatrixXd applied(const EOGRegression& reg, Eigen::MatrixXd data)
{
    reg.apply(data, *reg.info());
    return data;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestDspEogRegressionIOPython
 *
 * @brief Tests MNE-CPP's EOG regression files against MNE-Python.
 */
class TestDspEogRegressionIOPython
{
public:
    void readsMNEPythonModel();
    void writesModelsMNEPythonReads();
    void refusesOtherFiles();
};

//=============================================================================================================

void TestDspEogRegressionIOPython::readsMNEPythonModel()
{
    try {
        const JSONDocument oracle = load("eog_oracle.json");
        const EOGRegression reg = read_eog_regression(kData / "eog_regression.h5").value();
        const std::string diff = check(reg, oracle.object()["model"].to_object());
        MNE_VERIFY2(diff.empty(), diff.c_str());
        // MNE-Python 1.13.2 cannot apply a model it read (info_ stays a dict); MNE-CPP applies it as MNE-Python's
        // fitted model does
        MNE_VERIFY(oracle.object()["mne_python_read_model_apply"].to_string().find("got <class 'dict'>") != std::string::npos);
        const Data d = load_data();
        const double error = relative_error(applied(reg, d.data), d.applied);
        MNE_VERIFY2(error <= kTolerance, std::format("apply() differs by {:.3g}", error).c_str());

        // MNE-CPP's fit on the same data gives MNE-Python's coefficients
        EOGRegression fitted;
        fitted.fit(d.data, *reg.info());
        MNE_COMPARE(fitted.targetNames(), reg.targetNames());
        const double coefError = (fitted.coefficients() - reg.coefficients()).cwiseAbs().maxCoeff() / reg.coefficients().cwiseAbs().maxCoeff();
        MNE_VERIFY2(coefError <= 1e-10, std::format("the fitted coefficients differ by {:.3g}", coefError).c_str());
        std::printf("MNE-Python's EOG regression: coef_ identical, apply() within %.3g, MNE-CPP's fit within %.3g\n", error, coefError);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestDspEogRegressionIOPython::writesModelsMNEPythonReads()
{
    try {
        const TemporaryDirectory dir("test_dsp_eog_regression_io_python");
        const char* fixtures = std::getenv("MNE_CPP_EOG_FIXTURE_DIR");
        const std::filesystem::path out = fixtures != nullptr ? std::filesystem::path(fixtures) : dir.path();
        const Data d = load_data();
        const EOGRegression roundTrip = read_eog_regression(kData / "eog_regression.h5").value();
        EOGRegression fitted;
        fitted.fit(d.data, *roundTrip.info());
        const std::vector<std::pair<std::string, const EOGRegression*>> models = {{"mnecpp_eog_regression_fitted.h5", &fitted}, {"mnecpp_eog_regression_roundtrip.h5", &roundTrip}};
        for (const auto& [name, model] : models) {
            MNE_VERIFY2(write_eog_regression(out / name, *model).has_value(), name.c_str());
        }
        // MNE-CPP still writes the committed files; MNE-Python read from them what MNE-CPP holds and applies them
        // as MNE-CPP does
        const JSONDocument read = load("mnecpp_written_oracle.json");
        const H5ioValue applies = read_h5io(kData / "mnecpp_written_applied.h5", "h5io").value();
        for (const auto& [name, model] : models) {
            // The fit is computed here and may differ in the last bits between machines: the committed file is the
            // one MNE-Python read, and the model fitted here agrees with it by value; a round trip is bit for bit
            const bool computed = model == &fitted;
            const EOGRegression committed = read_eog_regression(kData / name).value();
            if (computed) {
                const double coefError = relative_error(model->coefficients(), committed.coefficients());
                MNE_VERIFY2(coefError <= kTolerance, std::format("{}: differs from the committed model by {:.3g}", name, coefError).c_str());
            } else {
                MNE_VERIFY2(read_file_bytes(out / name).value() == read_file_bytes(kData / name).value(), (name + ": the bytes changed; rerun make_eog_regression_oracle.py --verify").c_str());
            }
            std::string diff = check(committed, read.object()["models"].to_object()[name].to_object());
            MNE_VERIFY2(diff.empty(), (name + ": " + diff).c_str());
            const std::string stem = name.substr(0, name.size() - 3);
            const double error = relative_error(applied(*model, d.data), applies.find(stem)->toMatrix().value());
            MNE_VERIFY2(error <= kTolerance, std::format("{}: MNE-Python's apply() differs by {:.3g}", name, error).c_str());
            // MNE-CPP reads back what it wrote here
            const EOGRegression back = read_eog_regression(out / name).value();
            MNE_VERIFY2(back.coefficients() == model->coefficients() && back.targetNames() == model->targetNames() && back.eogNames() == model->eogNames(), (name + " read back differs").c_str());
        }
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestDspEogRegressionIOPython::refusesOtherFiles()
{
    try {
        const auto data = read_eog_regression(kData / "eog_data.h5");
        MNE_VERIFY(!data && data.error().code == ErrorCode::Format);
        const auto missing = read_eog_regression(kData / "absent.h5");
        MNE_VERIFY(!missing && missing.error().code == ErrorCode::Io);
        const TemporaryDirectory dir("test_dsp_eog_regression_io_python");
        const auto unfitted = write_eog_regression(dir.file_path("unfitted.h5"), EOGRegression());
        MNE_VERIFY(!unfitted && unfitted.error().code == ErrorCode::InvalidArgument);
        // Picks as channel indices or names, as _picks_to_idx takes them, that do not select coef_'s channels
        int count = 0;
        const auto changed = [&](const std::function<void(H5ioValue&)>& change) {
            const auto read = read_eog_regression(mne::test::h5io_variant(kData / "eog_regression.h5", "h5io", dir.file_path(std::format("variant{}.h5", count++)), change));
            return read ? ErrorCode::NotFound : read.error().code;
        };
        H5ioValue excluded = H5ioValue::list();
        excluded.append(H5ioValue::string("EEG 001"));
        MNE_COMPARE(changed([&](H5ioValue& state) {
                        state.insert("picks", H5ioValue::array(HDF5Value::fromIntegers({0, 1}, {2})));
                        state.insert("exclude", excluded);
                    }),
                    ErrorCode::Format);
        MNE_COMPARE(changed([](H5ioValue& state) { state.insert("picks", H5ioValue::array(HDF5Value::fromIntegers({100000}, {1}))); }), ErrorCode::Format);
        MNE_COMPARE(changed([](H5ioValue& state) { state.insert("picks", H5ioValue::array(HDF5Value::fromStrings({"no such channel"}, {1}))); }), ErrorCode::Format);
        MNE_COMPARE(changed([](H5ioValue& state) { state = mne::test::h5io_without(state, "coef_"); }), ErrorCode::Format);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

MNE_TEST_MAIN(TestDspEogRegressionIOPython, MNE_TEST(readsMNEPythonModel), MNE_TEST(writesModelsMNEPythonReads), MNE_TEST(refusesOtherFiles))
