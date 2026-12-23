//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_display_buffer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Implementation of RawDisplayBuffer.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "raw_display_buffer.h"
#include <mne/dsp/sphara.h>
#include <mne/base/log.h>
#include <mne/base/thread_pool.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/info.h>
#include <mne/math/matrix_io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATIC FUNCTIONS
//=============================================================================================================

namespace
{

VectorXi rows_where(const std::vector<ChannelInfo>& chs, bool (*pick)(const ChannelInfo&))
{
    std::vector<int> rows;
    rows.reserve(chs.size());
    for (int r = 0; r < std::ssize(chs); ++r) {
        if (pick(chs[static_cast<std::size_t>(r)])) {
            rows.push_back(r);
        }
    }
    return Map<const VectorXi>(rows.data(), static_cast<Index>(rows.size()));
}

// Calls fn(column, offset, length) for each piece of [start, start + length) wrapped into [0, size).
template<typename Fn>
void for_wrapped(int start, int length, int size, Fn fn)
{
    if (size <= 0) {
        return;
    }
    start = ((start % size) + size) % size;
    for (int done = 0; done < length;) {
        const int piece = std::min(length - done, size - start);
        fn(start, done, piece);
        done += piece;
        start = 0;
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void RawDisplayBuffer::set_info(std::shared_ptr<const Info> info)
{
    m_info = std::move(info);
    const int channels = m_info ? static_cast<int>(m_info->chs.size()) : 0;

    m_correction.reset(channels);
    m_sphara = Eigen::SparseMatrix<double>(channels, channels);
    m_sphara.setIdentity();
    m_overlap = MatrixXd::Zero(channels, m_maxFilterLength);

    if (!m_info) {
        m_filteredRows.clear();
        return;
    }

    update_compensator(0);
    set_filter_channel_type(m_filterChannelType);

    m_indicesVVGrad = rows_where(m_info->chs, [](const ChannelInfo& ch) { return ch.chpos.coil_type == FIFFV_COIL_VV_PLANAR_T1; });
    m_indicesVVMag = rows_where(m_info->chs, [](const ChannelInfo& ch) { return ch.chpos.coil_type == FIFFV_COIL_VV_MAG_T3; });
    m_indicesBabyMEGInner = rows_where(m_info->chs, [](const ChannelInfo& ch) { return ch.chpos.coil_type == FIFFV_COIL_BABY_MAG; });
    m_indicesEEG = rows_where(m_info->chs, [](const ChannelInfo& ch) { return ch.kind == FIFFV_EEG_CH; });
}

//=============================================================================================================

void RawDisplayBuffer::update_projection()
{
    if (m_info) {
        m_correction.update_projection(*m_info);
    }
}

//=============================================================================================================

void RawDisplayBuffer::update_compensator(int to)
{
    if (m_info) {
        m_correction.update_compensator(*m_info, to);
    }
}

//=============================================================================================================

void RawDisplayBuffer::load_sphara_bases(const std::string& directory)
{
    static_assert(!MatrixXd::IsRowMajor);
    for (const auto& [file, basis] : {std::pair{"/Vectorview_SPHARA_InvEuclidean_Grad.txt", &m_spharaVVGrad},
                                      std::pair{"/Vectorview_SPHARA_InvEuclidean_Mag.txt", &m_spharaVVMag},
                                      std::pair{"/BabyMEG_SPHARA_InvEuclidean_Inner.txt", &m_spharaBabyMEGInner},
                                      std::pair{"/Current_SPHARA_EEG.txt", &m_spharaEEG}}) {
        mne::Matrix<double> parsed;
        if (read_matrix(parsed, directory + file)) {
            *basis = Map<const MatrixXd>(parsed.data_handle(), static_cast<Index>(parsed.extent(0)), static_cast<Index>(parsed.extent(1)));
        }
    }

    Log::debug("RawDisplayBuffer::load_sphara_bases - VectorView mag {}x{}, grad {}x{}, BabyMEG inner {}x{}, EEG {}x{}",
               m_spharaVVMag.rows(), m_spharaVVMag.cols(), m_spharaVVGrad.rows(), m_spharaVVGrad.cols(),
               m_spharaBabyMEGInner.rows(), m_spharaBabyMEGInner.cols(), m_spharaEEG.rows(), m_spharaEEG.cols());
}

//=============================================================================================================

void RawDisplayBuffer::update_sphara_options(const std::string& system, int first, int second)
{
    if (!m_info) {
        return;
    }

    const auto channels = static_cast<Index>(m_info->chs.size());
    MatrixXd multFirst = MatrixXd::Identity(channels, channels);
    MatrixXd multSecond = MatrixXd::Identity(channels, channels);

    if (system == "VectorView" && m_spharaVVGrad.size() != 0 && m_spharaVVMag.size() != 0) {
        multFirst = make_sphara_projector(m_spharaVVGrad, m_indicesVVGrad, m_info->nchan, first, 1);
        multSecond = make_sphara_projector(m_spharaVVMag, m_indicesVVMag, m_info->nchan, second, 0);
    }

    if (system == "BabyMEG" && m_spharaBabyMEGInner.size() != 0) {
        multFirst = make_sphara_projector(m_spharaBabyMEGInner, m_indicesBabyMEGInner, m_info->nchan, first, 0);
    }

    if (system == "EEG" && m_spharaEEG.size() != 0) {
        multFirst = make_sphara_projector(m_spharaEEG, m_indicesEEG, m_info->nchan, first, 0);
    }

    const Eigen::SparseMatrix<double> sparseFirst = multFirst.sparseView();
    const Eigen::SparseMatrix<double> sparseSecond = multSecond.sparseView();
    m_sphara = sparseFirst * sparseSecond;
}

//=============================================================================================================

bool RawDisplayBuffer::applies_sphara(Index rows) const
{
    return m_spharaActive && m_sphara.cols() > 0 && rows == m_sphara.cols();
}

//=============================================================================================================

void RawDisplayBuffer::set_filters(std::vector<FilterKernel> kernels)
{
    m_kernels = std::move(kernels);

    m_maxFilterLength = 1;
    for (const FilterKernel& kernel : m_kernels) {
        m_maxFilterLength = std::max(m_maxFilterLength, kernel.filter_order());
    }

    m_overlap = MatrixXd::Zero(m_overlap.rows(), m_maxFilterLength);
    m_drawFilterFront = false;
}

//=============================================================================================================

void RawDisplayBuffer::set_filter_channel_type(const std::string& type)
{
    m_filterChannelType = type;
    m_filteredRows.assign(m_info ? m_info->chs.size() : 0, false);
    if (!m_info) {
        return;
    }

    for (std::size_t r = 0; r < m_info->chs.size(); ++r) {
        const ChannelInfo& ch = m_info->chs[r];
        const bool filterable = ch.kind == FIFFV_MEG_CH || ch.kind == FIFFV_EEG_CH || ch.kind == FIFFV_EOG_CH ||
            ch.kind == FIFFV_ECG_CH || ch.kind == FIFFV_EMG_CH;
        m_filteredRows[r] = filterable && (type == "All" || ch.ch_name.find(type) != std::string::npos);
    }
}

//=============================================================================================================

void RawDisplayBuffer::clear_filter_state()
{
    m_overlap.setZero();
}

//=============================================================================================================

void RawDisplayBuffer::set_trigger_detection(bool active, int channel, double threshold)
{
    m_triggerActive = active;
    m_triggerChannel = channel;
    m_triggerThreshold = threshold;
}

//=============================================================================================================

RawDisplayBuffer::Corrected RawDisplayBuffer::correct(const MatrixXd& block) const
{
    Corrected result;
    result.data = m_correction.apply(block);
    if (m_triggerActive) {
        result.triggers = detect_trigger_flanks_max(block, m_triggerChannel, 0, m_triggerThreshold, true, 500);
    }
    return result;
}

//=============================================================================================================

std::optional<RawDisplayBuffer::Filtered> RawDisplayBuffer::filter(const MatrixXd& corrected)
{
    if (corrected.cols() < m_maxFilterLength) {
        return std::nullopt;
    }

    Filtered result;
    result.data = corrected;
    result.zero_columns = m_drawFilterFront ? 0 : m_maxFilterLength;
    for (int r = 0; r < corrected.rows(); ++r) {
        const bool filtered = r < std::ssize(m_filteredRows) && m_filteredRows[static_cast<std::size_t>(r)];
        (filtered ? result.filtered_rows : result.passthrough_rows).push_back(r);
    }

    // Every row filters with its own copy of the kernels, since the FFT filter is not const.
    std::vector<RowVectorXd> rows(result.filtered_rows.size());
    ThreadPool::global().parallel_for(0, rows.size(), [&](std::size_t i) {
        rows[i] = corrected.row(result.filtered_rows[i]);
        std::vector<FilterKernel> kernels = m_kernels;
        for (FilterKernel& kernel : kernels) {
            // FFT convolution with the overhead kept, so the overlap carries into the next block.
            kernel.apply_fft_filter(rows[i], true);
        }
    });

    const Index cols = corrected.cols();
    if (m_overlap.rows() < corrected.rows()) {
        m_overlap.conservativeResize(corrected.rows(), m_maxFilterLength);
    }

    for (std::size_t i = 0; i < rows.size(); ++i) {
        const int row = result.filtered_rows[i];
        RowVectorXd& data = rows[i];

        if (m_drawFilterFront) {
            data.head(m_maxFilterLength) += m_overlap.row(row);
        } else {
            data.head(m_maxFilterLength).setZero();
        }

        result.data.row(row) = data.head(cols);
        m_overlap.row(row) = data.tail(m_maxFilterLength);
    }

    m_drawFilterFront = true;
    return result;
}

//=============================================================================================================

void RawDisplayBuffer::write_filtered(const Filtered& filtered, Ref<RingMatrix> ring, int block_start) const
{
    const int width = static_cast<int>(ring.cols());
    const int cols = static_cast<int>(filtered.data.cols());

    // Filter output sample k of this block belongs filter_delay() samples before the block start.
    for_wrapped(block_start - filter_delay(), cols, width, [&](int column, int offset, int length) {
        for (int row : filtered.filtered_rows) {
            ring.row(row).segment(column, length) = filtered.data.row(row).segment(offset, length);
        }
    });

    // Channels that are not filtered show the unfiltered block at its own position.
    for_wrapped(block_start, cols, width, [&](int column, int offset, int length) {
        for (int row : filtered.passthrough_rows) {
            ring.row(row).segment(column, length) = filtered.data.row(row).segment(offset, length);
        }
    });
}

//=============================================================================================================

void RawDisplayBuffer::apply_sphara(Ref<RingMatrix> ring, int start, int length) const
{
    for_wrapped(start, length, static_cast<int>(ring.cols()), [&](int column, int, int count) {
        ring.middleCols(column, count) = m_sphara * ring.middleCols(column, count);
    });
}
