//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     maxwell_filter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     December 2026
 * @brief    Definition of the MaxwellFilter class, compute_maxwell_basis(), maxwell_filter() and
 *           fit_sphere_to_headshape().
 *
 * Adapted from mne/preprocessing/maxwell.py, mne/_ola.py, mne/bem.py and mne/forward/_make_forward.py of
 * MNE-Python (BSD-3-Clause).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "maxwell_filter.h"
#include "fine_calibration.h"

#include <mne/base/byte_stream.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/projection.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <mutex>
#include <numbers>
#include <numeric>
#include <optional>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::Matrix3d;
using Eigen::MatrixX3d;
using Eigen::MatrixXd;
using Eigen::Vector3d;
using Eigen::VectorXd;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr int accuracy_accurate = 2;

/** A coil of coil_def.dat in double precision, as mne.forward._read_coil_def_file. */
struct CoilDefinition
{
    int coil_class = 0;
    VectorXd w;
    MatrixX3d rmag;
    MatrixX3d cosmag;
};

/** The "accurate" coil definitions of coil_def.dat by coil type, read once. */
const std::map<int, CoilDefinition>& accurate_coil_definitions()
{
    static std::map<int, CoilDefinition> definitions;
    static std::once_flag once;
    std::call_once(once, [] {
        const Expected<std::string> text = read_text_file(resource_path("general/coilDefinitions/coil_def.dat"));
        if (!text) {
            Log::warning("MaxwellFilter: coil_def.dat cannot be read: {}", text.error().what());
            return;
        }
        std::vector<std::string_view> lines;
        std::string_view rest = *text;
        while (!rest.empty()) {
            const std::size_t end = rest.find('\n');
            const std::string_view line = rest.substr(0, end);
            rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
            const std::size_t first = line.find_first_not_of(" \t\r");
            if (first != std::string_view::npos && line[first] != '#') {
                lines.push_back(line);
            }
        }
        for (std::size_t k = 0; k < lines.size();) {
            const std::string_view header = lines[k++];
            const std::vector<std::string_view> fields = split_whitespace(header.substr(0, header.find('"')));
            if (fields.size() != 6) {
                break;
            }
            const int coilClass = static_cast<int>(to_double(fields[0]).value_or(0.0));
            const int type = static_cast<int>(to_double(fields[1]).value_or(-1.0));
            const int accuracy = static_cast<int>(to_double(fields[2]).value_or(-1.0));
            const int points = static_cast<int>(to_double(fields[3]).value_or(0.0));
            CoilDefinition definition;
            definition.coil_class = coilClass;
            definition.w.resize(points);
            definition.rmag.resize(points, 3);
            definition.cosmag.resize(points, 3);
            for (int p = 0; p < points && k < lines.size(); ++p) {
                const std::vector<std::string_view> values = split_whitespace(lines[k++]);
                for (std::size_t v = 0; v < 7 && v < values.size(); ++v) {
                    const double value = to_double(values[v]).value_or(0.0);
                    if (v == 0) {
                        definition.w(p) = value;
                    } else if (v < 4) {
                        definition.rmag(p, static_cast<Index>(v) - 1) = value;
                    } else {
                        definition.cosmag(p, static_cast<Index>(v) - 4) = value;
                    }
                }
                definition.cosmag.row(p).normalize();
            }
            if (accuracy == accuracy_accurate) {
                definitions[type] = std::move(definition);
            }
        }
    });
    return definitions;
}

/** The coil frame of a channel (columns ex, ey, ez; the origin r0), as _loc_to_coil_trans. */
struct CoilFrame
{
    Matrix3d rotation = Matrix3d::Identity();
    Vector3d origin = Vector3d::Zero();
};

CoilFrame coil_frame(const ChannelInfo& ch)
{
    CoilFrame frame;
    frame.rotation.col(0) = ch.chpos.ex.cast<double>();
    frame.rotation.col(1) = ch.chpos.ey.cast<double>();
    frame.rotation.col(2) = ch.chpos.ez.cast<double>();
    frame.origin = ch.chpos.r0.cast<double>();
    return frame;
}

/** The integration points of a set of coils in the device frame, cosmag weighted, as _prep_mf_coils. */
struct Coils
{
    MatrixX3d rmag;
    MatrixX3d cosmag;
    std::vector<Index> bins;
    Index n_coils = 0;
};

Expected<Coils> make_coils(const std::vector<int>& types, const std::vector<CoilFrame>& frames)
{
    const std::map<int, CoilDefinition>& definitions = accurate_coil_definitions();
    Index total = 0;
    for (const int type : types) {
        const auto it = definitions.find(type & 0xFFFF);
        if (it == definitions.end()) {
            return std::unexpected(Error(ErrorCode::NotFound, std::format("no accurate coil definition of coil type {} in coil_def.dat", type)));
        }
        total += it->second.w.size();
    }
    Coils coils;
    coils.rmag.resize(total, 3);
    coils.cosmag.resize(total, 3);
    coils.bins.reserve(static_cast<std::size_t>(total));
    coils.n_coils = static_cast<Index>(types.size());
    Index row = 0;
    for (std::size_t c = 0; c < types.size(); ++c) {
        const CoilDefinition& definition = definitions.at(types[c] & 0xFFFF);
        for (Index p = 0; p < definition.w.size(); ++p) {
            coils.rmag.row(row) = (frames[c].rotation * definition.rmag.row(p).transpose() + frames[c].origin).transpose();
            coils.cosmag.row(row) = (frames[c].rotation * definition.cosmag.row(p).transpose()).transpose() * definition.w(p);
            coils.bins.push_back(static_cast<Index>(c));
            ++row;
        }
    }
    return coils;
}

/** The coils transformed by a 4 x 4 transform (positions moved, directions rotated). */
Coils transformed(const Coils& coils, const Eigen::Matrix4d& trans)
{
    Coils out = coils;
    const Matrix3d rotation = trans.topLeftCorner<3, 3>();
    const Vector3d move = trans.topRightCorner<3, 1>();
    out.rmag = (coils.rmag * rotation.transpose()).rowwise() + move.transpose();
    out.cosmag = coils.cosmag * rotation.transpose();
    return out;
}

int n_moments(int order)
{
    return order * (order + 2);
}

int deg_ord_idx(int degree, int order)
{
    return degree * degree + degree + order - 1;
}

/** The associated Legendre functions of every degree up to @p nind at cos(theta) of every point, as _tabular_legendre. */
std::vector<MatrixXd> tabular_legendre(const VectorXd& x, int nind)
{
    std::vector<MatrixXd> table;
    for (int degree = 0; degree <= nind; ++degree) {
        table.push_back(MatrixXd::Zero(degree + 2, x.size()));
    }
    table[0].row(0).setOnes();
    Eigen::ArrayXd pnn = Eigen::ArrayXd::Ones(x.size());
    double fact = 1.0;
    const Eigen::ArrayXd sx2 = ((1.0 - x.array()) * (1.0 + x.array())).sqrt();
    for (int degree = 0; degree <= nind; ++degree) {
        table[degree].row(degree) = pnn.matrix().transpose();
        pnn *= -fact * sx2;
        fact += 2.0;
        if (degree < nind) {
            table[degree + 1].row(degree) = (x.array() * (2.0 * degree + 1.0) * table[degree].row(degree).transpose().array()).matrix().transpose();
        }
        if (degree >= 2) {
            for (int order = 0; order < degree - 1; ++order) {
                table[degree].row(order) = ((x.array() * (2.0 * degree - 1.0) * table[degree - 1].row(order).transpose().array() -
                                             (degree + order - 1.0) * table[degree - 2].row(order).transpose().array()) /
                                            static_cast<double>(degree - order))
                                               .matrix()
                                               .transpose();
            }
        }
    }
    return table;
}

/** The real spherical harmonic basis of the coils (coils x (n_in + n_out)) about @p origin, as _sss_basis. */
MatrixXd sss_basis(const Vector3d& origin, int int_order, int ext_order, const Coils& coils)
{
    const int nIn = n_moments(int_order);
    const int nOut = n_moments(ext_order);
    const Index nPoints = coils.rmag.rows();
    const MatrixX3d r = coils.rmag.rowwise() - origin.transpose();
    const int maxOrder = std::max(int_order, ext_order);
    const VectorXd rn = r.rowwise().norm();
    const VectorXd cosPol = r.col(2).cwiseQuotient(rn);
    const std::vector<MatrixXd> table = tabular_legendre(cosPol, maxOrder);
    VectorXd phi(nPoints);
    VectorXd sinPol(nPoints);
    VectorXd sinPolNz(nPoints);
    VectorXd cosAz(nPoints);
    VectorXd sinAz(nPoints);
    std::vector<bool> zOnly(static_cast<std::size_t>(nPoints));
    for (Index p = 0; p < nPoints; ++p) {
        phi(p) = std::atan2(r(p, 1), r(p, 0));
        sinPol(p) = std::sqrt(1.0 - cosPol(p) * cosPol(p));
        double rxy = std::sqrt(r(p, 0) * r(p, 0) + r(p, 1) * r(p, 1));
        const bool onAxis = rxy <= 1e-16;
        zOnly[static_cast<std::size_t>(p)] = onAxis;
        sinPolNz(p) = onAxis ? 1.0 : sinPol(p);
        rxy = onAxis ? 1.0 : rxy;
        cosAz(p) = onAxis ? 1.0 : r(p, 0) / rxy;
        sinAz(p) = onAxis ? 0.0 : r(p, 1) / rxy;
    }
    VectorXd rnn2 = rn;
    VectorXd rnn1 = rn.array().square().inverse();
    MatrixXd sTot = MatrixXd::Zero(coils.n_coils, nIn + nOut);

    // The field of each moment along the weighted coil directions, summed per coil (_integrate_points)
    const auto integrate = [&](Index column, const VectorXd& bR, const VectorXd& bAz, const VectorXd& bPol) {
        for (Index p = 0; p < nPoints; ++p) {
            const double gx = sinPol(p) * cosAz(p) * bR(p) + cosPol(p) * cosAz(p) * bPol(p) - sinAz(p) * bAz(p);
            const double gy = sinPol(p) * sinAz(p) * bR(p) + cosPol(p) * sinAz(p) * bPol(p) + cosAz(p) * bAz(p);
            const double gz = cosPol(p) * bR(p) - sinPol(p) * bPol(p);
            sTot(coils.bins[static_cast<std::size_t>(p)], column) += gx * coils.cosmag(p, 0) + gy * coils.cosmag(p, 1) + gz * coils.cosmag(p, 2);
        }
    };
    const auto zero_on_axis = [&zOnly](VectorXd v) {
        for (std::size_t p = 0; p < zOnly.size(); ++p) {
            if (zOnly[p]) {
                v(static_cast<Index>(p)) = 0.0;
            }
        }
        return v;
    };
    const VectorXd zeros = VectorXd::Zero(nPoints);
    for (int degree = 0; degree <= maxOrder; ++degree) {
        if (degree <= ext_order) {
            rnn1 = rnn1.cwiseProduct(rn);
        }
        if (degree <= int_order) {
            rnn2 = rnn2.cwiseProduct(rn);
        }
        double mult = 2e-7 * std::sqrt((2.0 * degree + 1.0) * std::numbers::pi);
        if (degree > 0) {
            const int idx = deg_ord_idx(degree, 0);
            const VectorXd l0 = table[degree].row(0).transpose();
            const VectorXd l1 = table[degree].row(1).transpose();
            if (degree <= int_order) {
                integrate(idx, mult * (degree + 1.0) * l0.cwiseQuotient(rnn2), zeros, -mult * l1.cwiseQuotient(rnn2));
            }
            if (degree <= ext_order) {
                integrate(nIn + idx, -mult * degree * l0.cwiseProduct(rnn1), zeros, -mult * l1.cwiseProduct(rnn1));
            }
        }
        for (int order = 1; order <= degree; ++order) {
            const VectorXd ordPhi = order * phi;
            const VectorXd sinOrder = ordPhi.array().sin();
            const VectorXd cosOrder = ordPhi.array().cos();
            mult /= std::sqrt(static_cast<double>((degree - order + 1) * (degree + order)));
            const double factor = mult * std::numbers::sqrt2;
            const VectorXd lo = table[degree].row(order).transpose();
            const VectorXd lup = table[degree].row(order + 1).transpose();
            const VectorXd ldown = table[degree].row(order - 1).transpose();
            const VectorXd polCore = lup - static_cast<double>((degree + order) * (degree - order + 1)) * ldown;

            int idx = deg_ord_idx(degree, order);
            VectorXd rFact = factor * lo.cwiseProduct(cosOrder);
            VectorXd azFact = factor * order * sinOrder.cwiseProduct(lo);
            VectorXd polFact = -factor * polCore.cwiseProduct(cosOrder);
            if (degree <= int_order) {
                integrate(idx, (degree + 1.0) * rFact.cwiseQuotient(rnn2), zero_on_axis(azFact.cwiseQuotient(sinPolNz.cwiseProduct(rnn2))),
                          polFact.cwiseQuotient(2.0 * rnn2));
            }
            if (degree <= ext_order) {
                integrate(nIn + idx, -degree * rFact.cwiseProduct(rnn1), zero_on_axis(azFact.cwiseProduct(rnn1).cwiseQuotient(sinPolNz)),
                          polFact.cwiseProduct(rnn1) / 2.0);
            }
            idx = deg_ord_idx(degree, -order);
            rFact = factor * lo.cwiseProduct(sinOrder);
            azFact = factor * order * cosOrder.cwiseProduct(lo);
            polFact = factor * polCore.cwiseProduct(sinOrder);
            if (degree <= int_order) {
                integrate(idx, -(degree + 1.0) * rFact.cwiseQuotient(rnn2), zero_on_axis(azFact.cwiseQuotient(sinPolNz.cwiseProduct(rnn2))),
                          polFact.cwiseQuotient(2.0 * rnn2));
            }
            if (degree <= ext_order) {
                integrate(nIn + idx, degree * rFact.cwiseProduct(rnn1), zero_on_axis(azFact.cwiseProduct(rnn1).cwiseQuotient(sinPolNz)),
                          polFact.cwiseProduct(rnn1) / 2.0);
            }
        }
    }
    return sTot;
}

/** The basis of the coils moved to the head frame and scaled per coil, as _trans_sss_basis. */
MatrixXd trans_sss_basis(const Vector3d& origin, int int_order, int ext_order, const Coils& coils, const Eigen::Matrix4d& trans, const VectorXd& coil_scale)
{
    return coil_scale.asDiagonal() * sss_basis(origin, int_order, ext_order, transformed(coils, trans));
}

/** The degree and order of every moment, as _get_degrees_orders. */
void degrees_orders(int order, std::vector<int>& degrees, std::vector<int>& orders)
{
    degrees.assign(static_cast<std::size_t>(n_moments(order)), 0);
    orders.assign(degrees.size(), 0);
    for (int degree = 1; degree <= order; ++degree) {
        for (int o = 0; o <= degree; ++o) {
            degrees[static_cast<std::size_t>(deg_ord_idx(degree, o))] = degree;
            orders[static_cast<std::size_t>(deg_ord_idx(degree, o))] = o;
            degrees[static_cast<std::size_t>(deg_ord_idx(degree, -o))] = degree;
            orders[static_cast<std::size_t>(deg_ord_idx(degree, -o))] = -o;
        }
    }
}

/** The internal moments to remove by their information, as _regularize_in. */
std::vector<int> regularize_in(int int_order, const MatrixXd& sDecompIn, const std::vector<int>& outKeepers)
{
    const int nIn = n_moments(int_order);
    // The activation of a sphere of radius 8 cm (_compute_sphere_activation_in)
    constexpr double rIn = 0.08;
    constexpr double rhoI = 5.91107375632e-07;
    std::vector<int> degrees;
    std::vector<int> orders;
    degrees_orders(int_order, degrees, orders);
    VectorXd aLmSq(nIn);
    for (int k = 0; k < nIn; ++k) {
        const double d = degrees[static_cast<std::size_t>(k)];
        aLmSq(k) = rhoI * rhoI * (d * std::pow(rIn, 2.0 * d + 4.0) / ((2.0 * d + 1.0) * (2.0 * d + 1.0) * (d + 1.0)));
    }
    const VectorXd useNorm = sDecompIn.colwise().norm().transpose();
    const MatrixXd normalized = sDecompIn * useNorm.cwiseInverse().asDiagonal();
    std::vector<int> inKeepers(static_cast<std::size_t>(nIn));
    std::iota(inKeepers.begin(), inKeepers.end(), 0);
    std::vector<int> removeOrder;
    VectorXd iTots = VectorXd::Zero(nIn);
    constexpr double noiseLevel = 5e-13 * 5e-13;
    for (int ii = 0; ii < nIn; ++ii) {
        std::vector<int> columns = inKeepers;
        columns.insert(columns.end(), outKeepers.begin(), outKeepers.end());
        MatrixXd thisS(normalized.rows(), static_cast<Index>(columns.size()));
        for (std::size_t c = 0; c < columns.size(); ++c) {
            thisS.col(static_cast<Index>(c)) = normalized.col(columns[c]);
        }
        const Eigen::BDCSVD<MatrixXd, Eigen::ComputeThinU | Eigen::ComputeThinV> svd(thisS);
        const VectorXd& s = svd.singularValues();
        MatrixXd v = svd.matrixV().topRows(static_cast<Index>(inKeepers.size()));
        for (std::size_t k = 0; k < inKeepers.size(); ++k) {
            v.row(static_cast<Index>(k)) /= useNorm(inKeepers[k]);
        }
        const MatrixXd eta = (v * s.cwiseInverse().asDiagonal()) * svd.matrixU().transpose();
        VectorXd etaLmSq = eta.rowwise().squaredNorm() * noiseLevel;
        double info = 0.0;
        Index worst = 0;
        double worstSnr = std::numeric_limits<double>::infinity();
        for (std::size_t k = 0; k < inKeepers.size(); ++k) {
            double e = etaLmSq(static_cast<Index>(k));
            if (orders[static_cast<std::size_t>(inKeepers[k])] == 0) {
                e *= 2.0;
            }
            e *= 0.0025;
            const double snr = aLmSq(inKeepers[k]) / e;
            info += 0.5 * std::log2(snr + 1.0);
            if (snr < worstSnr) {
                worstSnr = snr;
                worst = static_cast<Index>(k);
            }
        }
        iTots(ii) = info;
        removeOrder.push_back(inKeepers[static_cast<std::size_t>(worst)]);
        inKeepers.erase(inKeepers.begin() + worst);
        if (ii > 10 && iTots(ii - 1) < 0.95 * iTots.maxCoeff() && iTots(ii) < 0.95 * iTots.maxCoeff()) {
            break;
        }
    }
    const double maxInfo = iTots.maxCoeff();
    Index limIdx = 0;
    while (limIdx < iTots.size() && iTots(limIdx) < 0.98 * maxInfo) {
        ++limIdx;
    }
    return {removeOrder.begin(), removeOrder.begin() + std::min<Index>(limIdx, static_cast<Index>(removeOrder.size()))};
}

/** The rotation that takes the unit vector a to b (Rodrigues), as mne.transforms._find_vector_rotation. */
Matrix3d find_vector_rotation(const Vector3d& a, const Vector3d& b)
{
    Matrix3d rotation = Matrix3d::Identity();
    const Vector3d v = a.cross(b);
    if (v.cwiseAbs().maxCoeff() <= 1e-8) {
        return rotation;
    }
    const double s = v.dot(v);
    const double c = a.dot(b);
    Matrix3d vx;
    vx << 0.0, -v(2), v(1), v(2), 0.0, -v(0), -v(1), v(0), 0.0;
    rotation += vx + vx * vx * (1.0 - c) / s;
    return rotation;
}

/** A channel name without white space ("MEG 0113" -> "MEG0113"), as mne.utils._clean_names(remove_whitespace=True). */
std::string without_whitespace(const std::string& name)
{
    std::string out;
    std::ranges::copy_if(name, std::back_inserter(out), [](char c) { return c != ' ' && c != '\t'; });
    return out;
}

/** The cross-talk compensation matrix of the MEG channels, as maxwell._read_cross_talk. */
Expected<MatrixXd> read_cross_talk(const std::filesystem::path& path, const std::vector<std::string>& names)
{
    Expected<FIFFStream> stream = FIFFStream::open(path);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    const std::vector<std::shared_ptr<FIFFDirNode>> nodes = stream->dirtree()->dir_tree_find(FIFFB_CHANNEL_DECOUPLER);
    if (nodes.empty()) {
        return std::unexpected(Error(ErrorCode::Format, std::format("{} is no cross-talk FIF (no decoupler block)", utf8_from_path(path))));
    }
    const std::optional<FIFFTag> matrixTag = nodes.front()->find_tag(*stream, FIFF_DECOUPLER_MATRIX);
    const std::optional<FIFFTag> namesTag = nodes.front()->find_tag(*stream, FIFF_PROJ_ITEM_CH_NAME_LIST);
    if (!matrixTag || !namesTag) {
        return std::unexpected(Error(ErrorCode::Format, std::format("{} has no decoupler matrix or no channel names", utf8_from_path(path))));
    }
    const Eigen::SparseMatrix<double> decoupler = matrixTag->to_sparse_float_matrix();
    const StringList ctcNames = split(namesTag->to_string(), ':');
    if (decoupler.rows() != static_cast<Index>(ctcNames.size()) || decoupler.cols() != decoupler.rows()) {
        return std::unexpected(Error(ErrorCode::Format, std::format("{}: the decoupler matrix does not match its channel names", utf8_from_path(path))));
    }
    std::vector<std::string> cleaned;
    for (const std::string& name : ctcNames) {
        cleaned.push_back(without_whitespace(name));
    }
    std::vector<Index> picks;
    for (const std::string& name : names) {
        const auto it = std::ranges::find(cleaned, without_whitespace(name));
        if (it == cleaned.end()) {
            return std::unexpected(Error(ErrorCode::NotFound, std::format("{} has no cross-talk of the MEG channel {}", utf8_from_path(path), name)));
        }
        picks.push_back(it - cleaned.begin());
    }
    const MatrixXd dense = MatrixXd(decoupler);
    MatrixXd ctc(static_cast<Index>(picks.size()), static_cast<Index>(picks.size()));
    for (std::size_t r = 0; r < picks.size(); ++r) {
        for (std::size_t c = 0; c < picks.size(); ++c) {
            ctc(static_cast<Index>(r), static_cast<Index>(c)) = dense(picks[r], picks[c]);
        }
    }
    return ctc;
}

/** Of each MEG channel whether it is a magnetometer (FIFF_UNIT_T), as pick_types(meg="mag"). */
bool is_magnetometer(const ChannelInfo& ch)
{
    return ch.unit == FIFF_UNIT_T;
}

/** The tSSS projector of a window, as maxwell._overlap_projector. */
MatrixXd overlap_projector(const MatrixXd& dataInt, const MatrixXd& dataRes, double corr)
{
    const auto orth = [](const MatrixXd& a) {
        const double n = a.norm();
        const MatrixXd scaled = (a / (n == 0.0 ? 1.0 : n)).transpose();
        const Eigen::BDCSVD<MatrixXd, Eigen::ComputeThinU> svd(scaled);
        const VectorXd& s = svd.singularValues();
        const double tol = static_cast<double>(std::max(scaled.rows(), scaled.cols())) * (s.size() > 0 ? s(0) : 0.0) * std::numeric_limits<double>::epsilon();
        Index num = 0;
        while (num < s.size() && s(num) > tol) {
            ++num;
        }
        return MatrixXd(svd.matrixU().leftCols(num));
    };
    const MatrixXd orthInt = orth(dataInt);
    const MatrixXd orthRes = orth(dataRes);
    if (orthInt.cols() == 0 || orthRes.cols() == 0) {
        return MatrixXd(dataInt.cols(), 0);
    }
    const Eigen::BDCSVD<MatrixXd, Eigen::ComputeThinV> svd(orthInt.transpose() * orthRes);
    std::vector<Index> keep;
    for (Index k = 0; k < svd.singularValues().size(); ++k) {
        if (svd.singularValues()(k) >= corr) {
            keep.push_back(k);
        }
    }
    MatrixXd vh(orthRes.cols(), static_cast<Index>(keep.size()));
    for (std::size_t k = 0; k < keep.size(); ++k) {
        vh.col(static_cast<Index>(k)) = svd.matrixV().col(keep[k]);
    }
    return orthRes * vh;
}

/** A Hann window of n samples, periodic for even n as scipy.signal.get_window("hann", n, fftbins=(n - 1) % 2). */
VectorXd hann_window(Index n)
{
    VectorXd w(n);
    const bool periodic = (n - 1) % 2 != 0;
    const double denominator = periodic ? static_cast<double>(n) : static_cast<double>(n - 1);
    for (Index k = 0; k < n; ++k) {
        w(k) = n == 1 ? 1.0 : 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(k) / denominator);
    }
    return w;
}

/** The unit quaternion (x, y, z) of a rotation, as mne.transforms.rot_to_quat. */
Vector3d rotation_quaternion(const Matrix3d& rot)
{
    const double t = 1.0 + rot(0, 0) + rot(1, 1) + rot(2, 2);
    if (t > std::numeric_limits<double>::epsilon()) {
        const double s = std::sqrt(t) * 2.0;
        return {(rot(2, 1) - rot(1, 2)) / s, (rot(0, 2) - rot(2, 0)) / s, (rot(1, 0) - rot(0, 1)) / s};
    }
    if (rot(0, 0) > rot(1, 1) && rot(0, 0) > rot(2, 2)) {
        const double s = std::sqrt(1.0 + rot(0, 0) - rot(1, 1) - rot(2, 2)) * 2.0;
        return {0.25 * s, (rot(0, 1) + rot(1, 0)) / s, (rot(0, 2) + rot(2, 0)) / s};
    }
    if (rot(1, 1) > rot(2, 2)) {
        const double s = std::sqrt(1.0 - rot(0, 0) + rot(1, 1) - rot(2, 2)) * 2.0;
        return {(rot(0, 1) + rot(1, 0)) / s, 0.25 * s, (rot(1, 2) + rot(2, 1)) / s};
    }
    const double s = std::sqrt(1.0 - rot(0, 0) - rot(1, 1) + rot(2, 2)) * 2.0;
    return {(rot(0, 2) + rot(2, 0)) / s, (rot(1, 2) + rot(2, 1)) / s, 0.25 * s};
}

/** The rotation of a unit quaternion (x, y, z), as mne.transforms.quat_to_rot. */
Matrix3d quaternion_rotation(const Vector3d& quat)
{
    const double b = quat.x();
    const double c = quat.y();
    const double d = quat.z();
    const double bb = b * b;
    const double cc = c * c;
    const double dd = d * d;
    const double aa = std::max(1.0 - bb - cc - dd, 0.0);
    const double a = std::sqrt(aa);
    Matrix3d rot;
    rot << aa + bb - cc - dd, 2 * b * c - 2 * a * d, 2 * b * d + 2 * a * c, 2 * b * c + 2 * a * d, aa + cc - bb - dd, 2 * c * d - 2 * a * b,
        2 * b * d - 2 * a * c, 2 * c * d + 2 * a * b, aa + dd - bb - cc;
    return rot;
}

/** The decomposition of the good channels of @p info, as _prep_maxwell_filter and _get_decomp: the sensors at
 *  @p head_position (device to head) or, without one, at info.dev_head_t; the reconstruction at info.dev_head_t. */
Expected<MaxwellFilter::Basis> decompose(const Info& info, const MaxwellFilterParams& params, const std::optional<Eigen::Matrix4d>& head_position = std::nullopt)
{
    if (params.int_order < 1 || params.ext_order < 0) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("maxwell_filter: int_order {} and ext_order {}", params.int_order, params.ext_order)));
    }
    if (params.bad_condition != "error" && params.bad_condition != "warning" && params.bad_condition != "ignore") {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("maxwell_filter: bad_condition '{}' (error, warning or ignore)", params.bad_condition)));
    }
    MaxwellFilter::Basis basis;
    std::vector<std::string> names;
    for (int k = 0; k < info.nchan; ++k) {
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(k)];
        if (ch.kind == FIFFV_MEG_CH || (ch.kind == FIFFV_REF_MEG_CH && !params.ignore_ref)) {
            basis.meg_picks.push_back(k);
            basis.good_mask.push_back(!info.isBad(ch.ch_name));
            names.push_back(ch.ch_name);
        }
    }
    const Index nMeg = static_cast<Index>(basis.meg_picks.size());
    const Index nGood = std::ranges::count(basis.good_mask, true);
    const int nIn = n_moments(params.int_order);
    const int nOut = n_moments(params.ext_order);
    if (nMeg == 0) {
        return std::unexpected(Error(ErrorCode::NotFound, "maxwell_filter: no MEG channels"));
    }
    if (nIn + nOut > nGood) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("maxwell_filter: {} bases for {} good MEG channels", nIn + nOut, nGood)));
    }
    std::vector<int> magPicks;
    std::vector<int> gradPicks;
    std::vector<bool> magOrFine(static_cast<std::size_t>(nMeg), false);
    basis.coil_scale = VectorXd::Ones(nMeg);
    for (Index k = 0; k < nMeg; ++k) {
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(basis.meg_picks[static_cast<std::size_t>(k)])];
        const int type = ch.chpos.coil_type & 0xFFFF;
        if (is_magnetometer(ch)) {
            magPicks.push_back(static_cast<int>(k));
            basis.coil_scale(k) = params.mag_scale;
            magOrFine[static_cast<std::size_t>(k)] = type != FIFFV_COIL_KIT_GRAD && type != FIFFV_COIL_CTF_GRAD && type != FIFFV_COIL_CTF_REF_GRAD &&
                type != FIFFV_COIL_CTF_REF_GOFF;
        } else {
            gradPicks.push_back(static_cast<int>(k));
        }
    }

    // The sensors: of the info (reconstruction) and, with the fine calibration, with its orientations (decomposition)
    std::vector<int> types;
    std::vector<CoilFrame> frames;
    for (const int pick : basis.meg_picks) {
        types.push_back(info.chs[static_cast<std::size_t>(pick)].chpos.coil_type);
        frames.push_back(coil_frame(info.chs[static_cast<std::size_t>(pick)]));
    }
    Expected<Coils> reconCoils = make_coils(types, frames);
    if (!reconCoils) {
        return std::unexpected(reconCoils.error());
    }
    std::vector<CoilFrame> calibratedFrames = frames;
    std::vector<MatrixXd> gradImbalance;
    std::vector<Coils> gradPointCoils;
    VectorXd magCals;
    if (!params.calibration.empty()) {
        Expected<FineCalibration> cal = FineCalibration::read(params.calibration);
        if (!cal) {
            return std::unexpected(cal.error());
        }
        std::vector<const FineCalibrationEntry*> entries;
        for (const std::string& name : names) {
            const FineCalibrationEntry* found = nullptr;
            for (const FineCalibrationEntry& entry : cal->entries()) {
                if (std::format("MEG{:04}", entry.chNumber) == without_whitespace(name)) {
                    found = &entry;
                    break;
                }
            }
            if (!found) {
                return std::unexpected(Error(ErrorCode::NotFound, std::format("{} has no fine calibration of {}", utf8_from_path(params.calibration), name)));
            }
            entries.push_back(found);
        }
        // Gradiometer imbalance as point magnetometers along the coil's x, y and z axes (_get_grad_point_coilsets)
        const Index nTypes = gradPicks.empty() ? 0 : entries[static_cast<std::size_t>(gradPicks.front())]->imbalance.size();
        if (nTypes != 0 && nTypes != 1 && nTypes != 3) {
            return std::unexpected(Error(ErrorCode::Format, std::format("{}: {} imbalance terms (1 or 3)", utf8_from_path(params.calibration), nTypes)));
        }
        for (Index t = 0; t < nTypes; ++t) {
            Matrix3d axes = Matrix3d::Identity();
            if (t == 0) {
                axes << 0, 0, 1, 0, 1, 0, 1, 0, 0;
            } else if (t == 1) {
                axes << 1, 0, 0, 0, 0, 1, 0, 1, 0;
            }
            std::vector<int> pointTypes(gradPicks.size(), FIFFV_COIL_POINT_MAGNETOMETER);
            std::vector<CoilFrame> pointFrames;
            MatrixXd imbalance(static_cast<Index>(gradPicks.size()), 1);
            for (std::size_t g = 0; g < gradPicks.size(); ++g) {
                CoilFrame frame = frames[static_cast<std::size_t>(gradPicks[g])];
                frame.rotation = frame.rotation * axes;
                pointFrames.push_back(frame);
                const VectorXd& terms = entries[static_cast<std::size_t>(gradPicks[g])]->imbalance;
                if (terms.size() != nTypes) {
                    return std::unexpected(Error(ErrorCode::Format, std::format("{}: the gradiometers differ in their imbalance terms", utf8_from_path(params.calibration))));
                }
                imbalance(static_cast<Index>(g), 0) = terms(t);
            }
            Expected<Coils> points = make_coils(pointTypes, pointFrames);
            if (!points) {
                return std::unexpected(points.error());
            }
            gradPointCoils.push_back(std::move(*points));
            gradImbalance.push_back(imbalance);
        }
        magCals.resize(static_cast<Index>(magPicks.size()));
        for (std::size_t m = 0; m < magPicks.size(); ++m) {
            magCals(static_cast<Index>(m)) = entries[static_cast<std::size_t>(magPicks[m])]->imbalance(0);
        }
        // The orientations of the calibration (_update_sensor_geometry of MNE-Python >= 1.13); the positions stay. The
        // axes of the channel and of the file (six decimals) are normalized; where X or Y is not orthogonal to Z, the
        // channel's axes are rotated onto the calibrated Z and normalized again, so that every axis is a unit vector.
        for (Index k = 0; k < nMeg; ++k) {
            const FineCalibrationEntry& entry = *entries[static_cast<std::size_t>(k)];
            Matrix3d channelRotation = frames[static_cast<std::size_t>(k)].rotation;
            channelRotation.colwise().normalize();
            Matrix3d calRotation = entry.orientation.transpose();
            calRotation.colwise().normalize();
            if (std::max(std::abs(calRotation.col(0).dot(calRotation.col(2))), std::abs(calRotation.col(1).dot(calRotation.col(2)))) > 1e-5) {
                calRotation = find_vector_rotation(channelRotation.col(2), calRotation.col(2)) * channelRotation;
                calRotation.colwise().normalize();
            }
            calibratedFrames[static_cast<std::size_t>(k)].rotation = calRotation;
        }
        std::ranges::fill(magOrFine, true);
    }
    Expected<Coils> coils = params.calibration.empty() ? reconCoils : make_coils(types, calibratedFrames);
    if (!coils) {
        return std::unexpected(coils.error());
    }

    // The origin in the head frame
    if (params.origin) {
        basis.origin = *params.origin;
    } else {
        Expected<std::pair<double, Vector3d>> sphere = fit_sphere_to_headshape(info);
        if (!sphere) {
            return std::unexpected(sphere.error());
        }
        basis.origin = sphere->second;
    }
    const Eigen::Matrix4d devHead = info.dev_head_t.trans.cast<double>();
    const Eigen::Matrix4d decompHead = head_position.value_or(devHead);

    // The reconstruction (S_recon) and the decomposition (_get_decomp)
    basis.S_recon = sss_basis(basis.origin, params.int_order, 0, transformed(*reconCoils, devHead));
    MatrixXd full = trans_sss_basis(basis.origin, params.int_order, params.ext_order, *coils, decompHead, basis.coil_scale);
    for (std::size_t t = 0; t < gradPointCoils.size(); ++t) {
        const MatrixXd point = params.mag_scale * sss_basis(basis.origin, params.int_order, params.ext_order, transformed(gradPointCoils[t], decompHead));
        for (std::size_t g = 0; g < gradPicks.size(); ++g) {
            full.row(gradPicks[g]) += gradImbalance[t](static_cast<Index>(g), 0) * point.row(static_cast<Index>(g));
        }
    }
    for (std::size_t m = 0; m < magPicks.size() && magCals.size() > 0; ++m) {
        full.row(magPicks[m]) /= magCals(static_cast<Index>(m));
    }
    MatrixXd good(nGood, full.cols());
    for (Index k = 0, row = 0; k < nMeg; ++k) {
        if (basis.good_mask[static_cast<std::size_t>(k)]) {
            good.row(row++) = full.row(k);
        }
    }
    // _regularize: the homogeneous field moments are dropped without magnetometers (_regularize_out)
    std::vector<int> outRemoves;
    if (params.ext_order > 0 && std::ranges::none_of(magOrFine, [](bool b) { return b; })) {
        outRemoves = {nIn, nIn + 1, nIn + 2};
    }
    std::vector<int> outKeepers;
    for (int k = nIn; k < nIn + nOut; ++k) {
        if (std::ranges::find(outRemoves, k) == outRemoves.end()) {
            outKeepers.push_back(k);
        }
    }
    std::vector<int> inRemoves;
    if (params.regularize) {
        inRemoves = regularize_in(params.int_order, good, outKeepers);
    }
    for (int k = 0; k < nIn; ++k) {
        if (std::ranges::find(inRemoves, k) == inRemoves.end()) {
            basis.reg_moments.push_back(k);
        }
    }
    basis.n_use_in = static_cast<int>(basis.reg_moments.size());
    basis.reg_moments.insert(basis.reg_moments.end(), outKeepers.begin(), outKeepers.end());
    MatrixXd sDecomp(nGood, static_cast<Index>(basis.reg_moments.size()));
    basis.S_decomp_full.resize(nMeg, sDecomp.cols());
    for (std::size_t c = 0; c < basis.reg_moments.size(); ++c) {
        sDecomp.col(static_cast<Index>(c)) = good.col(basis.reg_moments[c]);
        basis.S_decomp_full.col(static_cast<Index>(c)) = full.col(basis.reg_moments[c]);
    }
    // _col_norm_pinv
    const VectorXd norms = sDecomp.colwise().norm().transpose();
    const MatrixXd normalized = sDecomp * norms.cwiseInverse().asDiagonal();
    const Eigen::BDCSVD<MatrixXd, Eigen::ComputeThinU | Eigen::ComputeThinV> svd(normalized);
    const VectorXd& sing = svd.singularValues();
    basis.condition = sing(0) / sing(sing.size() - 1);
    if (basis.condition >= 1000.0 && params.bad_condition != "ignore") {
        const std::string message = std::format("maxwell_filter: the matrix is badly conditioned: {:.0f} >= 1000", basis.condition);
        if (params.bad_condition == "error") {
            return std::unexpected(Error(ErrorCode::InvalidArgument, message));
        }
        Log::warning("{}", message);
    }
    VectorXd goodScale(nGood);
    for (Index k = 0, row = 0; k < nMeg; ++k) {
        if (basis.good_mask[static_cast<std::size_t>(k)]) {
            goodScale(row++) = basis.coil_scale(k);
        }
    }
    basis.pS_decomp = norms.cwiseInverse().asDiagonal() * svd.matrixV() * sing.cwiseInverse().asDiagonal() * svd.matrixU().transpose() * goodScale.asDiagonal();
    basis.S_decomp = goodScale.cwiseInverse().asDiagonal() * sDecomp;
    basis.S_decomp_full = basis.coil_scale.cwiseInverse().asDiagonal() * basis.S_decomp_full;

    if (!params.cross_talk.empty()) {
        Expected<MatrixXd> ctc = read_cross_talk(params.cross_talk, names);
        if (!ctc) {
            return std::unexpected(ctc.error());
        }
        basis.cross_talk.resize(nGood, nGood);
        for (Index r = 0, gr = 0; r < nMeg; ++r) {
            if (!basis.good_mask[static_cast<std::size_t>(r)]) {
                continue;
            }
            for (Index c = 0, gc = 0; c < nMeg; ++c) {
                if (basis.good_mask[static_cast<std::size_t>(c)]) {
                    basis.cross_talk(gr, gc++) = (*ctc)(r, c);
                }
            }
            ++gr;
        }
    }
    return basis;
}

/** The good MEG channels of the data, after the cross-talk compensation. */
MatrixXd good_data(const MatrixXd& data, const MaxwellFilter::Basis& basis)
{
    MatrixXd good(basis.pS_decomp.cols(), data.cols());
    for (std::size_t k = 0, row = 0; k < basis.meg_picks.size(); ++k) {
        if (basis.good_mask[k]) {
            good.row(static_cast<Index>(row++)) = data.row(basis.meg_picks[k]);
        }
    }
    return basis.cross_talk.size() > 0 ? MatrixXd(basis.cross_talk * good) : good;
}

/** The internal reconstruction operator of every MEG channel from the good ones ("in"). */
MatrixXd reconstruction_operator(const MaxwellFilter::Basis& basis)
{
    MatrixXd recon(basis.S_recon.rows(), basis.n_use_in);
    for (int k = 0; k < basis.n_use_in; ++k) {
        recon.col(k) = basis.S_recon.col(basis.reg_moments[static_cast<std::size_t>(k)]);
    }
    return recon * basis.pS_decomp.topRows(basis.n_use_in);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Expected<MaxwellFilter::Basis> MaxwellFilter::computeBasis(const Info& info, const Params& params, const std::optional<Eigen::Matrix4d>& head_position)
{
    return decompose(info, params, head_position);
}

//=============================================================================================================

MatrixXd MaxwellFilter::apply(const MatrixXd& data, const Basis& basis)
{
    MatrixXd out = data;
    const MatrixXd meg = reconstruction_operator(basis) * good_data(data, basis);
    for (std::size_t k = 0; k < basis.meg_picks.size(); ++k) {
        out.row(basis.meg_picks[k]) = meg.row(static_cast<Index>(k));
    }
    return out;
}

//=============================================================================================================

MatrixXd MaxwellFilter::applyTemporal(const MatrixXd& data, const Basis& basis, int st_duration, double st_correlation)
{
    // tSSS of _run_maxwell_filter with st_fixed: _COLA over the good channels with _do_tSSS_on_avg_trans
    const Index nTotal = data.cols();
    const MatrixXd orig = good_data(data, basis);
    if (st_duration < 1 || nTotal == 0) {
        return apply(data, basis);
    }
    const bool tsssValid = nTotal >= st_duration;
    const Index nSamples = std::min<Index>(st_duration, nTotal);
    const Index nOverlap = tsssValid ? st_duration / 2 : 0;
    const Index step = nSamples - nOverlap;
    VectorXd window = tsssValid ? hann_window(nSamples) : VectorXd::Ones(nSamples);
    // Normalised to a constant sum over the overlapping windows (_check_cola)
    VectorXd binsums = VectorXd::Zero(step);
    for (Index ii = 0; ii < nSamples / step; ++ii) {
        binsums += window.segment(ii * step, step);
    }
    if (nSamples % step != 0) {
        binsums.head(nSamples % step) += window.tail(nSamples % step);
    }
    std::vector<double> sorted(binsums.data(), binsums.data() + binsums.size());
    std::ranges::sort(sorted);
    const double constant = sorted.size() % 2 ? sorted[sorted.size() / 2] : 0.5 * (sorted[sorted.size() / 2 - 1] + sorted[sorted.size() / 2]);
    window /= constant;
    std::vector<Index> starts;
    for (Index s = 0; s <= nTotal - nSamples; s += step) {
        starts.push_back(s);
    }
    std::vector<Index> stops;
    for (const Index s : starts) {
        stops.push_back(s + nSamples);
    }
    stops.back() = nTotal;

    const MatrixXd opIn = basis.S_decomp.leftCols(basis.n_use_in) * basis.pS_decomp.topRows(basis.n_use_in);
    const Index nExt = basis.S_decomp.cols() - basis.n_use_in;
    const MatrixXd opResid =
        MatrixXd::Identity(opIn.rows(), opIn.cols()) - opIn - basis.S_decomp.rightCols(nExt) * basis.pS_decomp.bottomRows(nExt);
    MatrixXd cleaned = MatrixXd::Zero(orig.rows(), nTotal);
    for (std::size_t idx = 0; idx < starts.size(); ++idx) {
        const Index start = starts[idx];
        const Index length = stops[idx] - start;
        VectorXd thisWindow = VectorXd::Zero(length);
        thisWindow.head(nSamples) = window;
        if (idx == starts.size() - 1) {
            for (Index offset = step; offset < length; offset += step) {
                thisWindow.tail(length - offset) += window.head(length - offset);
            }
        }
        if (idx == 0) {
            for (Index offset = nSamples - step; offset > 0; offset -= step) {
                thisWindow.head(offset) += window.tail(offset);
            }
        }
        const MatrixXd segment = orig.middleCols(start, length);
        MatrixXd processed = segment;
        if (tsssValid) {
            const MatrixXd tProj = overlap_projector(opIn * segment, opResid * segment, st_correlation);
            if (tProj.cols() > 0) {
                processed -= (segment * tProj) * tProj.transpose();
            }
        }
        cleaned.middleCols(start, length) += processed * thisWindow.asDiagonal();
    }
    MatrixXd out = data;
    const MatrixXd meg = reconstruction_operator(basis) * cleaned;
    for (std::size_t k = 0; k < basis.meg_picks.size(); ++k) {
        out.row(basis.meg_picks[k]) = meg.row(static_cast<Index>(k));
    }
    return out;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<std::pair<double, Vector3d>> mne::fit_sphere_to_headshape(const Info& info, Vector3d* origin_device)
{
    // mne.bem.get_fitting_dig(info, "auto") and _fit_sphere
    const auto points_of = [&info](std::initializer_list<int> kinds) {
        std::vector<Vector3d> points;
        for (const DigPoint& point : info.dig) {
            if (std::ranges::find(kinds, point.kind) == kinds.end()) {
                continue;
            }
            const Vector3d r(point.r[0], point.r[1], point.r[2]);
            if (!(r.z() < -1e-6 && r.y() > 1e-6)) {
                points.push_back(r);
            }
        }
        return points;
    };
    std::vector<Vector3d> points = points_of({FIFFV_POINT_EXTRA});
    if (points.size() < 4) {
        points = points_of({FIFFV_POINT_EXTRA, FIFFV_POINT_EEG});
    }
    if (points.size() < 4) {
        return std::unexpected(Error(ErrorCode::NotFound, std::format("fit_sphere_to_headshape: {} head digitization points, at least 4 required", points.size())));
    }
    if (points.size() <= 10) {
        Log::warning("fit_sphere_to_headshape: only {} head digitization points, fitting may be inaccurate", points.size());
    }
    MatrixXd a(static_cast<Index>(points.size()), 4);
    VectorXd b(a.rows());
    for (std::size_t k = 0; k < points.size(); ++k) {
        a.row(static_cast<Index>(k)) << 2.0 * points[k].transpose(), 1.0;
        // The squared norm in single precision, as MNE-Python sums the float32 digitization (separate statements:
        // no fused multiply-add)
        const Eigen::Vector3f single = points[k].cast<float>();
        const float xx = single.x() * single.x();
        const float yy = single.y() * single.y();
        const float zz = single.z() * single.z();
        const float xy = xx + yy;
        b(static_cast<Index>(k)) = static_cast<double>(xy + zz);
    }
    const VectorXd x = a.completeOrthogonalDecomposition().solve(b);
    const Vector3d origin = x.head<3>();
    const double radius = std::sqrt(origin.squaredNorm() + x(3));
    if (origin_device) {
        // apply_trans(invert_transform(dev_head_t), origin): the inverse of the single-precision transform
        const Eigen::Matrix4d headDev = info.dev_head_t.trans.cast<double>().inverse();
        *origin_device = headDev.topLeftCorner<3, 3>() * origin + headDev.topRightCorner<3, 1>();
    }
    return std::make_pair(radius, origin);
}

//=============================================================================================================

Expected<MaxwellFilter::Basis> mne::compute_maxwell_basis(const Info& info, const MaxwellFilterParams& params)
{
    MaxwellFilterParams basisParams = params;
    basisParams.cross_talk.clear();
    return decompose(info, basisParams);
}

//=============================================================================================================

Expected<MatrixXd> mne::maxwell_filter(const Info& info, const MatrixXd& data, const MaxwellFilterParams& params, Info* filtered_info)
{
    if (data.rows() != info.nchan) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("maxwell_filter: {} rows of data for {} channels", data.rows(), info.nchan)));
    }
    if (params.st_duration && !(params.st_correlation > 0.0 && params.st_correlation <= 1.0)) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("maxwell_filter: st_correlation {} (0 < st_correlation <= 1)", params.st_correlation)));
    }
    // _check_pos: the decomposition at the head position of dev_head_t as a quaternion (orthonormal), the
    // reconstruction at dev_head_t itself
    const Eigen::Matrix4d devHead = info.dev_head_t.trans.cast<double>();
    Eigen::Matrix4d position = devHead;
    position.topLeftCorner<3, 3>() = quaternion_rotation(rotation_quaternion(devHead.topLeftCorner<3, 3>()));
    Expected<MaxwellFilter::Basis> basis = decompose(info, params, position);
    if (!basis) {
        return std::unexpected(basis.error());
    }
    MatrixXd out;
    if (params.st_duration) {
        const int samples = static_cast<int>(std::nearbyint(*params.st_duration * info.sfreq));
        if (samples < 1 || samples > data.cols() + 1) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("maxwell_filter: st_duration {} s for {} s of data", *params.st_duration, static_cast<double>(data.cols()) / info.sfreq)));
        }
        out = MaxwellFilter::applyTemporal(data, *basis, samples, params.st_correlation);
    } else {
        out = MaxwellFilter::apply(data, *basis);
    }
    if (filtered_info) {
        *filtered_info = info;
        // _remove_meg_projs_comps and _reset_meg_bads
        std::vector<std::string> meg;
        for (const int pick : basis->meg_picks) {
            meg.push_back(info.ch_names[static_cast<std::size_t>(pick)]);
        }
        std::erase_if(filtered_info->projs, [&meg](const Projection& proj) {
            return std::ranges::any_of(proj.data.col_names, [&meg](const std::string& name) { return std::ranges::find(meg, name) != meg.end(); });
        });
        std::erase_if(filtered_info->bads, [&meg](const std::string& name) { return std::ranges::find(meg, name) != meg.end(); });
    }
    return out;
}
