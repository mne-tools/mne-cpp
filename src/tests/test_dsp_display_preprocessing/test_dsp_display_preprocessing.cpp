//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_display_preprocessing.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Qt-free equivalence tests of the viewer display pre-processing in mne_dsp.
 *
 * The raw and evoked viewer models used to compute SSP, CTF compensation, SPHARA, overlap-add filtering and
 * trigger detection themselves. That code now lives in DisplayCorrection and RawDisplayBuffer. This test keeps a
 * Qt-free copy of the former model code (namespace legacy) and runs it and the new classes on the same input,
 * so the display output is proven to be unchanged.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/nodes/display_correction.h>
#include <mne/dsp/trigger_edge.h>
#include <mne/engine/nodes/raw_display_buffer.h>
#include <mne/dsp/sphara.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/compensation.h>
#include <mne/core/info.h>
#include <mne/core/projection.h>
#include <mne/math/matrix_io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/QR>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

using RingMatrix = RawDisplayBuffer::RingMatrix;

constexpr const char* kSpharaDir = "test_dsp_display_preprocessing_sphara";
constexpr int kChannels = 9;
constexpr int kTriggerRow = 8;
constexpr int kRingWidth = 150;

// Block sizes that wrap the ring several times, with one block shorter than the kernels.
constexpr std::array<int, 12> kBlockSizes = {40, 64, 37, 70, 20, 64, 64, 50, 33, 64, 81, 64};

//=============================================================================================================
// Measurement setup
//=============================================================================================================

ChannelInfo channel(const std::string& name, int kind, int coil, int unit)
{
    ChannelInfo ch;
    ch.ch_name = name;
    ch.kind = kind;
    ch.chpos.coil_type = coil;
    ch.unit = unit;
    ch.range = 1.0f;
    ch.cal = 1.0f;
    return ch;
}

// Four EEG channels, two gradiometers, two reference magnetometers and a stimulus channel.
std::shared_ptr<Info> makeInfo(const std::vector<std::string>& bads = {})
{
    auto info = std::make_shared<Info>();
    info->sfreq = 100.0;
    info->chs = {
        channel("EEG001", FIFFV_EEG_CH, FIFFV_COIL_EEG, FIFF_UNIT_V),
        channel("EEG002", FIFFV_EEG_CH, FIFFV_COIL_EEG, FIFF_UNIT_V),
        channel("EEG003", FIFFV_EEG_CH, FIFFV_COIL_EEG, FIFF_UNIT_V),
        channel("EEG004", FIFFV_EEG_CH, FIFFV_COIL_EEG, FIFF_UNIT_V),
        channel("MEG0111", FIFFV_MEG_CH, FIFFV_COIL_VV_PLANAR_T1, FIFF_UNIT_T_M),
        channel("MEG0112", FIFFV_MEG_CH, FIFFV_COIL_VV_PLANAR_T1, FIFF_UNIT_T_M),
        channel("REF001", FIFFV_REF_MEG_CH, FIFFV_COIL_NONE, FIFF_UNIT_T),
        channel("REF002", FIFFV_REF_MEG_CH, FIFFV_COIL_NONE, FIFF_UNIT_T),
        channel("STI014", FIFFV_STIM_CH, FIFFV_COIL_NONE, FIFF_UNIT_NONE),
    };
    info->ch_names.reserve(info->chs.size());
    for (const ChannelInfo& ch : info->chs) {
        info->ch_names.push_back(ch.ch_name);
    }
    info->nchan = static_cast<int>(info->chs.size());
    info->bads = bads;

    // Grade 1 compensation of the gradiometers from the reference magnetometers.
    Compensation comp;
    comp.kind = 1;
    comp.ctfkind = 1;
    comp.save_calibrated = false;
    const StringList rows = {"MEG0111", "MEG0112"};
    const StringList cols = {"REF001", "REF002"};
    const MatrixXd weights = (MatrixXd(2, 2) << 0.3, -0.2, 0.1, 0.4).finished();
    comp.data = NamedMatrix(2, 2, rows, cols, weights);
    info->comps.push_back(comp);
    return info;
}

// Average reference over the four EEG channels.
Projection averageReference(bool active)
{
    StringList rows;
    StringList cols = {"EEG001", "EEG002", "EEG003", "EEG004"};
    MatrixXd vec = RowVector4d::Constant(0.5);
    NamedMatrix data(1, 4, rows, cols, vec);
    return Projection(FIFFV_PROJ_ITEM_EEG_AVREF, active, "Average EEG reference", data);
}

// A gradiometer projector.
Projection gradientProjector(bool active)
{
    StringList rows;
    StringList cols = {"MEG0111", "MEG0112"};
    MatrixXd vec = RowVector2d(0.6, 0.8);
    NamedMatrix data(1, 2, rows, cols, vec);
    return Projection(FIFFV_PROJ_ITEM_FIELD, active, "Gradiometer field", data);
}

// Smooth data with a pulse train on the stimulus channel; @p first is the stream sample of column 0.
MatrixXd block(int channels, int samples, int first)
{
    MatrixXd data(channels, samples);
    for (int c = 0; c < channels; ++c) {
        for (int t = 0; t < samples; ++t) {
            const double s = static_cast<double>(first + t);
            data(c, t) = std::sin(0.17 * s + 0.7 * c) + 0.3 * std::cos(0.05 * s * (c + 1)) + 0.05 * c;
        }
    }
    if (kTriggerRow < channels) {
        for (int t = 0; t < samples; ++t) {
            data(kTriggerRow, t) = ((first + t) % 47) < 4 ? 5.0 : 0.0;
        }
    }
    return data;
}

FilterKernel lowPass(int order)
{
    return FilterKernel("lp", 0, order, 0.2, 0.0, 0.05, 100.0, 0);
}

FilterKernel highPass(int order)
{
    return FilterKernel("hp", 1, order, 0.05, 0.0, 0.05, 100.0, 0);
}

// Writes an orthonormal EEG SPHARA basis to the test directory; the other systems have none.
void writeSpharaBases()
{
    std::filesystem::create_directories(kSpharaDir);
    MatrixXd random(4, 4);
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            random(r, c) = std::sin(1.3 * r + 0.7 * c + 0.1) + (r == c ? 2.0 : 0.0);
        }
    }
    const MatrixXd basis = HouseholderQR<MatrixXd>(random).householderQ();
    CHECK(write_matrix(MatrixView<const double>(basis.data(), basis.rows(), basis.cols()), std::filesystem::path(kSpharaDir) / "Current_SPHARA_EEG.txt"));
}

template<typename Fn>
void forWrapped(int start, int length, int size, Fn fn)
{
    start = ((start % size) + size) % size;
    for (int done = 0; done < length;) {
        const int piece = std::min(length - done, size - start);
        fn(start, done, piece);
        done += piece;
        start = 0;
    }
}

//=============================================================================================================
// Display ring: raw and filtered columns written in a sweep, as the real-time raw viewer of 2.x did
//=============================================================================================================

struct Ring
{
    RingMatrix raw;
    RingMatrix filtered;
    int position = 0;
    std::vector<std::pair<int, double>> triggers;

    Ring(int channels, int width)
    : raw(RingMatrix::Zero(channels, width))
    , filtered(RingMatrix::Zero(channels, width))
    {
    }

    template<typename Piece>
    void write(int count, Piece piece)
    {
        forWrapped(position, count, static_cast<int>(raw.cols()), [&](int column, int offset, int length) {
            piece(column, offset, length);
            position = column + length;
        });
    }
};

//=============================================================================================================
// legacy: the former model code, Qt removed
//=============================================================================================================

namespace legacy
{

// The raw view model of mne_scan before the pre-processing moved to mne_dsp.
class RawModel
{
public:
    void set_info(std::shared_ptr<Info> info)
    {
        RowVectorXi sel;
        StringList emptyExclude;
        if (!info->bads.empty()) {
            sel = InfoBase::pick_channels(info->ch_names, info->bads, emptyExclude);
        }
        m_vecBadIdcs = sel;
        m_pInfo = std::move(info);

        const auto n = static_cast<Index>(m_pInfo->chs.size());
        m_matOverlap.conservativeResize(n, m_iMaxFilterLength);
        m_matSparseProjMult = Eigen::SparseMatrix<double>(n, n);
        m_matSparseCompMult = Eigen::SparseMatrix<double>(n, n);
        m_matSparseSpharaMult = Eigen::SparseMatrix<double>(n, n);
        m_matSparseProjCompMult = Eigen::SparseMatrix<double>(n, n);
        m_matSparseProjMult.setIdentity();
        m_matSparseCompMult.setIdentity();
        m_matSparseSpharaMult.setIdentity();
        m_matSparseProjCompMult.setIdentity();

        update_compensator(0);
        set_filter_channel_type(m_sFilterChannelType);
        init_sphara();
    }

    void init_sphara()
    {
        const std::string dir = std::string(kSpharaDir) + "/";
        read_matrix(m_matSpharaVVGradLoaded, dir + "Vectorview_SPHARA_InvEuclidean_Grad.txt");
        read_matrix(m_matSpharaVVMagLoaded, dir + "Vectorview_SPHARA_InvEuclidean_Mag.txt");
        read_matrix(m_matSpharaBabyMEGInnerLoaded, dir + "BabyMEG_SPHARA_InvEuclidean_Inner.txt");
        read_matrix(m_matSpharaEEGLoaded, dir + "Current_SPHARA_EEG.txt");

        m_vecIndicesFirstVV.resize(0);
        m_vecIndicesSecondVV.resize(0);
        m_vecIndicesFirstBabyMEG.resize(0);
        m_vecIndicesFirstEEG.resize(0);
        for (int r = 0; r < std::ssize(m_pInfo->chs); ++r) {
            const ChannelInfo& ch = m_pInfo->chs.at(static_cast<std::size_t>(r));
            if (ch.chpos.coil_type == 3012) {
                m_vecIndicesFirstVV.conservativeResize(m_vecIndicesFirstVV.rows() + 1);
                m_vecIndicesFirstVV(m_vecIndicesFirstVV.rows() - 1) = r;
            }
            if (ch.chpos.coil_type == 3024) {
                m_vecIndicesSecondVV.conservativeResize(m_vecIndicesSecondVV.rows() + 1);
                m_vecIndicesSecondVV(m_vecIndicesSecondVV.rows() - 1) = r;
            }
            if (ch.chpos.coil_type == 7002) {
                m_vecIndicesFirstBabyMEG.conservativeResize(m_vecIndicesFirstBabyMEG.rows() + 1);
                m_vecIndicesFirstBabyMEG(m_vecIndicesFirstBabyMEG.rows() - 1) = r;
            }
            if (ch.kind == FIFFV_EEG_CH) {
                m_vecIndicesFirstEEG.conservativeResize(m_vecIndicesFirstEEG.rows() + 1);
                m_vecIndicesFirstEEG(m_vecIndicesFirstEEG.rows() - 1) = r;
            }
        }
        update_sphara_options("BabyMEG", 270, 105);
    }

    void update_projection(const std::vector<Projection>& projs)
    {
        m_bProjActivated = false;
        m_pInfo->projs = projs;
        for (const Projection& proj : m_pInfo->projs) {
            if (proj.active) {
                m_bProjActivated = true;
                break;
            }
        }
        m_pInfo->make_projector(m_matProj);
        for (Index j = 0; j < m_vecBadIdcs.cols(); ++j) {
            m_matProj.col(m_vecBadIdcs[j]).setZero();
        }
        m_matSparseProjMult = m_matProj.sparseView();
        m_matSparseProjCompMult = m_matSparseProjMult * m_matSparseCompMult;
    }

    void update_compensator(int to)
    {
        m_bCompActivated = to != 0;
        Compensation newComp;
        m_pInfo->make_compensator(0, to, newComp);
        m_matComp = newComp.data.data;
        m_matSparseCompMult = m_matComp.sparseView();
        m_matSparseProjCompMult = m_matSparseProjMult * m_matSparseCompMult;
    }

    void set_sphara_active(bool state)
    {
        m_bSpharaActivated = state;
    }

    void update_sphara_options(const std::string& system, int first, int second)
    {
        const auto n = static_cast<Index>(m_pInfo->chs.size());
        MatrixXd multFirst = MatrixXd::Identity(n, n);
        MatrixXd multSecond = MatrixXd::Identity(n, n);
        if (system == "VectorView" && m_matSpharaVVGradLoaded.size() != 0 && m_matSpharaVVMagLoaded.size() != 0) {
            const Eigen::Map<const MatrixXd> grad(m_matSpharaVVGradLoaded.data_handle(), m_matSpharaVVGradLoaded.extent(0), m_matSpharaVVGradLoaded.extent(1));
            multFirst = make_sphara_projector(grad, m_vecIndicesFirstVV, m_pInfo->nchan, first, 1);
            const Eigen::Map<const MatrixXd> mag(m_matSpharaVVMagLoaded.data_handle(), m_matSpharaVVMagLoaded.extent(0), m_matSpharaVVMagLoaded.extent(1));
            multSecond = make_sphara_projector(mag, m_vecIndicesSecondVV, m_pInfo->nchan, second, 0);
        }
        if (system == "BabyMEG" && m_matSpharaBabyMEGInnerLoaded.size() != 0) {
            const Eigen::Map<const MatrixXd> inner(m_matSpharaBabyMEGInnerLoaded.data_handle(), m_matSpharaBabyMEGInnerLoaded.extent(0), m_matSpharaBabyMEGInnerLoaded.extent(1));
            multFirst = make_sphara_projector(inner, m_vecIndicesFirstBabyMEG, m_pInfo->nchan, first, 0);
        }
        if (system == "EEG" && m_matSpharaEEGLoaded.size() != 0) {
            const Eigen::Map<const MatrixXd> eeg(m_matSpharaEEGLoaded.data_handle(), m_matSpharaEEGLoaded.extent(0), m_matSpharaEEGLoaded.extent(1));
            multFirst = make_sphara_projector(eeg, m_vecIndicesFirstEEG, m_pInfo->nchan, first, 0);
        }
        const Eigen::SparseMatrix<double> sparseFirst = multFirst.sparseView();
        const Eigen::SparseMatrix<double> sparseSecond = multSecond.sparseView();
        m_matSparseSpharaMult = sparseFirst * sparseSecond;
    }

    void set_filters(const std::vector<FilterKernel>& filterData)
    {
        m_filterKernel = filterData;
        m_iMaxFilterLength = 1;
        for (const FilterKernel& kernel : filterData) {
            m_iMaxFilterLength = std::max(m_iMaxFilterLength, kernel.filter_order());
        }
        m_matOverlap.conservativeResize(static_cast<Index>(m_pInfo->chs.size()), m_iMaxFilterLength);
        m_matOverlap.setZero();
        m_bDrawFilterFront = false;
    }

    void set_filter_active(bool state)
    {
        m_bPerformFiltering = state;
    }

    void set_filter_channel_type(const std::string& channelType)
    {
        m_sFilterChannelType = channelType;
        m_filterChannelList.clear();
        for (const ChannelInfo& ch : m_pInfo->chs) {
            if (ch.kind == FIFFV_MEG_CH || ch.kind == FIFFV_EEG_CH || ch.kind == FIFFV_EOG_CH || ch.kind == FIFFV_ECG_CH ||
                ch.kind == FIFFV_EMG_CH) {
                if (m_sFilterChannelType == "All" || ch.ch_name.find(m_sFilterChannelType) != std::string::npos) {
                    m_filterChannelList.push_back(ch.ch_name);
                }
            }
        }
    }

    void set_trigger_detection(bool active, int channel, double threshold)
    {
        m_bTriggerDetectionActive = active;
        m_iCurrentTriggerChIndex = channel;
        m_dTriggerThreshold = threshold;
    }

    void clear_filter_state()
    {
        m_matOverlap.setZero();
    }

    void add_data(const MatrixXd& matBlock, Ring& ring)
    {
        RingMatrix& matDataRaw = ring.raw;
        RingMatrix& matDataFiltered = ring.filtered;
        const bool doProj = m_bProjActivated && matDataRaw.cols() > 0 && matDataRaw.rows() == m_matProj.cols();
        const bool doComp = m_bCompActivated && matDataRaw.cols() > 0 && matDataRaw.rows() == m_matComp.cols();
        const bool doSphara =
            m_bSpharaActivated && m_matSparseSpharaMult.cols() > 0 && matDataRaw.rows() == m_matSparseSpharaMult.cols();
        const int iMaxCols = static_cast<int>(matDataRaw.cols());
        const int nCol = static_cast<int>(matBlock.cols());

        MatrixXd matCorrected;
        if (doComp) {
            matCorrected = doProj ? MatrixXd(m_matSparseProjCompMult * matBlock) : MatrixXd(m_matSparseCompMult * matBlock);
        } else {
            matCorrected = doProj ? MatrixXd(m_matSparseProjMult * matBlock) : matBlock;
        }

        std::vector<TriggerEdge> lTriggers;
        if (m_bTriggerDetectionActive) {
            lTriggers = detect_trigger_flanks_max(matBlock, m_iCurrentTriggerChIndex, 0, m_dTriggerThreshold, true, 500);
        }

        ring.write(nCol, [&](int iCol, int iOffset, int iLength) {
            matDataRaw.middleCols(iCol, iLength) = matCorrected.middleCols(iOffset, iLength);
            if (m_filterKernel.empty() || !m_bPerformFiltering) {
                matDataFiltered.middleCols(iCol, iLength).setZero();
                if (doSphara) {
                    matDataRaw.middleCols(iCol, iLength) = m_matSparseSpharaMult * matDataRaw.middleCols(iCol, iLength);
                }
            }
            for (const TriggerEdge& trigger : lTriggers) {
                if (trigger.sample >= iOffset && trigger.sample < iOffset + iLength) {
                    ring.triggers.emplace_back(iCol + trigger.sample - iOffset, trigger.value);
                }
            }
        });

        if (!m_filterKernel.empty() && m_bPerformFiltering) {
            const int iBlockStart = ring.position - nCol;
            filter_data_block(matCorrected, iBlockStart, matDataFiltered);
            if (doSphara) {
                forWrapped(iBlockStart - m_iMaxFilterLength / 2, nCol, iMaxCols, [&](int iCol, int, int iLength) {
                    matDataFiltered.middleCols(iCol, iLength) = m_matSparseSpharaMult * matDataFiltered.middleCols(iCol, iLength);
                });
            }
        }
    }

private:
    void filter_data_block(const MatrixXd& data, int iDataIndex, RingMatrix& matDataFiltered)
    {
        if (data.cols() < m_iMaxFilterLength) {
            return;
        }

        std::vector<std::pair<int, RowVectorXd>> timeData;
        std::vector<int> notFilterChannelIndex;
        timeData.reserve(static_cast<std::size_t>(data.rows()));
        notFilterChannelIndex.reserve(static_cast<std::size_t>(data.rows()));
        for (int i = 0; i < data.rows(); ++i) {
            if (std::ranges::contains(m_filterChannelList, m_pInfo->chs.at(static_cast<std::size_t>(i)).ch_name)) {
                timeData.emplace_back(i, data.row(i));
            } else {
                notFilterChannelIndex.push_back(i);
            }
        }

        const int iMaxCols = static_cast<int>(matDataFiltered.cols());
        const int nCol = static_cast<int>(data.cols());
        const int iFilterDelay = m_iMaxFilterLength / 2;

        for (auto& entry : timeData) {
            std::vector<FilterKernel> kernels = m_filterKernel;
            for (FilterKernel& kernel : kernels) {
                kernel.apply_fft_filter(entry.second, true);
            }
        }

        for (auto& [iRow, tempData] : timeData) {
            if (m_bDrawFilterFront) {
                tempData.head(m_iMaxFilterLength) += m_matOverlap.row(iRow);
                forWrapped(iDataIndex - iFilterDelay, nCol, iMaxCols, [&](int iCol, int iOffset, int iLength) {
                    matDataFiltered.row(iRow).segment(iCol, iLength) = tempData.segment(iOffset, iLength);
                });
            } else {
                forWrapped(iDataIndex - iFilterDelay, m_iMaxFilterLength, iMaxCols, [&](int iCol, int, int iLength) {
                    matDataFiltered.row(iRow).segment(iCol, iLength).setZero();
                });
                forWrapped(iDataIndex - iFilterDelay + m_iMaxFilterLength, nCol - m_iMaxFilterLength, iMaxCols,
                           [&](int iCol, int iOffset, int iLength) {
                               matDataFiltered.row(iRow).segment(iCol, iLength) =
                                   tempData.segment(m_iMaxFilterLength + iOffset, iLength);
                           });
            }
            m_matOverlap.row(iRow) = tempData.tail(m_iMaxFilterLength);
        }

        m_bDrawFilterFront = true;

        forWrapped(iDataIndex, nCol, iMaxCols, [&](int iCol, int iOffset, int iLength) {
            for (int i : notFilterChannelIndex) {
                matDataFiltered.row(i).segment(iCol, iLength) = data.row(i).segment(iOffset, iLength);
            }
        });
    }

    std::shared_ptr<Info> m_pInfo;
    RowVectorXi m_vecBadIdcs;
    bool m_bProjActivated = false;
    bool m_bCompActivated = false;
    bool m_bSpharaActivated = false;
    bool m_bPerformFiltering = false;
    bool m_bDrawFilterFront = true;
    bool m_bTriggerDetectionActive = false;
    int m_iCurrentTriggerChIndex = 0;
    double m_dTriggerThreshold = 0.01;
    int m_iMaxFilterLength = 128;
    std::string m_sFilterChannelType = "MEG";
    std::vector<std::string> m_filterChannelList;
    std::vector<FilterKernel> m_filterKernel;
    MatrixXd m_matProj;
    MatrixXd m_matComp;
    MatrixXd m_matOverlap;
    Eigen::SparseMatrix<double> m_matSparseProjMult;
    Eigen::SparseMatrix<double> m_matSparseCompMult;
    Eigen::SparseMatrix<double> m_matSparseSpharaMult;
    Eigen::SparseMatrix<double> m_matSparseProjCompMult;
    mne::Matrix<double> m_matSpharaVVGradLoaded;
    mne::Matrix<double> m_matSpharaVVMagLoaded;
    mne::Matrix<double> m_matSpharaBabyMEGInnerLoaded;
    mne::Matrix<double> m_matSpharaEEGLoaded;
    VectorXi m_vecIndicesFirstVV;
    VectorXi m_vecIndicesSecondVV;
    VectorXi m_vecIndicesFirstBabyMEG;
    VectorXi m_vecIndicesFirstEEG;
};

// Sparse view as the former EvokedSetModel built it from triplets.
Eigen::SparseMatrix<double> tripletSparse(const MatrixXd& dense)
{
    std::vector<Triplet<double>> triplets;
    triplets.reserve(static_cast<std::size_t>(dense.size()));
    for (Index i = 0; i < dense.rows(); ++i) {
        for (Index k = 0; k < dense.cols(); ++k) {
            if (dense(i, k) != 0) {
                triplets.emplace_back(i, k, dense(i, k));
            }
        }
    }
    Eigen::SparseMatrix<double> sparse(dense.rows(), dense.cols());
    if (!triplets.empty()) {
        sparse.setFromTriplets(triplets.begin(), triplets.end());
    }
    return sparse;
}

// EvokedSetModel before the pre-processing moved to mne_dsp.
class EvokedModel
{
public:
    explicit EvokedModel(const Info& info)
    : m_info(info)
    {
        const auto n = static_cast<Index>(m_info.chs.size());
        m_matSparseProjMult = Eigen::SparseMatrix<double>(n, n);
        m_matSparseCompMult = Eigen::SparseMatrix<double>(n, n);
        m_matSparseProjCompMult = Eigen::SparseMatrix<double>(n, n);
        m_matSparseProjMult.setIdentity();
        m_matSparseCompMult.setIdentity();
        m_matSparseProjCompMult.setIdentity();
        update_projection(m_info.projs);
        update_compensator(0);
    }

    void update_projection(const std::vector<Projection>& projs)
    {
        m_info.projs = projs;
        m_bProjActivated = std::ranges::any_of(projs, [](const Projection& proj) { return proj.active; });
        m_info.make_projector(m_matProj);
        RowVectorXi sel;
        StringList emptyExclude;
        if (!m_info.bads.empty()) {
            sel = InfoBase::pick_channels(m_info.ch_names, m_info.bads, emptyExclude);
        }
        for (Index j = 0; j < sel.cols(); ++j) {
            m_matProj.col(sel[j]).setZero();
        }
        m_matSparseProjMult = tripletSparse(m_matProj);
        m_matSparseProjCompMult = m_matSparseProjMult * m_matSparseCompMult;
    }

    void update_compensator(int to)
    {
        m_bCompActivated = to != 0;
        Compensation newComp;
        m_info.make_compensator(0, to, newComp);
        m_matComp = newComp.data.data;
        m_matSparseCompMult = tripletSparse(m_matComp);
        m_matSparseProjCompMult = m_matSparseProjMult * m_matSparseCompMult;
    }

    MatrixXd apply(const MatrixXd& data) const
    {
        const bool doProj = m_bProjActivated && data.cols() > 0 && data.rows() == m_matProj.cols();
        const bool doComp = m_bCompActivated && data.cols() > 0 && data.rows() == m_matComp.cols();
        if (doComp) {
            return doProj ? MatrixXd(m_matSparseProjCompMult * data) : MatrixXd(m_matSparseCompMult * data);
        }
        return doProj ? MatrixXd(m_matSparseProjMult * data) : data;
    }

private:
    Info m_info;
    bool m_bProjActivated = false;
    bool m_bCompActivated = false;
    MatrixXd m_matProj;
    MatrixXd m_matComp;
    Eigen::SparseMatrix<double> m_matSparseProjMult;
    Eigen::SparseMatrix<double> m_matSparseCompMult;
    Eigen::SparseMatrix<double> m_matSparseProjCompMult;
};

} // namespace legacy

//=============================================================================================================
// current: the sweep of the real-time raw viewer on top of RawDisplayBuffer
//=============================================================================================================

class CurrentRawModel
{
public:
    void set_info(std::shared_ptr<Info> info)
    {
        m_info = std::move(info);
        m_display.set_info(m_info);
        m_display.load_sphara_bases(kSpharaDir);
        m_display.update_sphara_options("BabyMEG", 270, 105);
    }

    void update_projection(const std::vector<Projection>& projs)
    {
        m_info->projs = projs;
        m_display.update_projection();
    }

    void update_compensator(int to)
    {
        m_display.update_compensator(to);
    }

    void set_sphara_active(bool state)
    {
        m_display.set_sphara_active(state);
    }

    void update_sphara_options(const std::string& system, int first, int second)
    {
        m_display.update_sphara_options(system, first, second);
    }

    void set_filters(const std::vector<FilterKernel>& kernels)
    {
        m_display.set_filters(kernels);
    }

    void set_filter_active(bool state)
    {
        m_display.set_filter_active(state);
    }

    void set_filter_channel_type(const std::string& type)
    {
        m_display.set_filter_channel_type(type);
    }

    void set_trigger_detection(bool active, int channel, double threshold)
    {
        m_display.set_trigger_detection(active, channel, threshold);
    }

    void clear_filter_state()
    {
        m_display.clear_filter_state();
    }

    void add_data(const MatrixXd& matBlock, Ring& ring)
    {
        const bool doSphara = m_display.applies_sphara(ring.raw.rows());
        const bool doFilter = m_display.filtering();
        const int nCol = static_cast<int>(matBlock.cols());
        const RawDisplayBuffer::Corrected corrected = m_display.correct(matBlock);

        ring.write(nCol, [&](int iCol, int iOffset, int iLength) {
            ring.raw.middleCols(iCol, iLength) = corrected.data.middleCols(iOffset, iLength);
            if (!doFilter) {
                ring.filtered.middleCols(iCol, iLength).setZero();
                if (doSphara) {
                    m_display.apply_sphara(ring.raw, iCol, iLength);
                }
            }
            for (const TriggerEdge& trigger : corrected.triggers) {
                if (trigger.sample >= iOffset && trigger.sample < iOffset + iLength) {
                    ring.triggers.emplace_back(iCol + trigger.sample - iOffset, trigger.value);
                }
            }
        });

        if (doFilter) {
            const int iBlockStart = ring.position - nCol;
            const std::optional<RawDisplayBuffer::Filtered> filtered = m_display.filter(corrected.data);
            if (filtered) {
                m_display.write_filtered(*filtered, ring.filtered, iBlockStart);
            }
            if (doSphara) {
                m_display.apply_sphara(ring.filtered, iBlockStart - m_display.filter_delay(), nCol);
            }
        }
    }

private:
    std::shared_ptr<Info> m_info;
    RawDisplayBuffer m_display;
};

//=============================================================================================================
// Scenario runner
//=============================================================================================================

struct Outcome
{
    std::vector<std::pair<int, double>> triggers;
    std::vector<RingMatrix> rawSnapshots;
    std::vector<RingMatrix> filteredSnapshots;
};

// Feeds the blocks to a model; @p configure(model, index) runs before each block to change settings mid-stream.
template<typename Model, typename Configure>
Outcome run(std::span<const int> blockSizes, const std::vector<std::string>& bads, Configure configure)
{
    Model model;
    model.set_info(makeInfo(bads));
    Ring ring(kChannels, kRingWidth);
    Outcome outcome;
    outcome.rawSnapshots.reserve(blockSizes.size());
    outcome.filteredSnapshots.reserve(blockSizes.size());
    int first = 0;
    for (std::size_t i = 0; i < blockSizes.size(); ++i) {
        configure(model, static_cast<int>(i));
        model.add_data(block(kChannels, blockSizes[i], first), ring);
        first += blockSizes[i];
        outcome.rawSnapshots.push_back(ring.raw);
        outcome.filteredSnapshots.push_back(ring.filtered);
    }
    outcome.triggers = ring.triggers;
    return outcome;
}

double maxDiff(const RingMatrix& a, const RingMatrix& b)
{
    if (a.rows() != b.rows() || a.cols() != b.cols()) {
        return std::numeric_limits<double>::infinity();
    }
    return a.size() == 0 ? 0.0 : (a - b).cwiseAbs().maxCoeff();
}

// Runs the legacy and the current model on the same blocks and settings and compares every snapshot.
template<typename Configure>
bool same(const std::vector<std::string>& bads, Configure configure)
{
    const Outcome expected = run<legacy::RawModel>(kBlockSizes, bads, configure);
    const Outcome got = run<CurrentRawModel>(kBlockSizes, bads, configure);

    bool equal = expected.triggers == got.triggers;
    for (std::size_t i = 0; i < expected.rawSnapshots.size(); ++i) {
        const double raw = maxDiff(expected.rawSnapshots[i], got.rawSnapshots[i]);
        const double filtered = maxDiff(expected.filteredSnapshots[i], got.filteredSnapshots[i]);
        if (raw > 1e-12 || filtered > 1e-12) {
            std::fprintf(stderr, "  block %zu: raw diff %g, filtered diff %g\n", i, raw, filtered);
            equal = false;
        }
    }
    return equal;
}

//=============================================================================================================
// Tests
//=============================================================================================================

void test_raw_passthrough()
{
    CHECK(same({}, [](auto&, int) {}));
}

void test_raw_projection_and_compensator()
{
    CHECK(same({"EEG003"}, [](auto& model, int i) {
        if (i == 0) {
            model.update_projection({averageReference(true), gradientProjector(false)});
        }
        if (i == 3) {
            model.update_compensator(1);
        }
        if (i == 6) {
            model.update_projection({averageReference(true), gradientProjector(true)});
        }
        if (i == 9) {
            model.update_compensator(0);
            model.update_projection({averageReference(false), gradientProjector(false)});
        }
    }));
}

void test_raw_sphara_without_filter()
{
    CHECK(same({}, [](auto& model, int i) {
        if (i == 1) {
            model.update_sphara_options("EEG", 2, 0);
            model.set_sphara_active(true);
        }
        if (i == 5) {
            model.update_sphara_options("EEG", 3, 0);
        }
        if (i == 8) {
            // No VectorView bases: the operator falls back to the identity.
            model.update_sphara_options("VectorView", 2, 1);
        }
    }));
}

void test_raw_filter_overlap_add()
{
    for (const char* type : {"EEG", "MEG", "All", "EEG002"}) {
        CHECK(same({}, [type](auto& model, int i) {
            if (i == 0) {
                model.set_filter_channel_type(type);
                model.set_filters({lowPass(32)});
                model.set_filter_active(true);
            }
        }));
    }
}

void test_raw_filter_changes_mid_stream()
{
    CHECK(same({"MEG0112"}, [](auto& model, int i) {
        if (i == 0) {
            model.update_projection({averageReference(true), gradientProjector(true)});
            model.update_compensator(1);
            model.set_filter_channel_type("All");
            model.set_filters({lowPass(16)});
            model.set_filter_active(true);
        }
        if (i == 3) {
            model.set_filters({lowPass(32), highPass(16)});
        }
        if (i == 6) {
            model.set_filter_active(false);
        }
        if (i == 7) {
            model.set_filter_active(true);
            model.clear_filter_state();
        }
        if (i == 9) {
            model.set_filter_channel_type("EEG");
        }
    }));
}

void test_raw_sphara_after_filter_and_triggers()
{
    CHECK(same({}, [](auto& model, int i) {
        if (i == 0) {
            model.set_trigger_detection(true, kTriggerRow, 1.0);
            model.update_sphara_options("EEG", 2, 0);
            model.set_sphara_active(true);
            model.set_filter_channel_type("EEG");
            model.set_filters({lowPass(32)});
            model.set_filter_active(true);
        }
        if (i == 6) {
            model.set_trigger_detection(false, kTriggerRow, 1.0);
        }
        if (i == 8) {
            model.set_trigger_detection(true, kTriggerRow, 1.0);
            model.set_sphara_active(false);
        }
    }));

    // The pulse train must actually be found, so the comparison above is not vacuous.
    const Outcome outcome = run<CurrentRawModel>(kBlockSizes, {}, [](auto& model, int i) {
        if (i == 0) {
            model.set_trigger_detection(true, kTriggerRow, 1.0);
        }
    });
    CHECK(!outcome.triggers.empty());
}

void test_write_filtered_wraps_ring()
{
    RawDisplayBuffer display;
    display.set_info(makeInfo());
    display.set_filter_channel_type("EEG");
    display.set_filters({lowPass(16)});
    display.set_filter_active(true);

    const std::optional<RawDisplayBuffer::Filtered> filtered = display.filter(block(kChannels, 40, 0));
    CHECK(filtered.has_value());
    if (!filtered) {
        return;
    }

    constexpr int width = 50;
    constexpr int start = 45;
    RingMatrix ring = RingMatrix::Zero(kChannels, width);
    display.write_filtered(*filtered, ring, start);

    const int delay = display.filter_delay();
    for (int k = 0; k < 40; ++k) {
        const int filteredColumn = ((start - delay + k) % width + width) % width;
        const int passColumn = (start + k) % width;
        CHECK(ring(0, filteredColumn) == filtered->data(0, k));
        CHECK(ring(kTriggerRow, passColumn) == filtered->data(kTriggerRow, k));
    }
}

void test_apply_sphara_wraps_ring()
{
    RawDisplayBuffer display;
    display.set_info(makeInfo());
    display.load_sphara_bases(kSpharaDir);
    display.update_sphara_options("EEG", 2, 0);
    display.set_sphara_active(true);
    CHECK(display.applies_sphara(kChannels));
    CHECK(!MatrixXd(display.sphara_operator()).isIdentity());

    const MatrixXd data = block(kChannels, 30, 0);
    RingMatrix ring = data;
    display.apply_sphara(ring, 25, 10);

    const MatrixXd op = display.sphara_operator();
    for (int c = 0; c < 30; ++c) {
        const bool touched = c >= 25 || c < 5;
        const VectorXd expected = touched ? VectorXd(op * data.col(c)) : VectorXd(data.col(c));
        CHECK((VectorXd(ring.col(c)) - expected).cwiseAbs().maxCoeff() < 1e-12);
    }
}

void test_evoked_correction()
{
    struct Case
    {
        std::vector<std::string> bads;
        std::vector<Projection> projs;
        int grade;
    };
    const std::array<Case, 5> cases = {{
        {{}, {}, 0},
        {{}, {averageReference(true)}, 0},
        {{"EEG001"}, {averageReference(true), gradientProjector(true)}, 0},
        {{}, {averageReference(false)}, 1},
        {{"MEG0111"}, {averageReference(true), gradientProjector(true)}, 1},
    }};

    for (const Case& c : cases) {
        auto info = makeInfo(c.bads);
        info->projs = c.projs;

        legacy::EvokedModel expected(*info);
        expected.update_compensator(c.grade);

        DisplayCorrection correction;
        correction.reset(kChannels);
        correction.update_projection(*info);
        correction.update_compensator(*info, c.grade);
        CHECK(correction.compensator_active() == (c.grade != 0));

        const std::array<MatrixXd, 3> inputs = {block(kChannels, 61, 0), block(kChannels, 1, 7), block(kChannels - 1, 20, 3)};
        for (const MatrixXd& data : inputs) {
            const MatrixXd a = expected.apply(data);
            const MatrixXd b = correction.apply(data);
            CHECK(a.rows() == b.rows() && a.cols() == b.cols());
            CHECK(a.size() == 0 || (a - b).cwiseAbs().maxCoeff() < 1e-12);
        }
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    writeSpharaBases();

    const std::array<std::pair<const char*, void (*)()>, 9> tests = {{
        {"raw_passthrough", test_raw_passthrough},
        {"raw_projection_and_compensator", test_raw_projection_and_compensator},
        {"raw_sphara_without_filter", test_raw_sphara_without_filter},
        {"raw_filter_overlap_add", test_raw_filter_overlap_add},
        {"raw_filter_changes_mid_stream", test_raw_filter_changes_mid_stream},
        {"raw_sphara_after_filter_and_triggers", test_raw_sphara_after_filter_and_triggers},
        {"write_filtered_wraps_ring", test_write_filtered_wraps_ring},
        {"apply_sphara_wraps_ring", test_apply_sphara_wraps_ring},
        {"evoked_correction", test_evoked_correction},
    }};
    for (const auto& [name, test] : tests) {
        const int before = g_failures;
        test();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", name);
    }

    std::error_code ignored;
    std::filesystem::remove_all(kSpharaDir, ignored);

    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
