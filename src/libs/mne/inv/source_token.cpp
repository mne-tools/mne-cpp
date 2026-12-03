//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_token.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Implementation of the @ref mne::tokenize / @ref mne::from_tokens free functions.
 *
 * Walks the @ref SourceEstimate in canonical order — metadata,
 * positions, dense grid, coupling groups, focal dipoles, connectivity
 * layers — emitting structural tokens around each section so the parser
 * can re-section the stream without look-ahead. Continuous values
 * (amplitudes, positions, times, correlations) are paired with their
 * @ref SourceTokenId in the @c value field of @ref SourceToken; structural
 * tokens leave it at zero. The inverse path is a single-pass state
 * machine that rebuilds each layer as its @c *Begin / @c *End brackets
 * are consumed.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_token.h"

#include "source_estimate.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// LOCAL HELPERS — enum ↔ token mapping
//=============================================================================================================

namespace
{

SourceTokenId methodToTokenId(InverseMethod m)
{
    switch (m) {
        case InverseMethod::MNE:
            return SourceTokenId::MethodMNE;
        case InverseMethod::dSPM:
            return SourceTokenId::MethodDSPM;
        case InverseMethod::sLORETA:
            return SourceTokenId::MethodSLORETA;
        case InverseMethod::eLORETA:
            return SourceTokenId::MethodELORETA;
        case InverseMethod::LCMV:
            return SourceTokenId::MethodLCMV;
        case InverseMethod::DICS:
            return SourceTokenId::MethodDICS;
        case InverseMethod::SAM:
            return SourceTokenId::MethodSAM;
        case InverseMethod::MixedNorm:
            return SourceTokenId::MethodMixedNorm;
        case InverseMethod::GammaMAP:
            return SourceTokenId::MethodGammaMAP;
        case InverseMethod::DipoleFit:
            return SourceTokenId::MethodDipoleFit;
        case InverseMethod::RapMusic:
            return SourceTokenId::MethodRapMusic;
        case InverseMethod::PwlRapMusic:
            return SourceTokenId::MethodPwlRapMusic;
        default:
            return SourceTokenId::MethodUnknown;
    }
}

InverseMethod tokenIdToMethod(SourceTokenId id)
{
    switch (id) {
        case SourceTokenId::MethodMNE:
            return InverseMethod::MNE;
        case SourceTokenId::MethodDSPM:
            return InverseMethod::dSPM;
        case SourceTokenId::MethodSLORETA:
            return InverseMethod::sLORETA;
        case SourceTokenId::MethodELORETA:
            return InverseMethod::eLORETA;
        case SourceTokenId::MethodLCMV:
            return InverseMethod::LCMV;
        case SourceTokenId::MethodDICS:
            return InverseMethod::DICS;
        case SourceTokenId::MethodSAM:
            return InverseMethod::SAM;
        case SourceTokenId::MethodMixedNorm:
            return InverseMethod::MixedNorm;
        case SourceTokenId::MethodGammaMAP:
            return InverseMethod::GammaMAP;
        case SourceTokenId::MethodDipoleFit:
            return InverseMethod::DipoleFit;
        case SourceTokenId::MethodRapMusic:
            return InverseMethod::RapMusic;
        case SourceTokenId::MethodPwlRapMusic:
            return InverseMethod::PwlRapMusic;
        default:
            return InverseMethod::Unknown;
    }
}

SourceTokenId spaceToTokenId(SourceSpaceType s)
{
    switch (s) {
        case SourceSpaceType::Surface:
            return SourceTokenId::SpaceSurface;
        case SourceSpaceType::Volume:
            return SourceTokenId::SpaceVolume;
        case SourceSpaceType::Mixed:
            return SourceTokenId::SpaceMixed;
        case SourceSpaceType::Discrete:
            return SourceTokenId::SpaceDiscrete;
        default:
            return SourceTokenId::SpaceUnknown;
    }
}

SourceSpaceType tokenIdToSpace(SourceTokenId id)
{
    switch (id) {
        case SourceTokenId::SpaceSurface:
            return SourceSpaceType::Surface;
        case SourceTokenId::SpaceVolume:
            return SourceSpaceType::Volume;
        case SourceTokenId::SpaceMixed:
            return SourceSpaceType::Mixed;
        case SourceTokenId::SpaceDiscrete:
            return SourceSpaceType::Discrete;
        default:
            return SourceSpaceType::Unknown;
    }
}

SourceTokenId orientToTokenId(SourceOrientation o)
{
    switch (o) {
        case SourceOrientation::Fixed:
            return SourceTokenId::OrientFixed;
        case SourceOrientation::Free:
            return SourceTokenId::OrientFree;
        case SourceOrientation::Loose:
            return SourceTokenId::OrientLoose;
        default:
            return SourceTokenId::OrientUnknown;
    }
}

SourceOrientation tokenIdToOrient(SourceTokenId id)
{
    switch (id) {
        case SourceTokenId::OrientFixed:
            return SourceOrientation::Fixed;
        case SourceTokenId::OrientFree:
            return SourceOrientation::Free;
        case SourceTokenId::OrientLoose:
            return SourceOrientation::Loose;
        default:
            return SourceOrientation::Unknown;
    }
}

SourceTokenId measureToTokenId(const std::string& m)
{
    if (m == "coh")
        return SourceTokenId::MeasCoh;
    if (m == "imcoh")
        return SourceTokenId::MeasImCoh;
    if (m == "plv")
        return SourceTokenId::MeasPlv;
    if (m == "pli")
        return SourceTokenId::MeasPli;
    if (m == "wpli")
        return SourceTokenId::MeasWpli;
    if (m == "granger")
        return SourceTokenId::MeasGranger;
    if (m == "pdc")
        return SourceTokenId::MeasPdc;
    if (m == "dtf")
        return SourceTokenId::MeasDtf;
    if (m == "correlation")
        return SourceTokenId::MeasCorrelation;
    if (m == "crosscorrelation")
        return SourceTokenId::MeasCrossCorr;
    return SourceTokenId::MeasOther;
}

std::string tokenIdToMeasure(SourceTokenId id)
{
    switch (id) {
        case SourceTokenId::MeasCoh:
            return "coh";
        case SourceTokenId::MeasImCoh:
            return "imcoh";
        case SourceTokenId::MeasPlv:
            return "plv";
        case SourceTokenId::MeasPli:
            return "pli";
        case SourceTokenId::MeasWpli:
            return "wpli";
        case SourceTokenId::MeasGranger:
            return "granger";
        case SourceTokenId::MeasPdc:
            return "pdc";
        case SourceTokenId::MeasDtf:
            return "dtf";
        case SourceTokenId::MeasCorrelation:
            return "correlation";
        case SourceTokenId::MeasCrossCorr:
            return "crosscorrelation";
        default:
            return "";
    }
}

// Check whether a token ID falls in the method label range
bool isMethodToken(SourceTokenId id)
{
    int v = static_cast<int>(id);
    return v >= 100 && v <= 112;
}

// Check whether a token ID falls in the source-space label range
bool isSpaceToken(SourceTokenId id)
{
    int v = static_cast<int>(id);
    return v >= 150 && v <= 154;
}

// Check whether a token ID falls in the orientation label range
bool isOrientToken(SourceTokenId id)
{
    int v = static_cast<int>(id);
    return v >= 170 && v <= 173;
}

// Check whether a token ID falls in the connectivity measure label range
bool isMeasureToken(SourceTokenId id)
{
    int v = static_cast<int>(id);
    return v >= 300 && v <= 310;
}

// Compute sub-sampling stride
int stride(int total, int max)
{
    if (max <= 0 || max >= total)
        return 1;
    return (total + max - 1) / max; // ceiling, so at most max entries are kept
}

} // anonymous namespace

namespace mne
{

//=============================================================================================================
// TOKENIZE
//=============================================================================================================

std::vector<SourceToken> tokenize(const SourceEstimate& estimate, const SourceTokenizeOptions& options)
{
    std::vector<SourceToken> tokens;

    // Rough capacity estimate to avoid excessive reallocations
    int nSrc = static_cast<int>(estimate.data.rows());
    int nTimes = static_cast<int>(estimate.data.cols());
    int srcStride = stride(nSrc, options.maxSources);
    int timeStride = stride(nTimes, options.maxTimePoints);
    int effSrc = (nSrc + srcStride - 1) / srcStride;
    int effTime = (nTimes + timeStride - 1) / timeStride;

    size_t est = 10; // structural overhead
    if (options.includeGridData && estimate.has_grid_data())
        est += static_cast<size_t>(effSrc) * (1 + effTime) + effSrc + 6;
    est += estimate.focalDipoles.size() * 16;
    est += estimate.couplings.size() * 20;
    est += estimate.connectivity.size() * 10;
    if (estimate.has_positions())
        est += static_cast<size_t>(estimate.positions.rows()) * 3 + 2;
    tokens.reserve(est);

    // --- BOS ---
    tokens.emplace_back(SourceTokenId::Bos);

    // --- Metadata ---
    tokens.emplace_back(SourceTokenId::MetaBegin);
    tokens.emplace_back(methodToTokenId(estimate.method));
    tokens.emplace_back(spaceToTokenId(estimate.sourceSpaceType));
    tokens.emplace_back(orientToTokenId(estimate.orientationType));
    tokens.emplace_back(SourceTokenId::MetaEnd);

    // --- Grid data ---
    if (options.includeGridData && estimate.has_grid_data()) {
        tokens.emplace_back(SourceTokenId::GridBegin);
        tokens.emplace_back(SourceTokenId::NSources, static_cast<float>(effSrc));
        tokens.emplace_back(SourceTokenId::NTimes, static_cast<float>(effTime));
        tokens.emplace_back(SourceTokenId::TimeVal, estimate.tmin);
        tokens.emplace_back(SourceTokenId::TStep, estimate.tstep * static_cast<float>(timeStride));

        // Vertex indices
        for (int s = 0; s < nSrc; s += srcStride)
            tokens.emplace_back(SourceTokenId::Vertex, static_cast<float>(estimate.vertices[s]));

        // Amplitude data row by row
        for (int s = 0; s < nSrc; s += srcStride) {
            tokens.emplace_back(SourceTokenId::GridRow);
            for (int t = 0; t < nTimes; t += timeStride)
                tokens.emplace_back(SourceTokenId::Amplitude, static_cast<float>(estimate.data(s, t)));
        }
        tokens.emplace_back(SourceTokenId::GridEnd);
    }

    // --- Positions ---
    if (options.includePositions && estimate.has_positions()) {
        tokens.emplace_back(SourceTokenId::PosBegin);
        int nPos = static_cast<int>(estimate.positions.rows());
        for (int i = 0; i < nPos; i += srcStride) {
            tokens.emplace_back(SourceTokenId::PosX, estimate.positions(i, 0));
            tokens.emplace_back(SourceTokenId::PosY, estimate.positions(i, 1));
            tokens.emplace_back(SourceTokenId::PosZ, estimate.positions(i, 2));
        }
        tokens.emplace_back(SourceTokenId::PosEnd);
    }

    // --- Couplings ---
    if (options.includeCouplings && estimate.has_couplings()) {
        tokens.emplace_back(SourceTokenId::CouplingBegin);
        tokens.emplace_back(SourceTokenId::NGroups, static_cast<float>(estimate.couplings.size()));

        for (const auto& grp : estimate.couplings) {
            tokens.emplace_back(SourceTokenId::GroupBegin);
            tokens.emplace_back(SourceTokenId::TimeVal, grp.tmin);
            tokens.emplace_back(SourceTokenId::TimeVal, grp.tmax);
            tokens.emplace_back(SourceTokenId::NIndices, static_cast<float>(grp.gridIndices.size()));

            for (size_t k = 0; k < grp.gridIndices.size(); ++k) {
                tokens.emplace_back(SourceTokenId::GridIndex, static_cast<float>(grp.gridIndices[k]));
                if (k < grp.moments.size()) {
                    tokens.emplace_back(SourceTokenId::MomX, static_cast<float>(grp.moments[k].x()));
                    tokens.emplace_back(SourceTokenId::MomY, static_cast<float>(grp.moments[k].y()));
                    tokens.emplace_back(SourceTokenId::MomZ, static_cast<float>(grp.moments[k].z()));
                }
            }

            // Upper-triangle of N×N correlation matrix
            int n = static_cast<int>(grp.gridIndices.size());
            for (int r = 0; r < n && r < grp.correlations.rows(); ++r)
                for (int c = r; c < n && c < grp.correlations.cols(); ++c)
                    tokens.emplace_back(SourceTokenId::Correlation, static_cast<float>(grp.correlations(r, c)));

            tokens.emplace_back(SourceTokenId::GroupEnd);
        }
        tokens.emplace_back(SourceTokenId::CouplingEnd);
    }

    // --- Focal dipoles ---
    if (options.includeFocalDipoles && estimate.has_focal_dipoles()) {
        tokens.emplace_back(SourceTokenId::FocalBegin);
        tokens.emplace_back(SourceTokenId::NDipoles, static_cast<float>(estimate.focalDipoles.size()));

        for (const auto& dip : estimate.focalDipoles) {
            tokens.emplace_back(SourceTokenId::DipoleBegin);
            tokens.emplace_back(SourceTokenId::TimeVal, dip.tmin);
            tokens.emplace_back(SourceTokenId::TimeVal, dip.tmax);
            tokens.emplace_back(SourceTokenId::PosX, dip.position.x());
            tokens.emplace_back(SourceTokenId::PosY, dip.position.y());
            tokens.emplace_back(SourceTokenId::PosZ, dip.position.z());
            tokens.emplace_back(SourceTokenId::MomX, dip.moment.x());
            tokens.emplace_back(SourceTokenId::MomY, dip.moment.y());
            tokens.emplace_back(SourceTokenId::MomZ, dip.moment.z());
            tokens.emplace_back(SourceTokenId::GridIndex, static_cast<float>(dip.gridIndex));
            tokens.emplace_back(SourceTokenId::Goodness, dip.goodness);
            tokens.emplace_back(SourceTokenId::ChiSquared, dip.khi2);
            tokens.emplace_back(SourceTokenId::NFreeDof, static_cast<float>(dip.nfree));
            tokens.emplace_back(dip.valid ? SourceTokenId::ValidTrue : SourceTokenId::ValidFalse);
            tokens.emplace_back(SourceTokenId::DipoleEnd);
        }
        tokens.emplace_back(SourceTokenId::FocalEnd);
    }

    // --- Connectivity ---
    if (options.includeConnectivity && estimate.has_connectivity()) {
        tokens.emplace_back(SourceTokenId::ConnBegin);
        tokens.emplace_back(SourceTokenId::NMeasures, static_cast<float>(estimate.connectivity.size()));

        for (const auto& conn : estimate.connectivity) {
            tokens.emplace_back(SourceTokenId::ConnEntryBegin);
            tokens.emplace_back(measureToTokenId(conn.measure));
            tokens.emplace_back(conn.directed ? SourceTokenId::DirectedTrue : SourceTokenId::DirectedFalse);
            tokens.emplace_back(SourceTokenId::FreqVal, conn.fmin);
            tokens.emplace_back(SourceTokenId::FreqVal, conn.fmax);
            tokens.emplace_back(SourceTokenId::TimeVal, conn.tmin);
            tokens.emplace_back(SourceTokenId::TimeVal, conn.tmax);

            int n = static_cast<int>(conn.matrix.rows());
            tokens.emplace_back(SourceTokenId::NSources, static_cast<float>(n));
            for (int r = 0; r < n; ++r)
                for (int c = 0; c < n; ++c)
                    tokens.emplace_back(SourceTokenId::ConnValue, static_cast<float>(conn.matrix(r, c)));

            tokens.emplace_back(SourceTokenId::ConnEntryEnd);
        }
        tokens.emplace_back(SourceTokenId::ConnEnd);
    }

    // --- EOS ---
    tokens.emplace_back(SourceTokenId::Eos);
    return tokens;
}

//=============================================================================================================
// FROM TOKENS — reconstruct SourceEstimate from a token sequence
//=============================================================================================================

SourceEstimate from_tokens(const std::vector<SourceToken>& tokens)
{
    SourceEstimate est;
    size_t pos = 0;
    const size_t len = tokens.size();

    auto advance = [&]() -> const SourceToken& {
        return tokens[pos++];
    };

    auto peek = [&]() -> SourceTokenId {
        return (pos < len) ? tokens[pos].id : SourceTokenId::Eos;
    };

    // Skip BOS
    if (pos < len && tokens[pos].id == SourceTokenId::Bos)
        ++pos;

    while (pos < len && tokens[pos].id != SourceTokenId::Eos) {
        const SourceToken& tok = tokens[pos];

        // --- Metadata ---
        if (tok.id == SourceTokenId::MetaBegin) {
            ++pos;
            while (pos < len && peek() != SourceTokenId::MetaEnd) {
                if (isMethodToken(peek()))
                    est.method = tokenIdToMethod(advance().id);
                else if (isSpaceToken(peek()))
                    est.sourceSpaceType = tokenIdToSpace(advance().id);
                else if (isOrientToken(peek()))
                    est.orientationType = tokenIdToOrient(advance().id);
                else
                    ++pos;
            }
            if (pos < len)
                ++pos; // skip MetaEnd
        }

        // --- Grid data ---
        else if (tok.id == SourceTokenId::GridBegin) {
            ++pos;
            std::vector<int> verts;
            std::vector<std::vector<float>> rows;

            while (pos < len && peek() != SourceTokenId::GridEnd) {
                const SourceToken& g = tokens[pos];

                if (g.id == SourceTokenId::NSources) {
                    ++pos;
                } else if (g.id == SourceTokenId::NTimes) {
                    ++pos;
                } else if (g.id == SourceTokenId::TimeVal && est.tmin == 0 && est.tstep == -1) {
                    est.tmin = g.value;
                    ++pos;
                } else if (g.id == SourceTokenId::TStep) {
                    est.tstep = g.value;
                    ++pos;
                } else if (g.id == SourceTokenId::TimeVal) {
                    // Second TimeVal inside grid is still tmin if tstep wasn't set yet
                    ++pos;
                } else if (g.id == SourceTokenId::Vertex) {
                    verts.push_back(static_cast<int>(g.value));
                    ++pos;
                } else if (g.id == SourceTokenId::GridRow) {
                    ++pos;
                    std::vector<float> row;
                    while (pos < len && tokens[pos].id == SourceTokenId::Amplitude) {
                        row.push_back(tokens[pos].value);
                        ++pos;
                    }
                    rows.push_back(std::move(row));
                } else {
                    ++pos;
                }
            }
            if (pos < len)
                ++pos; // skip GridEnd

            // Fill Eigen structures
            int effSrc = static_cast<int>(rows.size());
            int effTime = effSrc > 0 ? static_cast<int>(rows[0].size()) : 0;
            if (effSrc > 0 && effTime > 0) {
                est.data = MatrixXd(effSrc, effTime);
                for (int s = 0; s < effSrc; ++s)
                    for (int t = 0; t < effTime && t < static_cast<int>(rows[s].size()); ++t)
                        est.data(s, t) = static_cast<double>(rows[s][t]);
            }
            est.vertices = VectorXi(static_cast<int>(verts.size()));
            for (int i = 0; i < static_cast<int>(verts.size()); ++i)
                est.vertices[i] = verts[i];
        }

        // --- Positions ---
        else if (tok.id == SourceTokenId::PosBegin) {
            ++pos;
            std::vector<Vector3f> posVec;
            while (pos + 2 < len && peek() != SourceTokenId::PosEnd) {
                if (tokens[pos].id == SourceTokenId::PosX) {
                    Vector3f p;
                    p.x() = tokens[pos].value;
                    p.y() = tokens[pos + 1].value;
                    p.z() = tokens[pos + 2].value;
                    posVec.push_back(p);
                    pos += 3;
                } else {
                    ++pos;
                }
            }
            if (pos < len)
                ++pos; // skip PosEnd

            est.positions = MatrixX3f(static_cast<int>(posVec.size()), 3);
            for (int i = 0; i < static_cast<int>(posVec.size()); ++i)
                est.positions.row(i) = posVec[i].transpose();
        }

        // --- Couplings ---
        else if (tok.id == SourceTokenId::CouplingBegin) {
            ++pos;
            if (pos < len && tokens[pos].id == SourceTokenId::NGroups)
                ++pos; // skip count

            while (pos < len && peek() != SourceTokenId::CouplingEnd) {
                if (peek() == SourceTokenId::GroupBegin) {
                    ++pos;
                    SourceCoupling grp;
                    int timeIdx = 0;

                    while (pos < len && peek() != SourceTokenId::GroupEnd) {
                        const SourceToken& ct = tokens[pos];
                        if (ct.id == SourceTokenId::TimeVal) {
                            if (timeIdx++ == 0)
                                grp.tmin = ct.value;
                            else
                                grp.tmax = ct.value;
                            ++pos;
                        } else if (ct.id == SourceTokenId::NIndices) {
                            ++pos;
                        } else if (ct.id == SourceTokenId::GridIndex) {
                            grp.gridIndices.push_back(static_cast<int>(ct.value));
                            ++pos;
                        } else if (ct.id == SourceTokenId::MomX && pos + 2 < len) {
                            Vector3d m;
                            m.x() = static_cast<double>(tokens[pos].value);
                            m.y() = static_cast<double>(tokens[pos + 1].value);
                            m.z() = static_cast<double>(tokens[pos + 2].value);
                            grp.moments.push_back(m);
                            pos += 3;
                        } else if (ct.id == SourceTokenId::Correlation) {
                            // Reconstruct upper-triangle
                            int n = static_cast<int>(grp.gridIndices.size());
                            if (n > 0 && grp.correlations.size() == 0) {
                                grp.correlations = MatrixXd::Zero(n, n);
                                for (int r = 0; r < n; ++r) {
                                    for (int c = r; c < n && pos < len && tokens[pos].id == SourceTokenId::Correlation; ++c) {
                                        double v = static_cast<double>(tokens[pos].value);
                                        grp.correlations(r, c) = v;
                                        grp.correlations(c, r) = v;
                                        ++pos;
                                    }
                                }
                            } else {
                                ++pos;
                            }
                        } else {
                            ++pos;
                        }
                    }
                    if (pos < len)
                        ++pos; // skip GroupEnd
                    est.couplings.push_back(std::move(grp));
                } else {
                    ++pos;
                }
            }
            if (pos < len)
                ++pos; // skip CouplingEnd
        }

        // --- Focal dipoles ---
        else if (tok.id == SourceTokenId::FocalBegin) {
            ++pos;
            if (pos < len && tokens[pos].id == SourceTokenId::NDipoles)
                ++pos;

            while (pos < len && peek() != SourceTokenId::FocalEnd) {
                if (peek() == SourceTokenId::DipoleBegin) {
                    ++pos;
                    FocalDipole dip;
                    int timeIdx = 0;

                    while (pos < len && peek() != SourceTokenId::DipoleEnd) {
                        const SourceToken& dt = tokens[pos];
                        if (dt.id == SourceTokenId::TimeVal) {
                            if (timeIdx == 0)
                                dip.tmin = dt.value;
                            else
                                dip.tmax = dt.value;
                            ++timeIdx;
                            ++pos;
                        } else if (dt.id == SourceTokenId::PosX) {
                            dip.position.x() = dt.value;
                            ++pos;
                        } else if (dt.id == SourceTokenId::PosY) {
                            dip.position.y() = dt.value;
                            ++pos;
                        } else if (dt.id == SourceTokenId::PosZ) {
                            dip.position.z() = dt.value;
                            ++pos;
                        } else if (dt.id == SourceTokenId::MomX) {
                            dip.moment.x() = dt.value;
                            ++pos;
                        } else if (dt.id == SourceTokenId::MomY) {
                            dip.moment.y() = dt.value;
                            ++pos;
                        } else if (dt.id == SourceTokenId::MomZ) {
                            dip.moment.z() = dt.value;
                            ++pos;
                        } else if (dt.id == SourceTokenId::GridIndex) {
                            dip.gridIndex = static_cast<int>(dt.value);
                            ++pos;
                        } else if (dt.id == SourceTokenId::Goodness) {
                            dip.goodness = dt.value;
                            ++pos;
                        } else if (dt.id == SourceTokenId::ChiSquared) {
                            dip.khi2 = dt.value;
                            ++pos;
                        } else if (dt.id == SourceTokenId::NFreeDof) {
                            dip.nfree = static_cast<int>(dt.value);
                            ++pos;
                        } else if (dt.id == SourceTokenId::ValidTrue) {
                            dip.valid = true;
                            ++pos;
                        } else if (dt.id == SourceTokenId::ValidFalse) {
                            dip.valid = false;
                            ++pos;
                        } else {
                            ++pos;
                        }
                    }
                    if (pos < len)
                        ++pos; // skip DipoleEnd
                    est.focalDipoles.push_back(dip);
                } else {
                    ++pos;
                }
            }
            if (pos < len)
                ++pos; // skip FocalEnd
        }

        // --- Connectivity ---
        else if (tok.id == SourceTokenId::ConnBegin) {
            ++pos;
            if (pos < len && tokens[pos].id == SourceTokenId::NMeasures)
                ++pos;

            while (pos < len && peek() != SourceTokenId::ConnEnd) {
                if (peek() == SourceTokenId::ConnEntryBegin) {
                    ++pos;
                    SourceConnectivity conn;
                    int n = 0;
                    int freqIdx = 0, timeIdx = 0;

                    while (pos < len && peek() != SourceTokenId::ConnEntryEnd) {
                        const SourceToken& ct = tokens[pos];
                        if (isMeasureToken(ct.id)) {
                            conn.measure = tokenIdToMeasure(ct.id);
                            ++pos;
                        } else if (ct.id == SourceTokenId::DirectedTrue) {
                            conn.directed = true;
                            ++pos;
                        } else if (ct.id == SourceTokenId::DirectedFalse) {
                            conn.directed = false;
                            ++pos;
                        } else if (ct.id == SourceTokenId::FreqVal) {
                            if (freqIdx == 0)
                                conn.fmin = ct.value;
                            else
                                conn.fmax = ct.value;
                            ++freqIdx;
                            ++pos;
                        } else if (ct.id == SourceTokenId::TimeVal) {
                            if (timeIdx == 0)
                                conn.tmin = ct.value;
                            else
                                conn.tmax = ct.value;
                            ++timeIdx;
                            ++pos;
                        } else if (ct.id == SourceTokenId::NSources) {
                            n = static_cast<int>(ct.value);
                            ++pos;
                        } else if (ct.id == SourceTokenId::ConnValue && n > 0) {
                            conn.matrix = MatrixXd(n, n);
                            for (int r = 0; r < n; ++r)
                                for (int c = 0; c < n && pos < len && tokens[pos].id == SourceTokenId::ConnValue; ++c, ++pos)
                                    conn.matrix(r, c) = static_cast<double>(tokens[pos].value);
                        } else {
                            ++pos;
                        }
                    }
                    if (pos < len)
                        ++pos; // skip ConnEntryEnd
                    est.connectivity.push_back(std::move(conn));
                } else {
                    ++pos;
                }
            }
            if (pos < len)
                ++pos; // skip ConnEnd
        }

        else {
            ++pos; // skip unrecognised tokens
        }
    }

    // Rebuild times vector
    if (est.data.cols() > 0 && est.tstep > 0) {
        est.times = RowVectorXf(est.data.cols());
        est.times[0] = est.tmin;
        for (int i = 1; i < est.times.size(); ++i)
            est.times[i] = est.times[i - 1] + est.tstep;
    }

    return est;
}

} // namespace mne
