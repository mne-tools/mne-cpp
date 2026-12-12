//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sensorfieldmapper.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Builds the dense sensor-to-surface mapping matrix and the iso-contour overlay for MEG / EEG evoked data.
 *
 * SensorFieldMapper holds the loaded @ref mne::Evoked, the
 * channel picks, the SSP projectors and the per-modality (MEG on
 * head or helmet, EEG on scalp) target surface keys. On demand it
 * calls into the @c fwd library's field-map kernel to produce a
 * dense (n_vertices x n_channels) mapping matrix that is then
 * multiplied by each time-point of the evoked data to colour the
 * target surface.
 *
 * The mapped scalar field is also contoured into a small set of
 * iso-lines (red for positive, blue for negative) that are uploaded
 * as line-strip meshes overlaid on the surface &mdash; the classic
 * MNE-Suite field-map look.
 */

#ifndef VIZ_SENSORFIELDMAPPER_H
#define VIZ_SENSORFIELDMAPPER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "viewstate.h"
#include <mne/core/evoked.h>
#include <mne/core/transform.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace mne::viz
{
class BrainSurface;
} // namespace mne::viz

namespace mne::viz
{
//=============================================================================================================
/**
 * Encapsulates sensor-to-surface field mapping for MEG and EEG sensors.
 *
 * This class owns the mapping state (evoked data, mapping matrices, channel
 * picks, contour prefixes, surface key references) and provides methods to
 * build mapping matrices and apply them to produce per-vertex field colours
 * and iso-contour meshes.
 *
 * The class operates on surface and contour surfaces stored in the caller's
 * surface map. It reads from / writes to those surfaces but does not own
 * them, keeping ownership in the BrainView.
 *
 * @brief Sensor-to-surface field mapper that interpolates MEG/EEG measurements onto cortical meshes and generates iso-contour overlays.
 *
 * @snippet ex_brain_scene/main.cpp sensor_field_mapper_usage
 */
class VIZSHARED_EXPORT SensorFieldMapper
{
public:
    //=========================================================================================================
    /**
     * Construct an empty (unloaded) mapper.
     */
    SensorFieldMapper() = default;

    //=========================================================================================================
    /**
     * Set the evoked data that supplies measurements and channel info.
     *
     * After calling this, @c isLoaded() returns @c true when non-empty.
     *
     * @param[in] evoked    The evoked dataset (contains info + data matrix).
     */
    void setEvoked(const mne::Evoked& evoked);

    //=========================================================================================================
    /** The vertices a helmet or scalp is split into at least (BrainSurface::fromBemSurface()), for its field to be
     * smooth and its contour lines round where MNE-Python interpolates the field between the vertices. @since 3.0.0 */
    static constexpr int kMinFieldVertices = 4000;

    //=========================================================================================================
    /**
     * @return @c true if evoked data has been loaded and is non-empty.
     */
    bool isLoaded() const
    {
        return m_loaded;
    }

    //=========================================================================================================
    /**
     * Set the active time point index into the evoked data matrix.
     *
     * @param[in] tp    Zero-based time index.
     */
    void setTimePoint(int tp)
    {
        m_timePoint = tp;
    }

    /**
     * @return Current time point index.
     */
    int timePoint() const
    {
        return m_timePoint;
    }

    //=========================================================================================================
    /**
     * Whether the MEG field should be mapped onto the head (BEM) surface
     * rather than the helmet surface.
     *
     * @param[in] onHead    @c true to map onto head, @c false for helmet.
     */
    void setMegFieldMapOnHead(bool onHead);

    bool megFieldMapOnHead() const
    {
        return m_megOnHead;
    }

    //=========================================================================================================
    /**
     * Set the colormap name used when painting field values.
     *
     * @param[in] name  Colormap identifier (e.g. "mne", "hot", "RdBu_r").
     */
    void setColormap(const std::string& name)
    {
        m_colormap = name;
    }

    const std::string& colormap() const
    {
        return m_colormap;
    }

    //=========================================================================================================
    /**
     * @return Const reference to the loaded evoked data.
     */
    const mne::Evoked& evoked() const
    {
        return m_evoked;
    }

    //=========================================================================================================
    /**
     * Check whether the current mapping matrices can be reused for a new
     * evoked data set (i.e., same sensor configuration: same channels,
     * same SSP projectors, same bad channels).
     *
     * @param[in] newEvoked     The candidate new evoked data.
     * @return @c true if the existing mapping is compatible, @c false if rebuild is needed.
     */
    bool hasMappingFor(const mne::Evoked& newEvoked) const;

    /**
     * @return Const reference to the MEG channel pick indices.
     */
    const Eigen::VectorXi& megPick() const
    {
        return m_megPick;
    }

    /**
     * @return Const reference to the EEG channel pick indices.
     */
    const Eigen::VectorXi& eegPick() const
    {
        return m_eegPick;
    }

    /**
     * @return Shared pointer to the MEG mapping matrix (may be null).
     */
    std::shared_ptr<Eigen::MatrixXf> megMapping() const
    {
        return m_megMapping;
    }

    /**
     * @return Shared pointer to the EEG mapping matrix (may be null).
     */
    std::shared_ptr<Eigen::MatrixXf> eegMapping() const
    {
        return m_eegMapping;
    }

    //=========================================================================================================
    /**
     * Build the MEG/EEG sensor-to-surface mapping matrices.
     *
     * Needs the caller's surface map to locate the helmet and/or head
     * surface.  Also needs the head-to-MRI transformation and whether
     * sensor transforms should be applied.  When they apply, the helmet and
     * the head surface must be in MRI coordinates, as the brain view shows
     * them; else both are in head coordinates.
     *
     * @param[in] surfaces          All surfaces keyed by name.
     * @param[in] headToMriTrans    Head → MRI coordinate transform.
     * @param[in] applySensorTrans  Whether to apply the sensor → MRI transform.
     * @return @c true on success (at least one mapping built).
     */
    bool buildMapping(const std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces,
                      const mne::Transform& headToMriTrans,
                      bool applySensorTrans);

    //=========================================================================================================
    /**
     * Apply the precomputed mapping to the current time point.
     *
     * Paints per-vertex colours onto the target surfaces and optionally
     * generates iso-contour line meshes.
     *
     * @param[in,out] surfaces      FreeSurferSurface map (contour surfaces may be added).
     * @param[in]     singleView    The single-view SubView for visibility flags.
     * @param[in]     subViews      The four multi-view SubViews.
     */
    void apply(std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces,
               const SubView& singleView,
               const std::vector<SubView>& subViews);

    //=========================================================================================================
    /**
     * @return The surface key used for the MEG mapping target.
     */
    const std::string& megSurfaceKey() const
    {
        return m_megSurfaceKey;
    }

    /**
     * @return The surface key used for the EEG mapping target.
     */
    const std::string& eegSurfaceKey() const
    {
        return m_eegSurfaceKey;
    }

    //=========================================================================================================
    // ── Static utilities ───────────────────────────────────────────────

    /**
     * Find a BEM head surface key in the given surface map.
     *
     * Looks for "bem_head" first, then any BEM surface whose tissue type
     * is @c BrainSurface::TissueSkin.
     *
     * @param[in] surfaces   Surface map keyed by surface name.
     * @return Head surface key, else the first BEM key, or an empty string if no BEM surface exists.
     */
    static std::string findHeadSurfaceKey(const std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces);

    /**
     * Find the MEG helmet surface key ("sens_surface_meg") if present.
     *
     * @param[in] surfaces   Surface map keyed by surface name.
     * @return "sens_surface_meg" if present, otherwise an empty string.
     */
    static std::string findHelmetSurfaceKey(const std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces);

    /**
     * Compute a "nice" iso-contour step given a value range and target number of ticks.
     *
     * @param[in] minVal        Lower bound of the value range.
     * @param[in] maxVal        Upper bound of the value range.
     * @param[in] targetTicks   Desired number of contour intervals.
     * @return Step of 1, 2, 5 or 10 times a power of ten, or 0 for an empty range or non-positive targetTicks.
     */
    static float contourStep(float minVal, float maxVal, int targetTicks);

    /**
     * Fit a sphere to the digitization headshape points.
     *
     * Replicates MNE-Python's ``fit_sphere_to_headshape`` (linear least-
     * squares sphere fit).  Uses FIFFV_POINT_EXTRA digitization points by
     * default; falls back to EXTRA + EEG if fewer than 4 extra points
     * exist.  Nose/face points (z < 0 && y > 0) are excluded.
     *
     * @param[in]  info      Info containing the digitization points.
     * @param[out] radius    Fitted sphere radius (metres).  May be @c nullptr.
     * @return The sphere centre in head coordinates (metres).
     *         Returns (0, 0, 0.04) if the fit cannot be performed.
     */
    static Eigen::Vector3f fitSphereOrigin(const mne::Info& info,
                                           float* radius = nullptr);

    /**
     * Compute the symmetric colour-map range [-vmax, +vmax] of each modality: vmax is the largest magnitude the
     * mapped field reaches on its surface at any time, so no time point is clipped. At the peak of the response this
     * is MNE-Python's plot_evoked_field range (the largest value at the peak it shows). The range stays fixed during
     * time scrubbing until recomputed (e.g. by switching to a new evoked data set).
     *
     * Must be called after building or reusing a mapping matrix with
     * new evoked data.  @c buildMapping() calls this automatically.
     */
    void computeNormRange();

private:
    //=========================================================================================================
    // ── Contour surface generation ─────────────────────────────────────

    /**
     * Generate or update iso-contour line meshes for a given surface.
     *
     * Three contour sets are generated per prefix: _neg, _zero, _pos.
     *
     * @param[in,out] surfaces  FreeSurferSurface map (contour meshes are created/updated here).
     * @param[in]     prefix    Key prefix for contour surfaces.
     * @param[in]     surface   The surface whose geometry is iso-contoured.
     * @param[in]     values    Per-vertex scalar values.
     * @param[in]     step      Iso-step distance.
     * @param[in]     visible   Whether contours should be shown.
     */
    void updateContourSurfaces(std::map<std::string, std::shared_ptr<BrainSurface>>& surfaces,
                               const std::string& prefix,
                               const BrainSurface& surface,
                               const std::vector<float>& values,
                               float step,
                               bool visible);

    //=========================================================================================================
    // ── Internal data ──────────────────────────────────────────────────

    mne::Evoked m_evoked;
    bool m_loaded = false;
    int m_timePoint = 0;
    bool m_megOnHead = false;
    std::string m_colormap = "mne";

    std::string m_megSurfaceKey;
    std::string m_eegSurfaceKey;
    std::string m_megContourPrefix = "sens_contour_meg";
    std::string m_eegContourPrefix = "sens_contour_eeg";

    Eigen::VectorXi m_megPick;
    Eigen::VectorXi m_eegPick;
    std::vector<Eigen::Vector3f> m_megPositions;
    std::vector<Eigen::Vector3f> m_eegPositions;
    std::shared_ptr<Eigen::MatrixXf> m_megMapping;
    std::shared_ptr<Eigen::MatrixXf> m_eegMapping;

    float m_megVmax = 0.0f; /**< Colour-map normalisation: max |mapped| over all times for MEG. */
    float m_eegVmax = 0.0f; /**< Colour-map normalisation: max |mapped| over all times for EEG. */
};

} // namespace mne::viz

#endif // VIZ_SENSORFIELDMAPPER_H
