//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tfr_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of read_tfrs(), read_spectrum(), read_csd() and their writers, after MNE-Python 1.13
 *           (mne/time_frequency/tfr.py, spectrum.py and csd.py: __getstate__, __setstate__, read_*).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "tfr_io.h"

#include <mne/base/string_utils.h>
#include <mne/core/info.h>
#include <mne/core/projection.h>
#include <mne/io/hdf5/h5io.h>
#include <mne/io/hdf5/h5io_info.h>
#include <mne/io/hdf5/hdf5_value.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::string_view kTitle = "mnepython";

std::unexpected<Error> damaged(const std::filesystem::path& path, std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("{}: {}", utf8_from_path(path.filename()), what)));
}

std::unexpected<Error> invalid(std::string what)
{
    return std::unexpected(Error(ErrorCode::InvalidArgument, std::move(what)));
}

const H5ioValue* member(const H5ioValue& dict, std::string_view key)
{
    const H5ioValue* value = dict.find(key);
    return value == nullptr || value->isNone() ? nullptr : value;
}

std::string text_of(const H5ioValue& dict, std::string_view key, std::string fallback = {})
{
    const H5ioValue* value = member(dict, key);
    return value != nullptr && value->kind() == H5ioKind::String ? value->text() : fallback;
}

Eigen::RowVectorXd row_of(const H5ioValue& dict, std::string_view key)
{
    const H5ioValue* value = member(dict, key);
    if (value == nullptr || value->kind() != H5ioKind::Array) {
        return {};
    }
    const std::vector<double> values = value->array().toDoubles().value_or(std::vector<double>());
    return Eigen::Map<const Eigen::RowVectorXd>(values.data(), static_cast<Eigen::Index>(values.size()));
}

H5ioValue row_value(const Eigen::RowVectorXd& row)
{
    return H5ioValue::vector(row.transpose());
}

/** The real values and shape of the data array, or an error for complex values. */
Expected<std::pair<std::vector<double>, std::vector<std::uint64_t>>> data_of(const H5ioValue& state, const std::filesystem::path& path, std::string_view what)
{
    const H5ioValue* data = member(state, "data");
    if (data == nullptr || data->kind() != H5ioKind::Array) {
        return damaged(path, std::format("the {} has no data", what));
    }
    if (data->array().kind() == HDF5ValueKind::Complex) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: complex {} values (output=\"complex\") are not supported", utf8_from_path(path.filename()), what)));
    }
    auto values = data->array().toDoubles();
    if (!values) {
        return damaged(path, std::format("the {} data are not numbers", what));
    }
    return std::pair(*std::move(values), data->array().shape());
}

Expected<std::shared_ptr<const Info>> info_of(const H5ioValue& state, const std::filesystem::path& path)
{
    const H5ioValue* info = member(state, "info");
    if (info == nullptr) {
        return damaged(path, "it has no info");
    }
    auto parsed = info_from_h5io(*info);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    return std::make_shared<const Info>(*std::move(parsed));
}

/** Events, event_id, selection and drop_log of an Epochs object's state. */
template<class Target>
void read_epochs_state(const H5ioValue& state, Target& target)
{
    if (const H5ioValue* events = member(state, "events"); events != nullptr && events->kind() == H5ioKind::Array && events->array().shape().size() == 2 && events->array().shape()[1] == 3) {
        const std::vector<double> values = events->array().toDoubles().value_or(std::vector<double>());
        target.events.resize(static_cast<Eigen::Index>(values.size() / 3), 3);
        for (std::size_t i = 0; i < values.size(); ++i) {
            target.events(static_cast<Eigen::Index>(i / 3), static_cast<Eigen::Index>(i % 3)) = static_cast<std::int64_t>(values[i]);
        }
    }
    if (const H5ioValue* eventId = member(state, "event_id")) {
        for (const auto& [name, id] : eventId->items()) {
            target.eventId.emplace_back(name, id.toInteger());
        }
    }
    if (const H5ioValue* selection = member(state, "selection"); selection != nullptr && selection->kind() == H5ioKind::Array) {
        for (const double v : selection->array().toDoubles().value_or(std::vector<double>())) {
            target.selection.push_back(static_cast<std::int64_t>(v));
        }
    }
    if (const H5ioValue* dropLog = member(state, "drop_log")) {
        for (const H5ioValue& entry : dropLog->elements()) {
            std::vector<std::string> reasons;
            for (const H5ioValue& reason : entry.elements()) {
                reasons.push_back(reason.text());
            }
            target.dropLog.push_back(std::move(reasons));
        }
    }
}

template<class Source>
void write_epochs_state(H5ioValue& state, const Source& source)
{
    H5ioValue dropLog = H5ioValue::tuple();
    for (const auto& reasons : source.dropLog) {
        H5ioValue entry = H5ioValue::tuple();
        for (const std::string& reason : reasons) {
            entry.append(H5ioValue::string(reason));
        }
        dropLog.append(std::move(entry));
    }
    state.insert("drop_log", std::move(dropLog));
    H5ioValue eventId = H5ioValue::dict();
    for (const auto& [name, id] : source.eventId) {
        eventId.insert(name, H5ioValue::integer(id));
    }
    state.insert("event_id", std::move(eventId));
    std::vector<std::int64_t> events;
    for (Eigen::Index r = 0; r < source.events.rows(); ++r) {
        for (Eigen::Index c = 0; c < 3; ++c) {
            events.push_back(source.events(r, c));
        }
    }
    state.insert("events", H5ioValue::array(HDF5Value::fromIntegers(events, {static_cast<std::uint64_t>(source.events.rows()), 3})));
    state.insert("metadata", H5ioValue::none());
    state.insert("selection", H5ioValue::array(HDF5Value::fromIntegers(source.selection, {source.selection.size()})));
}

H5ioValue dims_of(std::initializer_list<const char*> names)
{
    H5ioValue dims = H5ioValue::tuple();
    for (const char* name : names) {
        dims.append(H5ioValue::string(name));
    }
    return dims;
}

/** The TFR of one state dict of tfr.save or of an entry of write_tfrs. */
Expected<TFR> tfr_of(const H5ioValue& state, const std::filesystem::path& path)
{
    auto data = data_of(state, path, "TFR");
    if (!data) {
        return std::unexpected(data.error());
    }
    auto info = info_of(state, path);
    if (!info) {
        return std::unexpected(info.error());
    }
    const auto& [values, shape] = *data;
    const Eigen::RowVectorXd freqs = row_of(state, "freqs");
    const Eigen::RowVectorXd times = row_of(state, "times");
    const bool epochs = shape.size() == 4;
    if (shape.size() == 5 || (shape.size() == 4 && member(state, "nave") != nullptr)) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: TFRs per taper are not supported", utf8_from_path(path.filename()))));
    }
    if ((shape.size() != 3 && !epochs) || shape[shape.size() - 2] != static_cast<std::uint64_t>(freqs.size()) || shape.back() != static_cast<std::uint64_t>(times.size())) {
        return damaged(path, "the power does not match the frequencies and times");
    }
    const auto nFreqs = static_cast<Eigen::Index>(freqs.size());
    const auto nTimes = static_cast<Eigen::Index>(times.size());
    const std::size_t nCh = shape[shape.size() - 3];
    const std::size_t nEpochs = epochs ? shape[0] : 1;
    std::vector<std::vector<Eigen::MatrixXd>> power(nEpochs, std::vector<Eigen::MatrixXd>(nCh, Eigen::MatrixXd(nFreqs, nTimes)));
    std::size_t k = 0;
    for (auto& epoch : power) {
        for (Eigen::MatrixXd& channel : epoch) {
            for (Eigen::Index f = 0; f < nFreqs; ++f) {
                for (Eigen::Index t = 0; t < nTimes; ++t) {
                    channel(f, t) = values[k++];
                }
            }
        }
    }
    const H5ioValue* sfreq = member(state, "sfreq");
    const H5ioValue* decim = member(state, "decim");
    if (epochs) {
        EpochsTFR tfr;
        tfr.epochData = std::move(power);
        tfr.vecFreqs = freqs;
        tfr.vecTimes = times;
        tfr.info = *std::move(info);
        tfr.method = text_of(state, "method", "unknown");
        tfr.dataType = text_of(state, "data_type", "Power Estimates");
        tfr.sfreq = sfreq != nullptr ? sfreq->toDouble() : tfr.info->sfreq;
        tfr.decim = decim != nullptr ? static_cast<int>(decim->toInteger()) : 1;
        read_epochs_state(state, tfr);
        return tfr;
    }
    AverageTFR tfr;
    tfr.tfrData = std::move(power.front());
    tfr.vecFreqs = freqs;
    tfr.vecTimes = times;
    tfr.info = *std::move(info);
    tfr.method = text_of(state, "method", "unknown");
    tfr.dataType = text_of(state, "data_type", "Power Estimates");
    tfr.sfreq = sfreq != nullptr ? sfreq->toDouble() : tfr.info->sfreq;
    tfr.decim = decim != nullptr ? static_cast<int>(decim->toInteger()) : 1;
    if (const H5ioValue* nave = member(state, "nave")) {
        tfr.nave = static_cast<int>(nave->toInteger());
        tfr.instType = text_of(state, "inst_type_str", "Evoked");
    } else {
        tfr.instType = text_of(state, "inst_type_str", "Raw");
    }
    tfr.comment = text_of(state, "comment");
    return tfr;
}

Expected<H5ioValue> tfr_state(const AverageTFR& tfr)
{
    const auto nFreqs = tfr.vecFreqs.size();
    const auto nTimes = tfr.vecTimes.size();
    if (tfr.info == nullptr) {
        return invalid("the TFR has no info, which MNE-Python needs");
    }
    std::vector<double> values;
    for (const Eigen::MatrixXd& channel : tfr.tfrData) {
        if (channel.rows() != nFreqs || channel.cols() != nTimes) {
            return invalid(std::format("a channel's power is {} x {} for {} frequencies and {} times", channel.rows(), channel.cols(), nFreqs, nTimes));
        }
        for (Eigen::Index f = 0; f < nFreqs; ++f) {
            for (Eigen::Index t = 0; t < nTimes; ++t) {
                values.push_back(channel(f, t));
            }
        }
    }
    H5ioValue state = H5ioValue::dict();
    state.insert("baseline", H5ioValue::none());
    if (tfr.nave) {
        state.insert("comment", H5ioValue::string(tfr.comment));
    }
    state.insert("data", H5ioValue::array(HDF5Value::fromFloats(std::move(values), {tfr.tfrData.size(), static_cast<std::uint64_t>(nFreqs), static_cast<std::uint64_t>(nTimes)})));
    state.insert("data_type", H5ioValue::string(tfr.dataType));
    state.insert("decim", H5ioValue::integer(tfr.decim));
    state.insert("dims", dims_of({"channel", "freq", "time"}));
    state.insert("freqs", row_value(tfr.vecFreqs));
    state.insert("info", h5io_from_info(*tfr.info, tfr.sfreq));
    state.insert("inst_type_str", H5ioValue::string(tfr.instType));
    state.insert("method", H5ioValue::string(tfr.method));
    if (tfr.nave) {
        state.insert("nave", H5ioValue::integer(*tfr.nave));
    }
    state.insert("sfreq", H5ioValue::real(tfr.sfreq > 0.0 ? tfr.sfreq : tfr.info->sfreq));
    state.insert("times", row_value(tfr.vecTimes));
    state.insert("weights", H5ioValue::none());
    return state;
}

H5ioValue spectrum_state_base(const Eigen::MatrixXd* single, const std::vector<Eigen::MatrixXd>* epochs, const Eigen::RowVectorXd& freqs, const Info& info, const std::string& method, const std::string& instType, const std::string& dataType, double sfreq)
{
    std::vector<double> values;
    std::vector<std::uint64_t> shape;
    auto append = [&values](const Eigen::MatrixXd& m) {
        for (Eigen::Index r = 0; r < m.rows(); ++r) {
            for (Eigen::Index c = 0; c < m.cols(); ++c) {
                values.push_back(m(r, c));
            }
        }
    };
    if (single != nullptr) {
        append(*single);
        shape = {static_cast<std::uint64_t>(single->rows()), static_cast<std::uint64_t>(single->cols())};
    } else {
        for (const Eigen::MatrixXd& m : *epochs) {
            append(m);
        }
        shape = {epochs->size(), epochs->empty() ? 0U : static_cast<std::uint64_t>(epochs->front().rows()), static_cast<std::uint64_t>(freqs.size())};
    }
    H5ioValue state = H5ioValue::dict();
    state.insert("data", H5ioValue::array(HDF5Value::fromFloats(std::move(values), std::move(shape))));
    state.insert("data_type", H5ioValue::string(dataType));
    state.insert("dims", single != nullptr ? dims_of({"channel", "freq"}) : dims_of({"epoch", "channel", "freq"}));
    state.insert("freqs", row_value(freqs));
    state.insert("info", h5io_from_info(info, sfreq));
    state.insert("inst_type_str", H5ioValue::string(instType));
    state.insert("method", H5ioValue::string(method));
    state.insert("sfreq", H5ioValue::real(sfreq > 0.0 ? sfreq : info.sfreq));
    state.insert("weights", H5ioValue::none());
    return state;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<std::vector<TFR>> mne::read_tfrs(const std::filesystem::path& path)
{
    auto state = read_h5io(path, kTitle);
    if (!state) {
        return std::unexpected(state.error());
    }
    std::vector<TFR> out;
    if (state->kind() == H5ioKind::Dict && state->find("inst_type_str") != nullptr) {
        auto tfr = tfr_of(*state, path);
        if (!tfr) {
            return std::unexpected(tfr.error());
        }
        out.push_back(*std::move(tfr));
        return out;
    }
    // write_tfrs: a list of (comment, state)
    if (state->kind() != H5ioKind::List && state->kind() != H5ioKind::Tuple) {
        return damaged(path, "the \"mnepython\" data is not a TFR");
    }
    for (const H5ioValue& entry : state->elements()) {
        if (entry.elements().size() != 2 || entry.elements()[1].kind() != H5ioKind::Dict) {
            return damaged(path, "an entry of the TFR list is not (comment, TFR)");
        }
        auto tfr = tfr_of(entry.elements()[1], path);
        if (!tfr) {
            return std::unexpected(tfr.error());
        }
        if (auto* average = std::get_if<AverageTFR>(&*tfr)) {
            const H5ioValue& key = entry.elements()[0];
            average->comment = key.kind() == H5ioKind::String ? key.text() : std::to_string(key.toInteger());
            // read_tfrs' defaults for the entries of write_tfrs
            if (entry.elements()[1].find("inst_type_str") == nullptr) {
                average->instType = average->nave ? "Evoked" : "Raw";
            }
        }
        out.push_back(*std::move(tfr));
    }
    return out;
}

//=============================================================================================================

Expected<void> mne::write_tfr(const std::filesystem::path& path, const AverageTFR& tfr)
{
    auto state = tfr_state(tfr);
    if (!state) {
        return std::unexpected(state.error());
    }
    return write_h5io(path, *state, kTitle);
}

//=============================================================================================================

Expected<void> mne::write_tfr(const std::filesystem::path& path, const EpochsTFR& tfr)
{
    if (tfr.info == nullptr) {
        return invalid("the TFR has no info, which MNE-Python needs");
    }
    const auto nFreqs = tfr.vecFreqs.size();
    const auto nTimes = tfr.vecTimes.size();
    const std::size_t nCh = tfr.epochData.empty() ? tfr.info->chs.size() : tfr.epochData.front().size();
    std::vector<double> values;
    for (const auto& epoch : tfr.epochData) {
        if (epoch.size() != nCh) {
            return invalid("the epochs differ in their number of channels");
        }
        for (const Eigen::MatrixXd& channel : epoch) {
            if (channel.rows() != nFreqs || channel.cols() != nTimes) {
                return invalid(std::format("a channel's power is {} x {} for {} frequencies and {} times", channel.rows(), channel.cols(), nFreqs, nTimes));
            }
            for (Eigen::Index f = 0; f < nFreqs; ++f) {
                for (Eigen::Index t = 0; t < nTimes; ++t) {
                    values.push_back(channel(f, t));
                }
            }
        }
    }
    H5ioValue state = H5ioValue::dict();
    state.insert("baseline", H5ioValue::none());
    state.insert("data", H5ioValue::array(HDF5Value::fromFloats(std::move(values), {tfr.epochData.size(), nCh, static_cast<std::uint64_t>(nFreqs), static_cast<std::uint64_t>(nTimes)})));
    state.insert("data_type", H5ioValue::string(tfr.dataType));
    state.insert("decim", H5ioValue::integer(tfr.decim));
    state.insert("dims", dims_of({"epoch", "channel", "freq", "time"}));
    state.insert("freqs", row_value(tfr.vecFreqs));
    state.insert("info", h5io_from_info(*tfr.info, tfr.sfreq));
    state.insert("inst_type_str", H5ioValue::string("Epochs"));
    state.insert("method", H5ioValue::string(tfr.method));
    state.insert("raw_times", row_value(tfr.vecTimes));
    state.insert("sfreq", H5ioValue::real(tfr.sfreq > 0.0 ? tfr.sfreq : tfr.info->sfreq));
    state.insert("times", row_value(tfr.vecTimes));
    state.insert("weights", H5ioValue::none());
    write_epochs_state(state, tfr);
    return write_h5io(path, state, kTitle);
}

//=============================================================================================================

Expected<void> mne::write_tfrs(const std::filesystem::path& path, std::span<const AverageTFR> tfrs)
{
    H5ioValue list = H5ioValue::list();
    for (std::size_t i = 0; i < tfrs.size(); ++i) {
        auto state = tfr_state(tfrs[i]);
        if (!state) {
            return std::unexpected(state.error());
        }
        H5ioValue entry = H5ioValue::tuple();
        entry.append(tfrs[i].comment.empty() ? H5ioValue::integer(static_cast<std::int64_t>(i)) : H5ioValue::string(tfrs[i].comment));
        entry.append(*std::move(state));
        list.append(std::move(entry));
    }
    return write_h5io(path, list, kTitle);
}

//=============================================================================================================

Expected<SpectrumOrEpochs> mne::read_spectrum(const std::filesystem::path& path)
{
    auto state = read_h5io(path, kTitle);
    if (!state) {
        return std::unexpected(state.error());
    }
    if (state->kind() != H5ioKind::Dict || state->find("freqs") == nullptr) {
        return damaged(path, "the \"mnepython\" data is not a spectrum");
    }
    auto data = data_of(*state, path, "spectrum");
    if (!data) {
        return std::unexpected(data.error());
    }
    auto info = info_of(*state, path);
    if (!info) {
        return std::unexpected(info.error());
    }
    const auto& [values, shape] = *data;
    const Eigen::RowVectorXd freqs = row_of(*state, "freqs");
    bool epochs = false;
    bool tapers = false;
    if (const H5ioValue* dims = member(*state, "dims")) {
        for (const H5ioValue& dim : dims->elements()) {
            epochs = epochs || dim.text() == "epoch";
            tapers = tapers || dim.text() == "taper";
        }
    }
    if (tapers) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{}: spectra per taper are not supported", utf8_from_path(path.filename()))));
    }
    if (shape.size() != (epochs ? 3U : 2U) || shape.back() != static_cast<std::uint64_t>(freqs.size())) {
        return damaged(path, "the spectrum does not match its frequencies");
    }
    const auto nCh = static_cast<Eigen::Index>(shape[shape.size() - 2]);
    const auto nFreqs = static_cast<Eigen::Index>(freqs.size());
    const std::size_t nEpochs = epochs ? shape[0] : 1;
    std::vector<Eigen::MatrixXd> psd(nEpochs, Eigen::MatrixXd(nCh, nFreqs));
    std::size_t k = 0;
    for (Eigen::MatrixXd& m : psd) {
        for (Eigen::Index r = 0; r < nCh; ++r) {
            for (Eigen::Index c = 0; c < nFreqs; ++c) {
                m(r, c) = values[k++];
            }
        }
    }
    const H5ioValue* sfreq = member(*state, "sfreq");
    if (epochs) {
        EpochsSpectrum spectrum;
        spectrum.epochPsd = std::move(psd);
        spectrum.vecFreqs = freqs;
        spectrum.info = *std::move(info);
        spectrum.method = text_of(*state, "method", "unknown");
        spectrum.dataType = text_of(*state, "data_type", "Power Spectrum");
        spectrum.instType = text_of(*state, "inst_type_str", "Epochs");
        spectrum.sfreq = sfreq != nullptr ? sfreq->toDouble() : spectrum.info->sfreq;
        read_epochs_state(*state, spectrum);
        return spectrum;
    }
    Spectrum spectrum;
    spectrum.matPsd = std::move(psd.front());
    spectrum.vecFreqs = freqs;
    spectrum.info = *std::move(info);
    spectrum.method = text_of(*state, "method", "unknown");
    spectrum.dataType = text_of(*state, "data_type", "Power Spectrum");
    spectrum.instType = text_of(*state, "inst_type_str", "Raw");
    spectrum.sfreq = sfreq != nullptr ? sfreq->toDouble() : spectrum.info->sfreq;
    if (const H5ioValue* nave = member(*state, "nave")) {
        spectrum.nave = static_cast<int>(nave->toInteger());
    }
    return spectrum;
}

//=============================================================================================================

Expected<void> mne::write_spectrum(const std::filesystem::path& path, const Spectrum& spectrum)
{
    if (spectrum.info == nullptr) {
        return invalid("the spectrum has no info, which MNE-Python needs");
    }
    if (spectrum.matPsd.cols() != spectrum.vecFreqs.size()) {
        return invalid(std::format("the PSD has {} columns for {} frequencies", spectrum.matPsd.cols(), spectrum.vecFreqs.size()));
    }
    H5ioValue state = spectrum_state_base(&spectrum.matPsd, nullptr, spectrum.vecFreqs, *spectrum.info, spectrum.method, spectrum.instType, spectrum.dataType, spectrum.sfreq);
    state.insert("nave", spectrum.nave ? H5ioValue::integer(*spectrum.nave) : H5ioValue::none());
    return write_h5io(path, state, kTitle);
}

//=============================================================================================================

Expected<void> mne::write_spectrum(const std::filesystem::path& path, const EpochsSpectrum& spectrum)
{
    if (spectrum.info == nullptr) {
        return invalid("the spectrum has no info, which MNE-Python needs");
    }
    for (const Eigen::MatrixXd& m : spectrum.epochPsd) {
        if (m.cols() != spectrum.vecFreqs.size() || m.rows() != spectrum.epochPsd.front().rows()) {
            return invalid("the PSD of an epoch does not match the frequencies or the other epochs");
        }
    }
    H5ioValue state = spectrum_state_base(nullptr, &spectrum.epochPsd, spectrum.vecFreqs, *spectrum.info, spectrum.method, spectrum.instType, spectrum.dataType, spectrum.sfreq);
    state.insert("nave", H5ioValue::none());
    write_epochs_state(state, spectrum);
    // An EpochsSpectrumArray made without events keeps None for them, as does MNE-Python
    if (spectrum.events.rows() == 0) {
        state.insert("events", H5ioValue::none());
    }
    if (spectrum.eventId.empty()) {
        state.insert("event_id", H5ioValue::none());
    }
    return write_h5io(path, state, kTitle);
}

//=============================================================================================================

Expected<CrossSpectralDensity> mne::read_csd(const std::filesystem::path& path)
{
    auto state = read_h5io(path, "conpy");
    if (!state) {
        return std::unexpected(state.error());
    }
    if (state->kind() != H5ioKind::Dict) {
        return damaged(path, "the \"conpy\" data is not a cross-spectral density");
    }
    const H5ioValue* data = member(*state, "data");
    const H5ioValue* names = member(*state, "ch_names");
    const H5ioValue* frequencies = member(*state, "frequencies");
    if (data == nullptr || names == nullptr || frequencies == nullptr || data->kind() != H5ioKind::Array) {
        return damaged(path, "a cross-spectral density needs data, ch_names and frequencies");
    }
    CrossSpectralDensity csd;
    for (const H5ioValue& name : names->elements()) {
        csd.chNames.push_back(name.text());
    }
    const auto nCh = static_cast<Eigen::Index>(csd.chNames.size());
    const HDF5Value& array = data->array();
    const std::vector<std::uint64_t>& shape = array.shape();
    const std::uint64_t nPairs = static_cast<std::uint64_t>(nCh) * static_cast<std::uint64_t>(nCh + 1) / 2;
    const std::uint64_t nFreqs = shape.size() == 2 ? shape[1] : 1;
    if (shape.empty() || shape.size() > 2 || shape[0] != nPairs) {
        return damaged(path, std::format("the data do not hold the upper triangle of {} channels", nCh));
    }
    std::vector<std::complex<double>> values;
    if (array.kind() == HDF5ValueKind::Complex) {
        values = array.complexes();
    } else {
        for (const double v : array.toDoubles().value_or(std::vector<double>())) {
            values.emplace_back(v, 0.0);
        }
    }
    if (values.size() != nPairs * nFreqs) {
        return damaged(path, "the data are not numbers");
    }
    // The bins: one frequency each, or the frequencies summarised by csd.mean()
    std::vector<std::vector<double>> bins;
    bool binned = false;
    if (frequencies->kind() == H5ioKind::Array) {
        for (const double f : frequencies->array().toDoubles().value_or(std::vector<double>())) {
            bins.push_back({f});
        }
    } else {
        for (const H5ioValue& f : frequencies->elements()) {
            std::vector<double> bin;
            if (f.kind() == H5ioKind::List || f.kind() == H5ioKind::Tuple) {
                for (const H5ioValue& g : f.elements()) {
                    bin.push_back(g.toDouble());
                }
                binned = true;
            } else if (f.kind() == H5ioKind::Array && f.array().size() != 1) {
                bin = f.array().toDoubles().value_or(std::vector<double>());
                binned = true;
            } else {
                bin.push_back(f.toDouble());
            }
            bins.push_back(std::move(bin));
        }
    }
    if (bins.size() != nFreqs) {
        return damaged(path, "the frequencies do not match the data");
    }
    csd.vecFreqs.resize(static_cast<Eigen::Index>(nFreqs));
    for (std::size_t f = 0; f < bins.size(); ++f) {
        double sum = 0.0;
        for (const double v : bins[f]) {
            sum += v;
        }
        csd.vecFreqs[static_cast<Eigen::Index>(f)] = bins[f].empty() ? 0.0 : sum / static_cast<double>(bins[f].size());
    }
    if (binned) {
        csd.frequencyBins = std::move(bins);
    }
    csd.matCsd = Eigen::MatrixXcd::Zero(nCh, nCh);
    // As MNE-Python's _vector_to_sym_mat (csd.get_data): the upper triangle, its conjugate in the lower one and
    // the real part on the diagonal (the rounding residue of the imaginary part a CSD may store there is dropped)
    for (std::uint64_t f = 0; f < nFreqs; ++f) {
        Eigen::MatrixXcd m(nCh, nCh);
        std::uint64_t pair = 0;
        for (Eigen::Index i = 0; i < nCh; ++i) {
            for (Eigen::Index j = i; j < nCh; ++j, ++pair) {
                const std::complex<double> v = values[pair * nFreqs + f];
                // MNE-Python's arithmetic, mat + mat.conj().T with the diagonal halved, signed zeros included
                if (i == j) {
                    m(i, i) = {(v.real() + v.real()) / 2.0, (v.imag() + (-v.imag())) / 2.0};
                } else {
                    m(i, j) = {v.real() + 0.0, v.imag() + (-0.0)};
                    m(j, i) = {0.0 + v.real(), 0.0 + (-v.imag())};
                }
            }
        }
        csd.matCsd += m;
        csd.csdByFreq.push_back(std::move(m));
    }
    if (nFreqs > 0) {
        csd.matCsd /= static_cast<double>(nFreqs);
    }
    if (const H5ioValue* nFft = member(*state, "n_fft")) {
        csd.nFft = static_cast<int>(nFft->toInteger());
    }
    if (const H5ioValue* tmin = member(*state, "tmin")) {
        csd.tmin = tmin->toDouble();
    }
    if (const H5ioValue* tmax = member(*state, "tmax")) {
        csd.tmax = tmax->toDouble();
    }
    if (const H5ioValue* projs = member(*state, "projs")) {
        auto list = projections_from_h5io(*projs);
        if (!list) {
            return std::unexpected(list.error());
        }
        csd.projs = *std::move(list);
    }
    return csd;
}

//=============================================================================================================

Expected<void> mne::write_csd(const std::filesystem::path& path, const CrossSpectralDensity& csd)
{
    const auto nCh = static_cast<Eigen::Index>(csd.chNames.size());
    const std::size_t nFreqs = csd.csdByFreq.size();
    if (static_cast<std::size_t>(csd.vecFreqs.size()) != nFreqs || (!csd.frequencyBins.empty() && csd.frequencyBins.size() != nFreqs)) {
        return invalid(std::format("{} CSD matrices for {} frequencies", nFreqs, csd.vecFreqs.size()));
    }
    for (const Eigen::MatrixXcd& m : csd.csdByFreq) {
        if (m.rows() != nCh || m.cols() != nCh) {
            return invalid(std::format("a CSD matrix is {} x {} for {} channels", m.rows(), m.cols(), nCh));
        }
    }
    const std::uint64_t nPairs = static_cast<std::uint64_t>(nCh) * static_cast<std::uint64_t>(nCh + 1) / 2;
    std::vector<std::complex<double>> values;
    values.reserve(nPairs * nFreqs);
    // The upper triangle of each matrix, pair by pair
    for (Eigen::Index i = 0; i < nCh; ++i) {
        for (Eigen::Index j = i; j < nCh; ++j) {
            for (const Eigen::MatrixXcd& m : csd.csdByFreq) {
                values.push_back(m(i, j));
            }
        }
    }
    H5ioValue names = H5ioValue::list();
    for (const std::string& name : csd.chNames) {
        names.append(H5ioValue::string(name));
    }
    H5ioValue frequencies = H5ioValue::list();
    for (std::size_t f = 0; f < nFreqs; ++f) {
        if (csd.frequencyBins.empty()) {
            frequencies.append(H5ioValue::real(csd.vecFreqs[static_cast<Eigen::Index>(f)]));
        } else {
            H5ioValue bin = H5ioValue::list();
            for (const double v : csd.frequencyBins[f]) {
                bin.append(H5ioValue::real(v));
            }
            frequencies.append(std::move(bin));
        }
    }
    H5ioValue state = H5ioValue::dict();
    state.insert("ch_names", std::move(names));
    state.insert("data", H5ioValue::array(HDF5Value::fromComplex(std::move(values), {nPairs, static_cast<std::uint64_t>(nFreqs)})));
    state.insert("frequencies", std::move(frequencies));
    state.insert("n_fft", H5ioValue::integer(csd.nFft));
    state.insert("projs", h5io_from_projections(csd.projs));
    state.insert("tmax", csd.tmax ? H5ioValue::real(*csd.tmax) : H5ioValue::none());
    state.insert("tmin", csd.tmin ? H5ioValue::real(*csd.tmin) : H5ioValue::none());
    return write_h5io(path, state, "conpy");
}
