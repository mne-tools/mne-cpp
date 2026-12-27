//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_reader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     May 2026
 * @brief    Definition of the RawReaderSource class, open_raw() and read_raw().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "raw_reader.h"
#include "bci2000/bci2000_reader.h"
#include "brainvision/brainvision_reader.h"
#include "edf/edf_reader.h"
#include "eeglab/eeglab_reader.h"
#include "fiff/fiff_raw_io.h"
#include "mef/mef_reader.h"
#include "snirf/snirf_reader.h"
#include "xdf/xdf_reader.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RawReaderSource::RawReaderSource(std::unique_ptr<RawReader> reader)
: m_reader(std::move(reader))
{
}

//=============================================================================================================

bool RawReaderSource::read_segment(const Raw& raw,
                                   MatrixXd& data,
                                   MatrixXd& times,
                                   Eigen::SparseMatrix<double>& multSegment,
                                   std::int32_t from,
                                   std::int32_t to,
                                   const RowVectorXi& sel,
                                   bool /*do_debug*/) const
{
    if (from == -1) {
        from = raw.first_samp;
    }
    if (to == -1) {
        to = raw.last_samp;
    }
    from = std::max(from, raw.first_samp);
    to = std::min(to, raw.last_samp);
    if (from > to) {
        mne::Log::warning("No data in this range");
        return false;
    }
    const Index nchan = raw.info.nchan;
    for (Index i = 0; i < sel.size(); ++i) {
        if (sel[i] < 0 || sel[i] >= nchan) {
            mne::Log::warning("Channel {} is not in the data", sel[i]);
            return false;
        }
    }
    const MatrixXd physical = m_reader->read_raw_segment_double(from - raw.first_samp, to - raw.first_samp + 1);
    if (physical.rows() != nchan || physical.cols() != to - from + 1) {
        mne::Log::warning("Cannot read samples {} to {} of {}", from, to, raw.info.filename);
        return false;
    }

    const bool hasProj = raw.proj.size() != 0;
    const bool hasComp = raw.comp.kind != -1;
    MatrixXd mult;
    if (hasProj && hasComp) {
        mult = raw.proj * raw.comp.data.data;
    } else if (hasProj) {
        mult = raw.proj;
    } else if (hasComp) {
        mult = raw.comp.data.data;
    }
    if (mult.size() != 0 && sel.size() != 0) {
        MatrixXd picked(sel.size(), nchan);
        for (Index i = 0; i < sel.size(); ++i) {
            picked.row(i) = mult.row(sel[i]);
        }
        mult = std::move(picked);
    }

    if (mult.size() != 0) {
        data = mult * physical;
        multSegment = mult.sparseView();
    } else {
        if (sel.size() == 0) {
            data = physical;
        } else {
            data.resize(sel.size(), physical.cols());
            for (Index i = 0; i < sel.size(); ++i) {
                data.row(i) = physical.row(sel[i]);
            }
        }
        multSegment.resize(data.rows(), data.rows());
        multSegment.setIdentity();
    }

    times = MatrixXd(1, to - from + 1);
    for (Index i = 0; i < times.cols(); ++i) {
        times(0, i) = static_cast<float>(from + i) / raw.info.sfreq;
    }
    return true;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<Raw> mne::open_raw(std::unique_ptr<RawReader> reader, const std::filesystem::path& path)
{
    const std::string name = mne::utf8_from_path(path);
    std::error_code ec;
    if (!reader || !std::filesystem::is_regular_file(path, ec)) {
        return mne::fail(mne::ErrorCode::Io, "cannot open {}", name);
    }
    if (!reader->open(path)) {
        return mne::fail(mne::ErrorCode::Format, "cannot read {} as {}", name, reader->format_name());
    }
    Raw raw = reader->to_raw();
    if (raw.info.filename.empty()) {
        raw.info.filename = name;
    }
    raw.source = std::make_unique<RawReaderSource>(std::move(reader));
    return raw;
}

//=============================================================================================================

mne::Expected<mne::Raw> mne::read_raw(const std::filesystem::path& path)
{
    // a directory (a MEF 3 session) may be named with a trailing separator
    const std::filesystem::path named = path.has_filename() ? path : path.parent_path();
    const std::string extension = mne::utf8_from_path(named.extension());
    if (mne::iequals(extension, ".fif")) {
        return mne::read_raw_fif(path);
    }
    if (mne::iequals(extension, ".edf")) {
        return mne::read_raw_edf(path);
    }
    if (mne::iequals(extension, ".bdf")) {
        return mne::read_raw_bdf(path);
    }
    if (mne::iequals(extension, ".vhdr") || mne::iequals(extension, ".ahdr")) {
        return mne::read_raw_brainvision(path);
    }
    if (mne::iequals(extension, ".dat")) {
        return mne::read_raw_bci2k(path);
    }
    if (mne::iequals(extension, ".set")) {
        return mne::read_raw_eeglab(path);
    }
    if (mne::iequals(extension, ".snirf")) {
        return mne::read_raw_snirf(path);
    }
    if (mne::iequals(extension, ".mefd")) {
        return mne::read_raw_mef(path);
    }
    if (mne::iequals(extension, ".xdf")) {
        return mne::read_raw_xdf(path);
    }
    return mne::fail(mne::ErrorCode::Format, "the format of {} is not supported (.fif, .edf, .bdf, .vhdr, .ahdr, .dat, .set, .snirf, .mefd, .xdf)", mne::utf8_from_path(path));
}
