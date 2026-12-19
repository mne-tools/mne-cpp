//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_source_view.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanSourceView: the live source estimate of the MNE Scan window on the cortex of the subject, a 3-D
 *           frame of mne_viz's BrainFrameComposer that every host draws on its GPU (QRhi, SDL GPU) or in software.
 */

#ifndef MNE_SCAN_SOURCE_VIEW_H
#define MNE_SCAN_SOURCE_VIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_live_data.h"
#include "scan_view.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A source estimate on the cortex: the used vertices of the source space as a mesh per hemisphere - on the
 * inflated surfaces of the subject when its FreeSurfer folder is found, shaded by curvature, else on the white
 * matter positions the service sends - and the estimate's magnitudes in a hot colour scale above the 96th
 * percentile, opaque from the 97.5th, with its time: of an average after the stimulus and its time course (the largest
 * magnitude over the sources and the source largest at the shown time, over the epoch, with the time marked). A drag
 * turns the brain, the wheel zooms, a double click returns to the view. The estimate of a volume source space is shown
 * as its maximum intensity projections (sagittal, coronal, axial) in MRI coordinates, the sources below the lowest
 * limit as the outline of the grid and the peak marked.
 * The frame is a 3-D GPUFrame (lit meshes with depth) with the captions and the colour bar as an overlay.
 *
 * @since 3.0.0
 */
class ScanSourceView : public ScanView
{
public:
    /** @brief From where the brain is seen. */
    enum class Side
    {
        Left,  /**< The left hemisphere's lateral side. */
        Right, /**< The right hemisphere's lateral side. */
        Top,   /**< From above. */
        Free   /**< An oblique view to turn freely. */
    };

    //=========================================================================================================
    /**
     * @param[in] theme     The window's theme.
     *
     * @since 3.0.0
     */
    explicit ScanSourceView(const viz::Theme& theme);

    ~ScanSourceView() override;

    ScanSourceView(const ScanSourceView&) = delete;
    ScanSourceView& operator=(const ScanSourceView&) = delete;

    //=========================================================================================================
    /**
     * Builds the cortex of a source space: the inflated surfaces of <subjects_dir>/<subject>/surf, if they belong to
     * it, at the used vertices with their curvature; otherwise the positions of the source space.
     *
     * @param[in] space         The source space; nullptr removes the cortex.
     * @param[in] subjects_dir  FreeSurfer subjects folder; empty for none.
     *
     * @since 3.0.0
     */
    void set_source_space(std::shared_ptr<const ScanSourceSpace> space, const std::filesystem::path& subjects_dir = {});

    /** @return Whether a cortex or a volume is shown. @since 3.0.0 */
    [[nodiscard]] bool has_source_space() const
    {
        return !m_surfaces.empty() || volume();
    }

    /** @return Whether the source space is a volume, shown as projections. @since 3.0.0 */
    [[nodiscard]] bool volume() const
    {
        return m_space && !m_space->hemispheres.empty() && m_space->hemispheres.front().volume;
    }

    /** @return Whether the cortex is the inflated surface of the subject. @since 3.0.0 */
    [[nodiscard]] bool inflated() const
    {
        return m_inflated;
    }

    //=========================================================================================================
    /**
     * Shows an estimate: one value per source of the source space, left then right.
     *
     * @param[in] estimate  A published "estimate" or "evoked_estimate" (ScanResultData::matrix, one column).
     * @param[in] method    The inverse method, e.g. "dSPM".
     * @param[in] condition The condition of an averaged estimate; empty for the live one.
     *
     * @since 3.0.0
     */
    void set_estimate(const ScanResultData& estimate, std::string method, std::string condition);

    /** @param[in] side    From where the brain is seen; resets turning and zoom. @since 3.0.0 */
    void set_side(Side side);

    /** @return From where the brain is seen. @since 3.0.0 */
    [[nodiscard]] Side side() const
    {
        return m_side;
    }

    /** @return The largest magnitude of the shown estimate. @since 3.0.0 */
    [[nodiscard]] double peak() const
    {
        return m_peak;
    }

    /** @return The time of the shown estimate in s: of an average after the stimulus, of a live one since the start. @since 3.0.0 */
    [[nodiscard]] double time() const
    {
        return m_time;
    }

    /** @return Averages of the shown estimate; 0 for none, 1 for a live estimate. @since 3.0.0 */
    [[nodiscard]] int averages() const
    {
        return m_averages;
    }

    /** @return Vertices of the cortex coloured by the estimate, for tests. @since 3.0.0 */
    [[nodiscard]] int active_vertices() const
    {
        return m_active;
    }

    std::string kind() const override;
    JSONObject inspect() const override;
    void set_text_metrics(const viz::TextMetrics* metrics) override;
    bool handle_pointer(const viz::PointerEvent& event) override;
    bool handle_wheel(const viz::WheelEvent& event) override;
    std::string tooltip(double x, double y) const override;
    viz::GPUFrame frame(const viz::GPUFrameTarget& target) override;
    const viz::GPUResources& resources() const override;

protected:
    void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) override;

private:
    void color_estimate();
    [[nodiscard]] viz::DisplayList overlay(double width, double height) const;
    void draw_time_course(viz::Canvas& canvas, const viz::ChromePainter& painter, const viz::Rect& plot) const;
    void draw_annotations(viz::Canvas& canvas, const viz::ChromePainter& painter, const viz::Rect& well) const;
    void draw_projections(viz::Canvas& canvas, const viz::ChromePainter& painter, const viz::Rect& area) const;

    std::shared_ptr<const ScanSourceSpace> m_space;
    std::map<std::string, std::shared_ptr<viz::BrainSurface>> m_surfaces;
    viz::SubView m_view;
    viz::BrainFrameComposer m_composer;
    viz::ApproximateTextMetrics m_approximate;
    const viz::TextMetrics* m_metrics = &m_approximate;
    Eigen::Vector3f m_center = Eigen::Vector3f::Zero();
    float m_size = 0.3f;
    Eigen::VectorXd m_values;
    Eigen::VectorXd m_course;  /**< Average: time course of the largest source at m_time. */
    Eigen::VectorXd m_largest; /**< Average: the largest magnitude over the sources at every time. */
    double m_time = 0.0;
    double m_tmin = 0.0;
    double m_sfreq = 0.0;
    std::string m_subject;
    std::string m_method;
    std::string m_condition;
    std::array<double, 3> m_limits{0.0, 0.0, 0.0};
    double m_peak = 0.0;
    int m_averages = 0;
    int m_active = 0;
    Side m_side = Side::Left;
    bool m_inflated = false;
    bool m_dragging = false;
    viz::Point m_last{0.0, 0.0};
};

} // namespace mne

#endif // MNE_SCAN_SOURCE_VIEW_H
