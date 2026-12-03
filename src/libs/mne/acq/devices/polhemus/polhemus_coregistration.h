//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     polhemus_coregistration.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Head–device coregistration using the Polhemus Fastrak.
 *
 *           Two Polhemus stations work together:
 *
 *           - **Tracker station** — a rigid sensor fixed to an external
 *             device (e.g. microscope) at a known calibration offset.
 *             Its continuous stream provides the live device pose in
 *             the Polhemus world (transmitter) frame.
 *
 *           - **Pen station** — the digitization stylus. The operator
 *             touches anatomical landmarks (NAS, LPA, RPA) and free
 *             head-surface points to build up an @ref DigitizedPointSet store.
 *
 *           After capturing all three fiducials the caller invokes
 *           @ref compute_registration to obtain the head→device rigid
 *           transform (@ref head_to_device). This matrix can be used
 *           directly by a neuro-navigation pipeline.
 *
 *           The head coordinate frame follows the standard MEG/EEG convention:
 *             - Origin at the midpoint of LPA and RPA.
 *             - +X toward the nasion.
 *             - +Y toward LPA (patient's left).
 *             - +Z superior (up).
 *
 *           The tracker-to-device calibration offset
 *           (@ref set_tracker_to_device_offset) describes the rigid transform
 *           from the tracker sensor body frame to the device frame.
 *           It is determined once by a pivot-calibration procedure and
 *           stored in the application settings.
 *
 *           The API is standard C++ (D9): positions and directions are
 *           x, y, z in a std::array<float, 3>, orientations unit
 *           quaternions w, x, y, z in a std::array<float, 4> (the channel
 *           order of a polhemus:// stream), transforms homogeneous 4x4
 *           matrices in a std::array<float, 16>, column-major (element
 *           (row, col) at index col * 4 + row). eigen_adapters.h maps them
 *           onto Eigen types; the computation uses Eigen privately.
 */

#ifndef ACQ_POLHEMUS_COREGISTRATION_H
#define ACQ_POLHEMUS_COREGISTRATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq_global.h>
#include "digitized_point_set.h"
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <functional>
#include <memory>
#include <utility>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

ACQ_STD_MEMBERS_BEGIN

//=============================================================================================================
/**
 * @brief Head–device coregistration engine driven by a Polhemus Fastrak.
 *
 * It takes the station poses and stylus button presses of a polhemus:// stream (on_pose(), on_button()) and maintains:
 *   - A continuously updated device-to-world transform (from the tracker
 *     station + user-supplied calibration offset).
 *   - An @ref DigitizedPointSet store filled by explicit capture calls or
 *     automatically on pen-button press.
 *   - The computed head–device transform after @ref compute_registration.
 *
 * Events (new poses, button presses, calibration progress) reach the caller through the callbacks of a
 * @ref Listener; a Qt application forwards them as signals.
 *
 * @snippet ex_acq_polhemus/main.cpp polhemus_coregistration_usage
 */
class ACQSHARED_EXPORT PolhemusCoregistration
{
public:
    enum class PivotState
    {
        Idle,
        WaitingForStart,
        Collecting,
        Done
    };

    /**
     * @brief The events of a coregistration session; empty callbacks are skipped.
     */
    struct Listener
    {
        std::function<void(const std::array<float, 16>& device_to_world)> device_pose_changed;                                 /**< New tracker pose. */
        std::function<void(const std::array<float, 3>& position, const std::array<float, 4>& orientation)> pen_pose_changed;   /**< New pen pose. */
        std::function<void(const std::array<float, 3>& position, const std::array<float, 4>& orientation)> probe_pose_changed; /**< New probe pose. */
        std::function<void(const std::array<float, 3>& position, const std::array<float, 4>& orientation)> pen_button_pressed; /**< Pen button pressed. */
        std::function<void()> registration_changed;                                                                            /**< Registration computed, reset or restored. */
        std::function<void(PivotState state)> pivot_state_changed;                                                             /**< Pivot calibration state. */
        std::function<void(const std::array<float, 3>& offset, float residual_mm)> pivot_calibration_done;                     /**< Pivot calibration solved. */
        std::function<void(int sample_count, float angular_span_deg)> pivot_sample_collected;                                  /**< Pivot sample taken. */
        std::function<void()> optical_calibration_changed;                                                                     /**< Optical calibration changed. */
    };

    /**
     * Creates a session with pen station 1, tracker station 2, probe station 3 and identity transforms.
     *
     * @since 3.0.0
     */
    PolhemusCoregistration();

    /** @since 3.0.0 */
    ~PolhemusCoregistration();

    PolhemusCoregistration(const PolhemusCoregistration&) = delete;
    PolhemusCoregistration& operator=(const PolhemusCoregistration&) = delete;

    /**
     * Takes over the session of @p other.
     *
     * @param[in] other   The session to move from; unusable afterwards.
     *
     * @since 3.0.0
     */
    PolhemusCoregistration(PolhemusCoregistration&& other) noexcept;

    /**
     * Takes over the session of @p other.
     *
     * @param[in] other   The session to move from; unusable afterwards.
     *
     * @return This session.
     *
     * @since 3.0.0
     */
    PolhemusCoregistration& operator=(PolhemusCoregistration&& other) noexcept;

    /**
     * Sets the callbacks for the events of this session.
     *
     * @param[in] listener   The callbacks; empty ones are skipped.
     */
    void set_listener(Listener listener);

    //=========================================================================================================
    // Station assignment
    //=========================================================================================================

    void set_tracker_station(int station);
    void set_pen_station(int station);
    void set_probe_station(int station);

    int tracker_station() const;
    int pen_station() const;
    int probe_station() const;

    //=========================================================================================================
    // Pen tip offset (sensor body frame → tip)
    //=========================================================================================================

    void set_pen_tip_offset(const std::array<float, 3>& offset);
    std::array<float, 3> pen_tip_offset() const;
    void set_tip_offset_enabled(bool on);
    bool tip_offset_enabled() const;

    //=========================================================================================================
    // Axis mirroring — compensate for transmitter placement
    //=========================================================================================================

    /**
     * @brief Negate X and/or Y of incoming Polhemus positions.
     *
     * The Polhemus Fastrak coordinate system depends on the physical
     * placement and orientation of the transmitter.  When the transmitter
     * is oriented such that its axes are mirrored relative to the
     * expected neuroscience convention, enable the corresponding mirror
     * flags here.
     *
     * @param[in] mirror_x True to negate the X coordinate of incoming positions.
     * @param[in] mirror_y True to negate the Y coordinate of incoming positions.
     */
    void set_axis_mirror(bool mirror_x, bool mirror_y);
    bool mirror_x() const;
    bool mirror_y() const;

    //=========================================================================================================
    // Pivot calibration — determine pen tip offset by pivoting pen around its tip
    //=========================================================================================================

    void start_pivot_calibration();
    void cancel_pivot_calibration();
    PivotState pivot_state() const;
    int pivot_sample_count() const;
    float pivot_residual_mm() const;

    //=========================================================================================================
    // Tracker-to-device calibration offset
    //=========================================================================================================

    /**
     * @brief Set the rigid offset from the tracker sensor body frame to the
     *        device frame.
     *
     * @param translation  Translation in metres, expressed in the tracker body frame.
     * @param rotation     Rotation from tracker body frame to device frame (w, x, y, z).
     */
    void set_tracker_to_device_offset(const std::array<float, 3>& translation,
                                      const std::array<float, 4>& rotation);

    std::array<float, 3> tracker_to_device_translation() const;
    std::array<float, 4> tracker_to_device_rotation() const;

    //=========================================================================================================
    // Optical path calibration — determine the microscope optical axis
    // relative to the tracker sensor.
    //
    // Workflow:
    //   1. Move the OPMI to a position, aim at a point on the head surface,
    //      mark the focus point with the stylus pen → capture_optical_calib_sample().
    //   2. Repeat at 2–3 different positions / focal distances.
    //   3. Call solve_optical_calibration() to fit a 3D line through the focus
    //      points in the tracker's local frame, yielding the optical axis
    //      direction and the optical center offset from the tracker.
    //=========================================================================================================

    /**
     * @brief Record one calibration sample (current tracker pose + current pen position).
     * @return @c true if both pen and tracker data are available, @c false otherwise.
     */
    bool capture_optical_calib_sample();

    /** @return Number of calibration samples recorded so far. */
    int optical_calib_sample_count() const;

    /** Discard all calibration samples and reset the optical calibration. */
    void clear_optical_calib_samples();

    /**
     * @brief Capture the current pen position as the objective lens center.
     *
     * Touch the pen stylus to the center of the OPMI objective lens while
     * the tracker is live.  The point is stored in the tracker's local frame
     * and used by the solver as a direct measurement of the optical center,
     * replacing the sphere-distance constraint.
     *
     * @return @c true on success, @c false if pen or tracker data unavailable.
     */
    bool capture_objective_center();

    /** @return Whether an objective center has been captured. */
    bool has_objective_center() const;

    /** Clear the captured objective center. */
    void clear_objective_center();

    /**
     * Captured objective center in tracker body frame (metres).
     *
     * @return Objective center in the tracker body frame in metres; only meaningful if has_objective_center() is true.
     */
    std::array<float, 3> objective_center_local() const;

    /**
     * @brief Fit a 3D line through the focus points in tracker-local frame.
     *
     * Requires at least 2 samples. Computes the optical axis direction
     * and the optical center offset in the tracker body frame.
     *
     * @return @c true on success; @c false if insufficient or degenerate data.
     */
    bool solve_optical_calibration();

    /**
     * @brief Set the known perpendicular distance from tracker sensor to
     *        the objective center (metres).
     *
     * When nonzero, the solver constrains the optical center to lie at this
     * distance from the tracker origin, vastly improving accuracy.
     * Default: 0.200 m (~200 mm for ZEISS Kinevo).  Set to 0 to disable.
     *
     * @param[in] metres Tracker-to-objective distance in metres; 0 disables the constraint.
     */
    void set_known_tracker_to_objective_distance(float metres);
    float known_tracker_to_objective_distance() const;

    /** @return Whether a valid optical calibration has been computed. */
    bool optical_calibration_valid() const;

    /**
     * Direction of the optical axis in the tracker body frame (unit vector).
     *
     * @return Unit optical-axis direction in the tracker body frame; only meaningful if optical_calibration_valid() is true.
     */
    std::array<float, 3> optical_axis_local() const;

    /**
     * Position of the optical center in the tracker body frame (metres).
     *
     * @return Optical center in the tracker body frame in metres.
     */
    std::array<float, 3> optical_center_local() const;

    /**
     * RMS residual of the last optical calibration (mm).
     *
     * @return RMS distance of the focus points from the fitted optical axis in millimetres.
     */
    float optical_calib_residual_mm() const;

    /**
     * Depth spread of calibration samples along the optical axis (mm).
     *
     * @return Extent of the calibration focus points along the optical axis in millimetres.
     */
    float optical_calib_depth_spread_mm() const;

    /**
     * @brief Fine-adjust the optical axis so it passes through a known
     *        world-frame point (e.g. the probe tip touched with the stylus).
     *
     * The correction rotates the optical axis in the tracker body
     * frame so that a ray from the optical center would pass through
     * @a targetWorldPos at the current tracker pose.
     *
     * @param targetWorldPos  Desired focus point in Polhemus world frame.
     * @param[out] correctionDeg  Angle of the applied correction (degrees).
     * @return @c true on success; @c false if calibration or tracker data
     *         is unavailable, or the correction would exceed 10°.
     */
    bool apply_optical_axis_fine_adjust(const std::array<float, 3>& targetWorldPos,
                                        float& correctionDeg);

    /** @return Whether a fine adjustment has been applied. */
    bool optical_fine_adjust_applied() const;

    /** @return The angle of the last fine adjustment (degrees). */
    float optical_fine_adjust_deg() const;

    /** Undo the last fine adjustment, restoring the original solved axis. */
    void clear_optical_fine_adjust();

    /**
     * @brief Compute the current optical axis ray in Polhemus world frame.
     *
     * @param[out] origin     Ray origin (optical center in world frame).
     * @param[out] direction  Ray direction (optical axis in world frame, unit vector).
     * @return @c true if tracker data and calibration are available.
     */
    bool optical_ray_in_world(std::array<float, 3>& origin, std::array<float, 3>& direction) const;

    /**
     * Returns the "up" direction of the optical path in world coordinates.
     * This is the tracker's local Y axis rotated into the world frame,
     * orthogonalised against the optical axis so it can be used directly
     * as an orientation hint for projected overlays.
     *
     * @param[out] up  Unit vector pointing "up" in the microscope view.
     * @return @c true if tracker data and calibration are available.
     */
    bool optical_up_in_world(std::array<float, 3>& up) const;

    //=========================================================================================================
    // Digitizer input
    //=========================================================================================================

    /**
     * Takes the pose of a station, as a polhemus:// stream delivers it.
     *
     * @param[in] station       Station 1..4.
     * @param[in] position      Position x, y, z in metres in the transmitter frame.
     * @param[in] orientation   Orientation of the sensor as unit quaternion w, x, y, z.
     */
    void on_pose(int station, const std::array<float, 3>& position, const std::array<float, 4>& orientation);

    /**
     * Takes a stylus button press (event code 1 of a polhemus:// stream) at the pose of the station.
     *
     * @param[in] station       Station whose button was pressed; only the pen station counts.
     * @param[in] position      Position x, y, z in metres in the transmitter frame.
     * @param[in] orientation   Orientation of the sensor as unit quaternion w, x, y, z.
     */
    void on_button(int station, const std::array<float, 3>& position, const std::array<float, 4>& orientation);

    //=========================================================================================================
    // Digitized-point store
    //=========================================================================================================

    DigitizedPointSet& acquired_points();
    const DigitizedPointSet& acquired_points() const;

    //=========================================================================================================
    // Explicit capture API
    //=========================================================================================================

    bool capture_current_pen_position_as_fiducial(FiducialId id);
    bool capture_current_pen_position_as_head_shape();

    //=========================================================================================================
    // Model (BEM / FIFF) fiducials — target landmarks for SVD coregistration
    //=========================================================================================================

    void set_model_fiducial(FiducialId id, const std::array<float, 3>& posInModel);
    bool has_model_fiducial(FiducialId id) const;
    bool has_all_model_fiducials() const;
    std::array<float, 3> model_fiducial(FiducialId id) const;

    bool has_all_pen_fiducials() const;

    //=========================================================================================================
    // Vertex (CZ / top of head) — 4th reference point for orientation validation
    //=========================================================================================================

    void set_model_vertex(const std::array<float, 3>& pos);
    bool has_model_vertex() const;
    std::array<float, 3> model_vertex() const;

    bool capture_current_pen_position_as_vertex();
    bool has_pen_vertex() const;
    std::array<float, 3> pen_vertex() const;

    //=========================================================================================================
    // Registration
    //=========================================================================================================

    /**
     * @brief Compute the head→device rigid transform from the three
     *        captured fiducials (NAS, LPA, RPA).
     *
     * @return @c true on success; @c false if any fiducial is missing or the
     *         fiducials are degenerate (collinear).
     */
    bool compute_registration();

    /**
     * @brief Reset the registration state (head_to_world, head_to_device) to identity.
     *        Call this when the user clears all fiducials.
     */
    void reset_registration();

    //=========================================================================================================
    // Session persistence — save/restore registration state across app restarts
    //=========================================================================================================

    /**
     * @return Stations, fiducials, calibrations and the registration, to store and give to restore_session_state().
     */
    JSONObject session_state() const;

    /**
     * Restores a state from session_state(); entries it lacks keep their current values.
     *
     * @param[in] state   The stored state.
     * @return Whether it holds a valid registration.
     */
    bool restore_session_state(const JSONObject& state);

    bool registration_valid() const;

    //=========================================================================================================
    // Current state accessors (transforms column-major)
    //=========================================================================================================

    std::array<float, 16> device_to_world() const;
    std::array<float, 16> head_to_world() const;
    std::array<float, 16> head_to_device() const;
    std::array<float, 16> world_to_model() const;
    std::array<float, 3> pen_position() const;
    std::array<float, 4> pen_orientation() const;
    bool have_live_pen_position() const;

    std::array<float, 3> probe_position() const;
    std::array<float, 4> probe_orientation() const;
    bool have_live_probe_position() const;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl; /**< The session state and its Eigen computation. */
};

ACQ_STD_MEMBERS_END

} // namespace mne

#endif // ACQ_POLHEMUS_COREGISTRATION_H
