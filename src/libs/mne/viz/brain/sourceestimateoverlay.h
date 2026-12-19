//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sourceestimateoverlay.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Colour-mapped source-time-course overlay that interpolates STC activation onto a cortical mesh and uploads per-vertex RGBA.
 *
 * SourceEstimateOverlay loads a pair of @c .stc files (one per
 * hemisphere), holds the source-time-course matrix and the sparse
 * vertex interpolation matrix produced by @ref mne::viz::GeometryInfo /
 * @ref mne::viz::MeshInterpolation, and for any given time index multiplies the
 * two to obtain a per-vertex activation vector.
 *
 * The vector is then mapped as MNE-Python's plot_source_estimates maps it
 * (mne::viz::source_color()): a signed estimate two-sided, magnitudes
 * one-sided, with the thresholds (fmin, fmid, fmax) of its clim, and the
 * resulting ABGR bytes are written into the
 * secondary colour slot of the target @ref mne::viz::BrainSurface &mdash; the
 * renderer simply switches @ref mne::viz::VisualizationMode to
 * @c ModeSourceEstimate and the cortex lights up without any
 * geometry change.
 */

#ifndef VIZ_SOURCEESTIMATEOVERLAY_H
#define VIZ_SOURCEESTIMATEOVERLAY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include <mne/inv/source_estimate.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Sparse>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne::viz
{
class BrainSurface;
} // namespace mne::viz

namespace mne::viz
{
//=============================================================================================================
/**
 * SourceEstimateOverlay manages source estimate data (.stc files) and applies
 * colormap visualization to brain surfaces.
 *
 * @brief Color-mapped source estimate overlay that interpolates activation values onto a cortical surface mesh.
 *
 * @snippet ex_brain_scene/main.cpp source_estimate_overlay_usage
 */
class VIZSHARED_EXPORT SourceEstimateOverlay
{
public:
    //=========================================================================================================
    /**
     * Constructor
     */
    SourceEstimateOverlay();

    //=========================================================================================================
    /**
     * Destructor
     */
    ~SourceEstimateOverlay();

    //=========================================================================================================
    /**
     * Load a source estimate file (.stc) for a hemisphere.
     *
     * @param[in] path       Path to the .stc file.
     * @param[in] hemi       Hemisphere index (0=lh, 1=rh).
     * @return True if successful.
     */
    bool loadStc(const std::filesystem::path& path, int hemi);

    //=========================================================================================================
    /**
     * Check if source estimate data is loaded.
     *
     * @return True if data is loaded for at least one hemisphere.
     */
    bool isLoaded() const;

    //=========================================================================================================
    /**
     * Apply source estimate colors to a brain surface at a given time index.
     *
     * @param[in] surface    Pointer to the brain surface.
     * @param[in] timeIndex  Time sample index.
     */
    void applyToSurface(BrainSurface* surface, int timeIndex);

    //=========================================================================================================
    /**
     * Compute interpolation matrix for a surface.
     * This spreads sparse source values to all surface vertices.
     *
     * @param[in] surface       Pointer to the brain surface.
     * @param[in] hemi          Hemisphere index (0=lh, 1=rh).
     * @param[in] cancelDist    Cancel distance for interpolation (default 0.05m).
     */
    void computeInterpolationMatrix(BrainSurface* surface, int hemi, double cancelDist = 0.05);

    //=========================================================================================================
    /**
     * Set the colormap to use for visualization. A two-sided map (mne::viz::is_two_sided_colormap()) colours the
     * sign of the values, its thresholds those of |value|; a one-sided one colours the values from the lower
     * threshold up.
     *
     * @param[in] name       A name of mne::viz::colormap_names(), or "auto" (the default): "mne" for an estimate with a
     *                       negative value, else "hot", as MNE-Python's colormap="auto".
     */
    void setColormap(const std::string& name);

    //=========================================================================================================
    /**
     * Get the current colormap name.
     *
     * @return The colormap name, "auto" included.
     */
    std::string colormap() const
    {
        return m_colormap;
    }

    //=========================================================================================================
    /**
     * @return The colour map the estimate is drawn with: colormap(), with "auto" chosen by the sign of the data.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string shownColormap() const;

    //=========================================================================================================
    /**
     * Set the thresholds, MNE-Python's clim: values (|values| for a two-sided map) below min are transparent,
     * opaque from mid on, which takes the middle of the map (of each half of a two-sided one), and those above max
     * take the colour of its end.
     *
     * @param[in] min        Minimum threshold.
     * @param[in] mid        Mid-point threshold.
     * @param[in] max        Maximum threshold.
     */
    void setThresholds(float min, float mid, float max);

    //=========================================================================================================
    /**
     * Get the current threshold values.
     *
     * @return Minimum threshold; values below it are rendered transparent.
     */
    float thresholdMin() const
    {
        return m_threshMin;
    }
    float thresholdMid() const
    {
        return m_threshMid;
    }
    float thresholdMax() const
    {
        return m_threshMax;
    }

    //=========================================================================================================
    /**
     * Get the number of time points in the source estimate.
     *
     * @return Number of time samples.
     */
    int numTimePoints() const;

    //=========================================================================================================
    /**
     * Get the time value at a given index.
     *
     * @param[in] idx        Time sample index.
     * @return Time in seconds.
     */
    float timeAtIndex(int idx) const;

    //=========================================================================================================
    /**
     * Get the minimum time value.
     *
     * @return Time in seconds.
     */
    float tmin() const;

    //=========================================================================================================
    /**
     * Get the time step between samples.
     *
     * @return Time step in seconds.
     */
    float tstep() const;

    //=========================================================================================================
    /**
     * Get the range of the magnitudes (|value|) across all time points.
     *
     * @param[out] minVal    Minimum data value.
     * @param[out] maxVal    Maximum data value.
     */
    void getDataRange(double& minVal, double& maxVal) const;

    //=========================================================================================================
    /**
     * Set the source estimate data directly (used by async loader).
     *
     * @param[in] stc        The source estimate data.
     * @param[in] hemi       Hemisphere index (0=lh, 1=rh).
     */
    void setStcData(const mne::SourceEstimate& stc, int hemi);

    //=========================================================================================================
    /**
     * Set the interpolation matrix directly (used by async loader).
     *
     * @param[in] mat        The interpolation matrix.
     * @param[in] hemi       Hemisphere index (0=lh, 1=rh).
     */
    void setInterpolationMatrix(std::shared_ptr<Eigen::SparseMatrix<float>> mat, int hemi);

    //=========================================================================================================
    /**
     * Sets the thresholds as MNE-Python's clim="auto": the 96th, 97.5th and 99.95th percentile of the data of both
     * hemispheres, of |data| for a two-sided map.
     */
    void updateThresholdsFromData();

    //=========================================================================================================
    /**
     * Get the interpolation matrix for the left hemisphere.
     *
     * @return Shared pointer to the LH interpolation matrix (may be null).
     */
    std::shared_ptr<Eigen::SparseMatrix<float>> interpolationMatLh() const
    {
        return m_interpolationMatLh;
    }

    //=========================================================================================================
    /**
     * Get the interpolation matrix for the right hemisphere.
     *
     * @return Shared pointer to the RH interpolation matrix (may be null).
     */
    std::shared_ptr<Eigen::SparseMatrix<float>> interpolationMatRh() const
    {
        return m_interpolationMatRh;
    }

    //=========================================================================================================
    /**
     * Get a single column of concatenated source data (LH + RH) at a given time index.
     * Used by the real-time streaming controller to feed data into the queue.
     *
     * @param[in] timeIndex  Time sample index.
     * @return Concatenated source values vector (nSourcesLH + nSourcesRH).
     */
    Eigen::VectorXd sourceDataColumn(int timeIndex) const;

private:
    mne::SourceEstimate m_stcLh; /**< Left hemisphere source estimate. */
    mne::SourceEstimate m_stcRh; /**< Right hemisphere source estimate. */
    bool m_hasLh = false;        /**< Flag indicating LH data loaded. */
    bool m_hasRh = false;        /**< Flag indicating RH data loaded. */

    std::string m_colormap = "auto"; /**< Current colormap name. */
    float m_threshMin = 0.0f;        /**< Minimum threshold. */
    float m_threshMid = 0.5f;        /**< Mid threshold. */
    float m_threshMax = 1.0f;        /**< Maximum threshold. */

    std::shared_ptr<Eigen::SparseMatrix<float>> m_interpolationMatLh; /**< LH interpolation matrix. */
    std::shared_ptr<Eigen::SparseMatrix<float>> m_interpolationMatRh; /**< RH interpolation matrix. */

    // ── Per-time-point color cache ─────────────────────────────────────
    // Keyed by (hemi, vertexCount). The inner hash maps timeIndex →
    // pre-computed packed-ABGR color buffer. Invalidated whenever the
    // colormap, thresholds or source data change. This makes scrubbing
    // and auto-loop playback effectively free after the first pass: only
    // the per-vertex color blend + GPU upload happens, never the sparse
    // interpolation matvec or the per-vertex colormap calculation.
    using ColorCacheKey = std::pair<int, int>;                               /**< (hemi, vertexCount). */
    using ColorCacheBucket = std::unordered_map<int, std::vector<uint32_t>>; /**< timeIndex → ABGR colors. */
    mutable std::map<ColorCacheKey, ColorCacheBucket> m_colorCache;          /**< Lazy color cache. */
    void invalidateColorCache()
    {
        m_colorCache.clear();
    }
};

} // namespace mne::viz

#endif // VIZ_SOURCEESTIMATEOVERLAY_H
