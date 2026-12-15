//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     source_estimate.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July 2012
 * @brief    SourceEstimate value type — central source-space data container produced by every mne_inv inverse solver.
 *
 * @ref mne::SourceEstimate replaces the legacy MNE-C
 * @c mneStcDataRec record and carries the full output of an inverse
 * solution: an @c (n_sources × n_times) data matrix plus the vertex
 * indices, time origin and sample step. Beyond the dense grid it also
 * holds the optional focal-dipole list (@ref mne::FocalDipole), coupling
 * groups (@ref mne::SourceCoupling) and pairwise connectivity layers
 * (@ref mne::SourceConnectivity), so a single value can represent the output of
 * MNE / dSPM / sLORETA, RAP-MUSIC, MxNE or DICS without losing
 * algorithm-specific by-products. The class implements STC / W binary
 * I/O (round-trip compatible with MNE-Python and MNE-C), label-based
 * slicing via @c mne::Label and copy / reduce / scale operations
 * needed by the visualisation and analysis pipelines.
 */

#ifndef INV_SOURCE_ESTIMATE_H
#define INV_SOURCE_ESTIMATE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_global.h"
#include "inv_types.h"
#include "focal_dipole.h"
#include "source_coupling.h"
#include "source_connectivity.h"
#include <mne/fs/label.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/base/error.h>
#include <mne/base/strong_index.h>
#include <mne/core/position_set.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Central source-space container produced by every mne_inv inverse solver.
 * Carries the dense @c (n_sources × n_times) data matrix plus vertex
 * indices, time origin and step, and optional focal dipoles, coupling
 * groups and connectivity layers so one value can represent the output
 * of any algorithm in mne_inv. Replaces @c mneStcDataRec of MNE-C and
 * implements round-trip STC / W binary I/O with mne-python and mne-c.
 *
 * @brief Source-space inverse-solution container with dense grid plus optional focal-dipole, coupling and connectivity layers.
 *
 * @snippet ex_inv_api/main.cpp inv_minimum_norm_usage
 *
 * @snippet ex_inv_api/main.cpp inv_source_estimate_io_usage
 */
class INVSHARED_EXPORT SourceEstimate
{
public:
    /** Constructs an empty source estimate. */
    SourceEstimate() = default;

    //=========================================================================================================
    /**
     * Constructs a source estimate from its data.
     *
     * @param[in] data       Source amplitudes (sources x time points).
     * @param[in] vertices   The vertex of each row of @p data.
     * @param[in] tmin       Time of the first sample in seconds.
     * @param[in] tstep      Time between samples in seconds.
     */
    SourceEstimate(Eigen::MatrixXd data, std::vector<mne::VertexIndex> vertices, float tmin, float tstep);

    //=========================================================================================================
    /**
     * Reads an .stc file like read(); throws mne::Error if it cannot.
     *
     * @param[in] path   The .stc file.
     */
    explicit SourceEstimate(const std::filesystem::path& path);

    //=========================================================================================================
    /**
     * Reads an .stc file, as mne.read_source_estimate does for one hemisphere.
     *
     * @param[in] path   The .stc file.
     *
     * @return The source estimate, or why the file cannot be read: Io if it cannot be opened, Format if
     *         it ends before the data its header announces.
     */
    [[nodiscard]] static mne::Expected<SourceEstimate> read(const std::filesystem::path& path);

    //=========================================================================================================
    /**
     * Writes the estimate as an .stc file, as MNE-C's mne_write_stc_file and mne.SourceEstimate.save do.
     *
     * @param[in] path   The .stc file.
     *
     * @return Nothing, or why the file cannot be written (Io).
     */
    [[nodiscard]] mne::Expected<void> write(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * Writes a surface estimate as the "<base>-lh.stc" and "<base>-rh.stc" pair mne.read_source_estimate
     * expects, splitting at n_vertices_lh.
     *
     * @param[in] base   Path without the "-lh.stc"/"-rh.stc" suffix; a trailing "-lh.stc", "-rh.stc" or
     *                   ".stc" is dropped.
     *
     * @return Nothing, or why the pair cannot be written: Format if the split point is unknown or the
     *         data do not match the vertices, Io if a file cannot be written.
     */
    [[nodiscard]] mne::Expected<void> write_hemisphere_pair(const std::filesystem::path& base) const;

    //=========================================================================================================
    /**
     * Reads a .w file (one value per vertex), as mne.read_w does.
     *
     * @param[in] path   The .w file.
     *
     * @return A single-column source estimate, or why the file cannot be read (Io or Format).
     */
    [[nodiscard]] static mne::Expected<SourceEstimate> read_w(const std::filesystem::path& path);

    //=========================================================================================================
    /**
     * Writes the first time point as a .w file, as mne.write_w does.
     *
     * @param[in] path   The .w file.
     *
     * @return Nothing, or why the file cannot be written: Format if the estimate is empty, Io otherwise.
     */
    [[nodiscard]] mne::Expected<void> write_w(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * Writes the estimate as CSV: a header line with the vertex indices, then one row per time point whose
     * first column is the time in seconds. Numbers are written in the shortest form that reads back to the
     * same value.
     *
     * @param[in] path     Output file path.
     * @param[in] delim    Delimiter character (default comma).
     *
     * @return true if successful.
     *
     * @since 2.2.1
     */
    [[nodiscard]] bool write_csv(const std::filesystem::path& path, char delim = ',') const;

    //=========================================================================================================
    /**
     * Reads an estimate written by write_csv().
     *
     * @param[in] path     Input file path.
     * @param[in] delim    Delimiter character (default comma).
     *
     * @return Source estimate; empty if the file cannot be read, a field is not a number or a row does not
     *         hold one value per vertex.
     *
     * @since 2.2.1
     */
    static SourceEstimate read_csv(const std::filesystem::path& path, char delim = ',');

    //=========================================================================================================
    /**
     * Writes the data as a tab-separated matrix (n_vertices x n_times) without header, for easy import.
     *
     * @param[in] path     Output file path.
     *
     * @return true if successful.
     *
     * @since 2.2.1
     */
    [[nodiscard]] bool write_matrix(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * Resets to an empty estimate.
     */
    void clear();

    //=========================================================================================================
    /**
     * @param[in] start   First sample.
     * @param[in] n       Number of samples.
     *
     * @return The estimate restricted to samples [start, start + n), its tmin moved to the first of them.
     */
    SourceEstimate reduce(int start, int n) const;

    /** @return Whether the estimate holds no time axis. */
    bool empty() const
    {
        return tstep == -1;
    }

    /** @return The number of time samples. */
    int samples() const
    {
        return static_cast<int>(data.cols());
    }

    //=========================================================================================================
    /**
     * The hemisphere of each row: the rows of the right hemisphere follow the nVerticesLh rows of the left one, or,
     * when nVerticesLh is unknown, start where the vertices restart (vertex numbers ascend within a hemisphere).
     *
     * @return 0 (left) or 1 (right) per row.
     *
     * @since 3.0.0
     */
    std::vector<int> row_hemispheres() const;

    /**
     * @param[in] labels   The labels.
     *
     * @return The rows whose vertex lies inside a label of its hemisphere, in row order; for a clustered estimate the
     *         clusters of the labels, whose centroids lie inside them; the hemispheres as row_hemispheres().
     */
    std::vector<mne::SourceIndex> indices_by_label(std::span<const mne::Label> labels) const;

    /** @return Whether the estimate holds grid data (distributed methods or RAP-MUSIC amplitudes). */
    bool has_grid_data() const
    {
        return data.size() > 0;
    }

    /** @return Whether the estimate holds correlated source groups (e.g. RAP-MUSIC pairs). */
    bool has_couplings() const
    {
        return !couplings.empty();
    }

    /** @return Whether the estimate holds off-grid focal dipoles. */
    bool has_focal_dipoles() const
    {
        return !focalDipoles.empty();
    }

    /** @return Whether the estimate carries explicit source positions (discrete source space). */
    bool has_positions() const
    {
        return !positions.empty();
    }

    /** @return Whether the estimate holds connectivity results. */
    bool has_connectivity() const
    {
        return !connectivity.empty();
    }

    Eigen::MatrixXd data;                   /**< Source amplitudes (sources x time points). */
    std::vector<mne::VertexIndex> vertices; /**< Vertex of each row; for a clustered estimate the centroid of the row's cluster. */
    Eigen::RowVectorXf times;               /**< Time of each sample in seconds. */
    float tmin = 0.0f;                      /**< Time of the first sample in seconds. */
    float tstep = -1.0f;                    /**< Time between samples in seconds; -1 for an empty estimate. */
    int nVerticesLh = -1;                   /**< Number of leading rows from the left hemisphere; -1 when unknown, as for non-surface source spaces. */
    std::vector<int> spaceSizes;            /**< Number of vertices of each source space, in the order of vertices (lh and rh of a surface, then the volumes of a mixed source space); empty when unknown. @since 3.0.0 */
    std::string subject;                    /**< The FreeSurfer subject of the source space; empty when unknown. @since 3.0.0 */

    InverseMethod method = InverseMethod::Unknown;                  /**< The inverse method that produced this estimate. */
    SourceSpaceType sourceSpaceType = SourceSpaceType::Unknown;     /**< Source space type (surface, volume, mixed, discrete). */
    SourceOrientation orientationType = SourceOrientation::Unknown; /**< Orientation constraint used (fixed, free, loose). */

    mne::PositionSet positions;                   /**< Positions of the sources, one row per source, in their frame (head coordinates for a dipole fit); empty when they live in a source space. */
    std::vector<SourceCoupling> couplings;        /**< Correlated source groups overlaid on the grid. */
    std::vector<FocalDipole> focalDipoles;        /**< Off-grid focal dipoles (ECD results). */
    std::vector<SourceConnectivity> connectivity; /**< Pairwise connectivity between sources (one per metric / frequency band). */

private:
    /** Recomputes times from tmin, tstep and the number of samples. */
    void update_times();
};

} //NAMESPACE

#endif // INV_SOURCE_ESTIMATE_H
