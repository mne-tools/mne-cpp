//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     h5io_info.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of info_from_h5io(), h5io_from_info() and the projector and covariance conversions, after
 *           MNE-Python 1.13 (mne/_fiff/meas_info.py: Info, _restore_mne_types; mne/cov.py: Covariance).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "h5io_info.h"
#include "h5io.h"
#include "hdf5_value.h"

#include <mne/core/constants.h>
#include <mne/core/covariance.h>
#include <mne/core/info.h>
#include <mne/core/projection.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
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

std::unexpected<Error> damaged(std::string what)
{
    return std::unexpected(Error(ErrorCode::Format, std::move(what)));
}

/** The member @p key of a dict, or nullptr if it is missing or None. */
const H5ioValue* member(const H5ioValue& dict, std::string_view key)
{
    const H5ioValue* value = dict.find(key);
    return value == nullptr || value->isNone() ? nullptr : value;
}

double number_of(const H5ioValue& dict, std::string_view key, double fallback)
{
    const H5ioValue* value = member(dict, key);
    return value == nullptr ? fallback : value->toDouble();
}

std::int64_t integer_of(const H5ioValue& dict, std::string_view key, std::int64_t fallback)
{
    const H5ioValue* value = member(dict, key);
    return value == nullptr ? fallback : value->toInteger();
}

std::string text_of(const H5ioValue& dict, std::string_view key)
{
    const H5ioValue* value = member(dict, key);
    return value != nullptr && value->kind() == H5ioKind::String ? value->text() : std::string();
}

StringList strings_of(const H5ioValue* list)
{
    StringList out;
    if (list == nullptr) {
        return out;
    }
    if (list->kind() == H5ioKind::Array) {
        return list->array().strings();
    }
    for (const H5ioValue& element : list->elements()) {
        out.push_back(element.text());
    }
    return out;
}

/** The C-order elements of a numeric array member, or nothing. */
std::vector<double> floats_of(const H5ioValue& dict, std::string_view key)
{
    const H5ioValue* value = member(dict, key);
    if (value == nullptr || (value->kind() != H5ioKind::Array && value->kind() != H5ioKind::NumpyScalar)) {
        return {};
    }
    return value->array().toDoubles().value_or(std::vector<double>());
}

H5ioValue string_list(const StringList& names)
{
    H5ioValue list = H5ioValue::list();
    for (const std::string& name : names) {
        list.append(H5ioValue::string(name));
    }
    return list;
}

H5ioValue text_or_none(const std::string& text)
{
    return text.empty() ? H5ioValue::none() : H5ioValue::string(text);
}

Expected<Transform> transform_from_h5io(const H5ioValue& dict)
{
    const std::vector<double> trans = floats_of(dict, "trans");
    if (trans.size() != 16) {
        return damaged("h5io info: a transform has no 4 x 4 matrix");
    }
    Eigen::Matrix4f matrix;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            matrix(r, c) = static_cast<float>(trans[static_cast<std::size_t>(4 * r + c)]);
        }
    }
    return Transform(static_cast<int>(integer_of(dict, "from", 0)), static_cast<int>(integer_of(dict, "to", 0)), matrix);
}

H5ioValue h5io_from_transform(const Transform& t)
{
    if (t.from < 0 || t.to < 0) {
        return H5ioValue::none();
    }
    H5ioValue dict = H5ioValue::dict();
    dict.insert("from", H5ioValue::integer(t.from));
    dict.insert("to", H5ioValue::integer(t.to));
    dict.insert("trans", H5ioValue::matrix(t.trans.cast<double>()));
    return dict;
}

/** The channel of a chs entry, with loc turned into the FIFF reader's chpos, coil_trans and eeg_loc. */
ChannelInfo channel_from_h5io(const H5ioValue& ch)
{
    ChannelInfo info;
    info.ch_name = text_of(ch, "ch_name");
    info.kind = static_cast<std::int32_t>(integer_of(ch, "kind", 0));
    info.chpos.coil_type = static_cast<std::int32_t>(integer_of(ch, "coil_type", 0));
    info.coord_frame = static_cast<std::int32_t>(integer_of(ch, "coord_frame", FIFFV_COORD_UNKNOWN));
    info.unit = static_cast<std::int32_t>(integer_of(ch, "unit", 0));
    info.unit_mul = static_cast<std::int32_t>(integer_of(ch, "unit_mul", 0));
    info.cal = static_cast<float>(number_of(ch, "cal", 1.0));
    info.range = static_cast<float>(number_of(ch, "range", 1.0));
    info.scanNo = static_cast<std::int32_t>(integer_of(ch, "scanno", 0));
    info.logNo = static_cast<std::int32_t>(integer_of(ch, "logno", 0));
    std::vector<double> loc = floats_of(ch, "loc");
    loc.resize(12, std::numeric_limits<double>::quiet_NaN());
    for (int i = 0; i < 3; ++i) {
        info.chpos.r0[i] = static_cast<float>(loc[static_cast<std::size_t>(i)]);
        info.chpos.ex[i] = static_cast<float>(loc[static_cast<std::size_t>(3 + i)]);
        info.chpos.ey[i] = static_cast<float>(loc[static_cast<std::size_t>(6 + i)]);
        info.chpos.ez[i] = static_cast<float>(loc[static_cast<std::size_t>(9 + i)]);
    }
    if (info.kind == FIFFV_MEG_CH || info.kind == FIFFV_REF_MEG_CH) {
        info.coil_trans.setIdentity();
        info.coil_trans.block<3, 1>(0, 0) = info.chpos.ex;
        info.coil_trans.block<3, 1>(0, 1) = info.chpos.ey;
        info.coil_trans.block<3, 1>(0, 2) = info.chpos.ez;
        info.coil_trans.block<3, 1>(0, 3) = info.chpos.r0;
    } else if (info.kind == FIFFV_EEG_CH) {
        info.eeg_loc.col(0) = info.chpos.r0;
        if (info.chpos.ex.allFinite() && info.chpos.ex.norm() > 0) {
            info.eeg_loc.col(1) = info.chpos.ex;
        }
    }
    return info;
}

H5ioValue h5io_from_channel(const ChannelInfo& ch)
{
    Eigen::VectorXd loc(12);
    loc << ch.chpos.r0.cast<double>(), ch.chpos.ex.cast<double>(), ch.chpos.ey.cast<double>(), ch.chpos.ez.cast<double>();
    H5ioValue dict = H5ioValue::dict();
    dict.insert("cal", H5ioValue::real(ch.cal));
    dict.insert("ch_name", H5ioValue::string(ch.ch_name));
    dict.insert("coil_type", H5ioValue::integer(ch.chpos.coil_type));
    dict.insert("coord_frame", H5ioValue::integer(ch.coord_frame));
    dict.insert("kind", H5ioValue::integer(ch.kind));
    dict.insert("loc", H5ioValue::vector(loc));
    dict.insert("logno", H5ioValue::integer(ch.logNo));
    dict.insert("range", H5ioValue::real(ch.range));
    dict.insert("scanno", H5ioValue::integer(ch.scanNo));
    dict.insert("unit", H5ioValue::integer(ch.unit));
    dict.insert("unit_mul", H5ioValue::integer(ch.unit_mul));
    return dict;
}

/** Seconds and microseconds since the epoch of an isoformat() such as "2002-12-03T19:01:10.720100+00:00". */
bool parse_isoformat(std::string_view text, std::int64_t& secs, std::int32_t& usecs)
{
    auto field = [&text](std::size_t pos, std::size_t len, int& out) {
        return pos + len <= text.size() && std::from_chars(text.data() + pos, text.data() + pos + len, out).ec == std::errc();
    };
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
    if (!field(0, 4, y) || !field(5, 2, mo) || !field(8, 2, d) || !field(11, 2, h) || !field(14, 2, mi) || !field(17, 2, s)) {
        return false;
    }
    std::size_t pos = 19;
    usecs = 0;
    if (pos < text.size() && text[pos] == '.') {
        std::size_t digits = 0;
        while (pos + 1 + digits < text.size() && text[pos + 1 + digits] >= '0' && text[pos + 1 + digits] <= '9') {
            ++digits;
        }
        int fraction = 0;
        if (digits == 0 || digits > 6 || !field(pos + 1, digits, fraction)) {
            return false;
        }
        for (std::size_t i = digits; i < 6; ++i) {
            fraction *= 10;
        }
        usecs = fraction;
        pos += 1 + digits;
    }
    int offset = 0;
    if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
        int oh = 0, om = 0;
        if (!field(pos + 1, 2, oh) || !field(pos + 4, 2, om)) {
            return false;
        }
        offset = (text[pos] == '-' ? -1 : 1) * (oh * 3600 + om * 60);
    }
    const std::chrono::year_month_day date{std::chrono::year(y), std::chrono::month(static_cast<unsigned>(mo)), std::chrono::day(static_cast<unsigned>(d))};
    if (!date.ok()) {
        return false;
    }
    secs = std::chrono::sys_days(date).time_since_epoch().count() * 86400LL + h * 3600LL + mi * 60LL + s - offset;
    return true;
}

/** Python's datetime.isoformat() of a UTC time (microseconds only when not zero). */
std::string isoformat(std::int64_t secs, std::int32_t usecs)
{
    const std::chrono::sys_seconds time{std::chrono::seconds(secs)};
    const std::chrono::sys_days day = std::chrono::floor<std::chrono::days>(time);
    const std::chrono::year_month_day date(day);
    const std::chrono::hh_mm_ss<std::chrono::seconds> clock(time - day);
    std::string out = std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}", static_cast<int>(date.year()), static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()), clock.hours().count(), clock.minutes().count(), clock.seconds().count());
    if (usecs != 0) {
        out += std::format(".{:06}", usecs);
    }
    return out + "+00:00";
}

Expected<Projection> projection_from_h5io(const H5ioValue& dict)
{
    if (dict.kind() != H5ioKind::Dict) {
        return damaged("h5io info: a projector is not a dict");
    }
    const H5ioValue* data = member(dict, "data");
    const H5ioValue* matrix = data == nullptr ? nullptr : member(*data, "data");
    if (matrix == nullptr || matrix->kind() != H5ioKind::Array) {
        return damaged("h5io info: a projector has no data");
    }
    auto values = matrix->toMatrix();
    if (!values) {
        return std::unexpected(values.error());
    }
    Projection proj;
    proj.kind = static_cast<std::int32_t>(integer_of(dict, "kind", 0));
    const H5ioValue* active = member(dict, "active");
    proj.active = active != nullptr && active->toBool();
    proj.desc = text_of(dict, "desc");
    proj.data.nrow = static_cast<std::int32_t>(integer_of(*data, "nrow", values->rows()));
    proj.data.ncol = static_cast<std::int32_t>(integer_of(*data, "ncol", values->cols()));
    proj.data.row_names = strings_of(member(*data, "row_names"));
    proj.data.col_names = strings_of(member(*data, "col_names"));
    proj.data.data = *std::move(values);
    // A one-row projector stored as a vector comes back as a column
    if (proj.data.data.cols() == 1 && proj.data.nrow == 1 && proj.data.ncol > 1) {
        proj.data.data.transposeInPlace();
    }
    return proj;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<std::vector<Projection>> mne::projections_from_h5io(const H5ioValue& projs)
{
    std::vector<Projection> out;
    if (projs.isNone()) {
        return out;
    }
    if (projs.kind() != H5ioKind::List && projs.kind() != H5ioKind::Tuple) {
        return damaged("h5io info: projs is not a list");
    }
    for (const H5ioValue& element : projs.elements()) {
        auto proj = projection_from_h5io(element);
        if (!proj) {
            return std::unexpected(proj.error());
        }
        out.push_back(*std::move(proj));
    }
    return out;
}

//=============================================================================================================

H5ioValue mne::h5io_from_projections(const std::vector<Projection>& projs)
{
    H5ioValue list = H5ioValue::list();
    for (const Projection& proj : projs) {
        H5ioValue data = H5ioValue::dict();
        data.insert("col_names", string_list(proj.data.col_names));
        data.insert("data", H5ioValue::matrix(proj.data.data));
        data.insert("ncol", H5ioValue::integer(proj.data.ncol));
        data.insert("nrow", H5ioValue::integer(proj.data.nrow));
        data.insert("row_names", proj.data.row_names.empty() ? H5ioValue::none() : string_list(proj.data.row_names));
        H5ioValue dict = H5ioValue::dict();
        dict.insert("active", H5ioValue::boolean(proj.active));
        dict.insert("data", std::move(data));
        dict.insert("desc", H5ioValue::string(proj.desc));
        dict.insert("explained_var", H5ioValue::none());
        dict.insert("kind", H5ioValue::integer(proj.kind));
        list.append(std::move(dict));
    }
    return list;
}

//=============================================================================================================

Expected<Info> mne::info_from_h5io(const H5ioValue& dict)
{
    if (dict.kind() != H5ioKind::Dict) {
        return damaged("h5io info: the info is not a dict");
    }
    const H5ioValue* chs = member(dict, "chs");
    const H5ioValue* sfreq = member(dict, "sfreq");
    if (chs == nullptr || sfreq == nullptr || chs->kind() != H5ioKind::List) {
        return damaged("h5io info: the info has no sfreq or chs");
    }
    Info info;
    info.sfreq = static_cast<float>(sfreq->toDouble());
    for (const H5ioValue& ch : chs->elements()) {
        if (ch.kind() != H5ioKind::Dict) {
            return damaged("h5io info: a channel is not a dict");
        }
        info.chs.push_back(channel_from_h5io(ch));
        info.ch_names.push_back(info.chs.back().ch_name);
    }
    info.nchan = static_cast<std::int32_t>(info.chs.size());
    info.bads = strings_of(member(dict, "bads"));
    info.highpass = static_cast<float>(number_of(dict, "highpass", 0.0));
    info.lowpass = static_cast<float>(number_of(dict, "lowpass", info.sfreq / 2.0));
    info.linefreq = static_cast<float>(number_of(dict, "line_freq", -1.0));
    info.description = text_of(dict, "description");
    info.experimenter = text_of(dict, "experimenter");
    info.proj_name = text_of(dict, "proj_name");
    info.proj_id = static_cast<int>(integer_of(dict, "proj_id", -1));
    info.xplotter_layout = text_of(dict, "xplotter_layout");
    info.utc_offset = text_of(dict, "utc_offset");
    info.custom_ref_applied = static_cast<std::int32_t>(integer_of(dict, "custom_ref_applied", FIFFV_MNE_CUSTOM_REF_OFF));
    if (const H5ioValue* date = member(dict, "meas_date")) {
        std::int64_t secs = 0;
        std::int32_t usecs = 0;
        if (date->kind() == H5ioKind::Datetime && parse_isoformat(date->text(), secs, usecs)) {
            info.meas_date[0] = static_cast<std::int32_t>(secs);
            info.meas_date[1] = usecs;
        }
    }
    for (auto [key, target] : {std::pair<std::string_view, Transform*>{"dev_head_t", &info.dev_head_t}, {"ctf_head_t", &info.ctf_head_t}, {"dev_ctf_t", &info.dev_ctf_t}}) {
        if (const H5ioValue* t = member(dict, key)) {
            auto transform = transform_from_h5io(*t);
            if (!transform) {
                return std::unexpected(transform.error());
            }
            *target = *std::move(transform);
        }
    }
    if (const H5ioValue* dig = member(dict, "dig")) {
        for (const H5ioValue& point : dig->elements()) {
            DigPoint p;
            p.kind = static_cast<std::int32_t>(integer_of(point, "kind", 0));
            p.ident = static_cast<std::int32_t>(integer_of(point, "ident", 0));
            p.coord_frame = static_cast<std::int32_t>(integer_of(point, "coord_frame", FIFFV_COORD_UNKNOWN));
            const std::vector<double> r = floats_of(point, "r");
            if (r.size() != 3) {
                return damaged("h5io info: a digitization point has no position");
            }
            for (int i = 0; i < 3; ++i) {
                p.r[i] = static_cast<float>(r[static_cast<std::size_t>(i)]);
            }
            info.dig.push_back(p);
        }
    }
    if (const H5ioValue* projs = member(dict, "projs")) {
        auto list = projections_from_h5io(*projs);
        if (!list) {
            return std::unexpected(list.error());
        }
        info.projs = *std::move(list);
    }
    return info;
}

//=============================================================================================================

H5ioValue mne::h5io_from_info(const Info& info, double sfreq)
{
    H5ioValue dict = H5ioValue::dict();
    dict.insert("acq_pars", text_or_none(info.acq_pars));
    dict.insert("acq_stim", text_or_none(info.acq_stim));
    dict.insert("bads", string_list(info.bads));
    StringList names;
    H5ioValue chs = H5ioValue::list();
    for (const ChannelInfo& ch : info.chs) {
        names.push_back(ch.ch_name);
        chs.append(h5io_from_channel(ch));
    }
    dict.insert("ch_names", string_list(names));
    dict.insert("chs", std::move(chs));
    dict.insert("comps", H5ioValue::list());
    dict.insert("ctf_head_t", h5io_from_transform(info.ctf_head_t));
    dict.insert("custom_ref_applied", H5ioValue::integer(info.custom_ref_applied));
    dict.insert("description", text_or_none(info.description));
    dict.insert("dev_ctf_t", h5io_from_transform(info.dev_ctf_t));
    dict.insert("dev_head_t", h5io_from_transform(info.dev_head_t));
    dict.insert("device_info", H5ioValue::none());
    if (info.dig.empty()) {
        dict.insert("dig", H5ioValue::none());
    } else {
        H5ioValue dig = H5ioValue::list();
        for (const DigPoint& p : info.dig) {
            H5ioValue point = H5ioValue::dict();
            point.insert("coord_frame", H5ioValue::integer(p.coord_frame));
            point.insert("ident", H5ioValue::integer(p.ident));
            point.insert("kind", H5ioValue::integer(p.kind));
            point.insert("r", H5ioValue::vector(Eigen::Vector3d(p.r[0], p.r[1], p.r[2])));
            dig.append(std::move(point));
        }
        dict.insert("dig", std::move(dig));
    }
    dict.insert("events", H5ioValue::list());
    dict.insert("experimenter", text_or_none(info.experimenter));
    dict.insert("file_id", H5ioValue::none());
    dict.insert("gantry_angle", H5ioValue::none());
    dict.insert("helium_info", H5ioValue::none());
    dict.insert("highpass", H5ioValue::real(info.highpass < 0.0f ? 0.0 : static_cast<double>(info.highpass)));
    dict.insert("hpi_meas", H5ioValue::list());
    dict.insert("hpi_results", H5ioValue::list());
    dict.insert("hpi_subsystem", H5ioValue::none());
    dict.insert("kit_system_id", H5ioValue::none());
    dict.insert("line_freq", info.linefreq > 0.0f ? H5ioValue::real(info.linefreq) : H5ioValue::none());
    dict.insert("lowpass", H5ioValue::real(info.lowpass < 0.0f ? info.sfreq / 2.0 : static_cast<double>(info.lowpass)));
    dict.insert("meas_date", info.meas_date[0] < 0 ? H5ioValue::none() : H5ioValue::datetime(isoformat(info.meas_date[0], info.meas_date[1])));
    dict.insert("meas_id", H5ioValue::none());
    dict.insert("nchan", H5ioValue::integer(static_cast<std::int64_t>(info.chs.size())));
    dict.insert("proc_history", H5ioValue::list());
    dict.insert("proj_id", info.proj_id < 0 ? H5ioValue::none() : H5ioValue::integer(info.proj_id));
    dict.insert("proj_name", text_or_none(info.proj_name));
    dict.insert("projs", h5io_from_projections(info.projs));
    dict.insert("sfreq", H5ioValue::real(sfreq > 0.0 && static_cast<float>(sfreq) == info.sfreq ? sfreq : static_cast<double>(info.sfreq)));
    dict.insert("subject_info", H5ioValue::none());
    dict.insert("utc_offset", text_or_none(info.utc_offset));
    dict.insert("xplotter_layout", text_or_none(info.xplotter_layout));
    return dict;
}

//=============================================================================================================

Expected<Covariance> mne::covariance_from_h5io(const H5ioValue& dict)
{
    if (dict.kind() != H5ioKind::Dict) {
        return damaged("h5io covariance: not a dict");
    }
    const H5ioValue* data = member(dict, "data");
    if (data == nullptr || data->kind() != H5ioKind::Array) {
        return damaged("h5io covariance: no data");
    }
    auto matrix = data->toMatrix();
    if (!matrix) {
        return std::unexpected(matrix.error());
    }
    Covariance cov;
    cov.kind = static_cast<std::int32_t>(integer_of(dict, "kind", FIFFV_MNE_NOISE_COV));
    const H5ioValue* diag = member(dict, "diag");
    cov.diag = diag != nullptr && diag->toBool();
    cov.names = strings_of(member(dict, "names"));
    cov.bads = strings_of(member(dict, "bads"));
    cov.nfree = static_cast<std::int32_t>(integer_of(dict, "nfree", 1));
    // A diagonal covariance keeps its variances as one column, as the FIFF reader does
    cov.data = *std::move(matrix);
    cov.dim = static_cast<std::int32_t>(cov.data.rows());
    cov.method = text_of(dict, "method");
    if (const H5ioValue* loglik = member(dict, "loglik")) {
        cov.loglik = loglik->toDouble();
    }
    if (const H5ioValue* eig = member(dict, "eig"); eig != nullptr && eig->kind() == H5ioKind::Array) {
        cov.eig = eig->toVector().value_or(Eigen::VectorXd());
    }
    if (const H5ioValue* eigvec = member(dict, "eigvec"); eigvec != nullptr && eigvec->kind() == H5ioKind::Array) {
        cov.eigvec = eigvec->toMatrix().value_or(Eigen::MatrixXd());
    }
    if (const H5ioValue* projs = member(dict, "projs")) {
        auto list = projections_from_h5io(*projs);
        if (!list) {
            return std::unexpected(list.error());
        }
        cov.projs = *std::move(list);
    }
    return cov;
}

//=============================================================================================================

H5ioValue mne::h5io_from_covariance(const Covariance& cov)
{
    H5ioValue dict = H5ioValue::dict();
    dict.insert("bads", string_list(cov.bads));
    const bool diagonal = cov.diag && cov.data.cols() == 1;
    dict.insert("data", diagonal ? H5ioValue::vector(cov.data.col(0)) : H5ioValue::matrix(cov.data));
    dict.insert("diag", H5ioValue::boolean(diagonal));
    dict.insert("dim", H5ioValue::integer(cov.data.rows()));
    dict.insert("eig", cov.eig.size() > 0 ? H5ioValue::vector(cov.eig) : H5ioValue::none());
    dict.insert("eigvec", cov.eigvec.size() > 0 ? H5ioValue::matrix(cov.eigvec) : H5ioValue::none());
    dict.insert("kind", H5ioValue::integer(cov.kind));
    if (!cov.method.empty()) {
        dict.insert("method", H5ioValue::string(cov.method));
    }
    if (cov.loglik) {
        dict.insert("loglik", H5ioValue::real(*cov.loglik));
    }
    dict.insert("names", string_list(cov.names));
    dict.insert("nfree", H5ioValue::integer(cov.nfree));
    dict.insert("projs", h5io_from_projections(cov.projs));
    return dict;
}
