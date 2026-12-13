//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_session.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    DigitizeSession: the Qt-free core of MNE Digitize - a HeadDigitization with its digitizer (a Polhemus
 *           Fastrak through polhemus:// or a simulated one), the live stylus, the montage and the head surface shown,
 *           and every change of the points reported for undo (T25.1, T25.2).
 */

#ifndef MNE_DIGITIZE_SESSION_H
#define MNE_DIGITIZE_SESSION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "digitize_templates.h"

#include <mne/acq/acq.h>
#include <mne/acq/devices/polhemus/polhemus_digitizer.h>
#include <mne/acq/fiff/acq_fiff.h>
#include <mne/base/base.h>
#include <mne/core/core.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The state of MNE Digitize without a window, shared by its window, agents and MNE Scan's Digitize step: the
 * digitization, the digitizer and its stylus, the montage and the head surface.
 *
 * The digitizer is either a Polhemus Fastrak on a serial port (polhemus://, stylus on station 1, head reference
 * sensor on station 2), which the owner polls (poll()) and whose stylus button takes the next point, or a
 * SimulatedDigitizer around a head of known points - a FIFF digitization, or a head made of the montage - whose stylus
 * touches the next point when take() is called. Every change of the digitization goes through set_digitization() or
 * one of the editing calls, which report it with the state before and after to the history callback, so the owner can
 * undo it.
 *
 * @since 3.0.0
 */
class DigitizeSession
{
public:
    /** @brief What changed. */
    enum class Change
    {
        Points,  /**< The digitization: points, montage, coils or thresholds. */
        Device,  /**< Connected or disconnected. */
        Stylus,  /**< The stylus moved. */
        Surface, /**< The head surface shown. */
        View,    /**< The direction the head is seen from. */
        Saved    /**< The digitization was written. */
    };

    /** Called after a change, on the thread that made it. */
    using Listener = std::function<void(Change change)>;

    /** Called after a change of the digitization with the id of the command that made it, a label for "Undo <label>" and the states before and after. */
    using History = std::function<void(const std::string& command, const std::string& label, const HeadDigitization& before, const HeadDigitization& after)>;

    /** A session with the montage standard_1020, four HPI coils, no digitizer and no head surface yet (ensure_surface()). */
    DigitizeSession();
    ~DigitizeSession();

    DigitizeSession(const DigitizeSession&) = delete;
    DigitizeSession& operator=(const DigitizeSession&) = delete;

    /** @return The digitization. */
    [[nodiscard]] const HeadDigitization& digitization() const
    {
        return m_digitization;
    }

    //=========================================================================================================
    /**
     * Replaces the digitization, e.g. to undo a change; reported to the listeners, not to the history.
     *
     * @param[in] digitization   The digitization.
     */
    void set_digitization(const HeadDigitization& digitization);

    //=========================================================================================================
    /**
     * Changes the digitization and reports the change to the history (if it changed anything) and the listeners.
     *
     * @param[in] command   The id of the command that changes it.
     * @param[in] label     What it does, for "Undo <label>".
     * @param[in] change    Makes the change; its error leaves the digitization as it was.
     *
     * @return Nothing, or the error of @p change.
     */
    Expected<void> edit(const std::string& command, const std::string& label, const std::function<Expected<void>(HeadDigitization& digitization)>& change);

    //=========================================================================================================
    /**
     * Groups the changes until end_changes() into one change for the history, e.g. the points of one command that takes
     * several; groups may nest, the outermost one counts.
     *
     * @param[in] command   The id of the command.
     * @param[in] label     What it does, for "Undo <label>".
     */
    void begin_changes(const std::string& command, const std::string& label);

    /** Ends a group of begin_changes() and reports it to the history if it changed anything. */
    void end_changes();

    /** @param[in] history   Called after every change of the digitization made by edit(); empty for none. */
    void set_history(History history)
    {
        m_history = std::move(history);
    }

    /** @param[in] listener Called after each change. @return A handle for remove_listener(). */
    int add_listener(Listener listener);

    /** @param[in] handle   What add_listener() returned. */
    void remove_listener(int handle);

    //=========================================================================================================
    /**
     * Sets a standard montage or the electrodes of a FIFF digitization (edit()).
     *
     * @param[in] montage   "standard_1020", "standard_1010", "standard_1005" or "none"; ignored with a file.
     * @param[in] file      A FIFF file whose EEG electrodes are the montage; empty for a standard one.
     *
     * @return Nothing, or why not.
     */
    Expected<void> set_montage(const std::string& montage, const std::filesystem::path& file = {});

    /** @return Where the montage came from: its name, or the FIFF file. */
    [[nodiscard]] std::string montage_source() const;

    //=========================================================================================================
    /**
     * Uses the digitization of a file instead of digitizing (edit()): HeadDigitization::read() - a -dig.fif, a
     * recording, or a BIDS _electrodes.tsv or _coordsystem.json; its electrodes become the montage, the checks stay.
     *
     * @param[in] file  The file.
     *
     * @return Nothing, or why it cannot be read.
     *
     * @since 3.0.0
     */
    Expected<void> load(const std::filesystem::path& file);

    //=========================================================================================================
    /**
     * Connects a simulated digitizer.
     *
     * @param[in] head   A FIFF file whose digitization (head coordinates) is the head; empty for a head made of the
     *                   montage (template_head_points()).
     * @param[in] seed   Seed of the head's place in front of the transmitter.
     *
     * @return A description, or why not.
     */
    Expected<std::string> connect_simulated(const std::filesystem::path& head, std::uint64_t seed);

    //=========================================================================================================
    /**
     * Connects a Polhemus Fastrak with the stylus on station 1 and the head reference sensor on station 2.
     *
     * @param[in] port   Its serial port, e.g. "/dev/cu.usbserial-1"; empty for the first USB-serial adapter.
     *
     * @return A description, or why not (no port found, the digitizer does not answer).
     */
    Expected<std::string> connect_polhemus(const std::string& port);

    /** Closes the digitizer. */
    void disconnect();

    /** @return "simulated", "polhemus" or "" when none is connected. */
    [[nodiscard]] std::string device() const;

    /** @return The digitizer, e.g. "simulated digitizer around sample_audvis_raw.fif (seed 7)". */
    [[nodiscard]] const std::string& device_description() const
    {
        return m_description;
    }

    /** @return The simulated digitizer, if one is connected. */
    [[nodiscard]] SimulatedDigitizer* simulated()
    {
        return m_simulated.get();
    }

    //=========================================================================================================
    /**
     * Moves the head of the simulated digitizer and lets its reference sensor slip.
     *
     * @param[in] motion   The motion of the head, transmitter coordinates.
     * @param[in] slip     The slip of the reference sensor on the head, head coordinates, m.
     *
     * @return Nothing, or InvalidArgument when no simulated digitizer is connected.
     */
    Expected<void> move_simulated_head(const Eigen::Isometry3d& motion, const Eigen::Vector3d& slip);

    /** Delivers what the Fastrak sent since the last call: stylus poses, and points taken with the stylus button. */
    void poll();

    /** @return The last update of the digitizer, if any. */
    [[nodiscard]] const std::optional<StylusSample>& stylus() const
    {
        return m_stylus;
    }

    /** @return The stylus tip in head coordinates, once the fiducials are taken. */
    [[nodiscard]] std::optional<Eigen::Vector3d> stylus_head() const;

    //=========================================================================================================
    /**
     * Takes the next point (edit()): with the simulated digitizer its stylus touches the point, with the Fastrak the
     * stylus where it is now.
     *
     * @return The index of the point in the digitization, or why not: no digitizer, no stylus update yet, the
     *         simulated head has no such point, or the digitization refused it.
     */
    Expected<std::size_t> take();

    //=========================================================================================================
    /**
     * Takes a fiducial again to check the head reference sensor (edit()).
     *
     * @param[in] label   "LPA", "Nasion" or "RPA".
     *
     * @return The verification, or why not.
     */
    Expected<DigitizationVerification> verify(const std::string& label);

    //=========================================================================================================
    /**
     * Shows the digitization on the subject's scalp, or on the scalp of fsaverage.
     *
     * @param[in] surface   A BEM file with the subject's head surface; empty for fsaverage.
     * @param[in] trans     The subject's head to MRI transform; needed with a surface.
     *
     * @return Nothing, or why not.
     */
    Expected<void> set_surface(const std::filesystem::path& surface, const std::filesystem::path& trans);

    /** Reads the scalp of fsaverage if no head surface was read yet; the window calls it in its first frame, so a program that only lists its commands reads no file. */
    void ensure_surface();

    /** @return The head surface shown, if it could be read. */
    [[nodiscard]] const std::optional<DigitizeHeadSurface>& surface() const
    {
        return m_surface;
    }

    //=========================================================================================================
    /**
     * Turns the head view.
     *
     * @param[in] direction   "front", "left", "right", "top" or "back": where the head is seen from.
     *
     * @return Nothing, or InvalidArgument for another direction.
     */
    Expected<void> set_view(const std::string& direction);

    /** @return Where the head is seen from. */
    [[nodiscard]] const std::string& view() const
    {
        return m_view;
    }

    //=========================================================================================================
    /**
     * @param[in] target   A point to take.
     *
     * @return Where it should be in head coordinates: its montage position scaled to the head, or a fiducial of the
     *         template scalp; none for an HPI coil or a head shape point.
     */
    [[nodiscard]] std::optional<Eigen::Vector3d> expected_position(const DigitizationTarget& target) const;

    //=========================================================================================================
    /**
     * Notes that the digitization was written.
     *
     * @param[in] files   The files written.
     */
    void note_saved(const std::vector<std::filesystem::path>& files);

    /** @return The files written last. */
    [[nodiscard]] const std::vector<std::filesystem::path>& saved() const
    {
        return m_saved;
    }

    /** @return The digitization as JSON, the "digitize" section of a session document. */
    [[nodiscard]] JSONObject to_json() const;

    /** @return The number of changes of the digitization so far, so a mirror knows when to fetch it again. @since 3.0.0 */
    [[nodiscard]] std::uint64_t revision() const
    {
        return m_revision;
    }

    //=========================================================================================================
    /**
     * @param[in] since   A revision() a mirror holds; the digitization is left out when it did not change since.
     *
     * @return What another process needs to show this session (digitize.session): "revision", "digitization" (as
     *         to_json(), unless unchanged since @p since), "device", "description", the stylus tip in the frame of the
     *         head reference sensor ("stylus", m, while there is one) and the "view".
     *
     * @since 3.0.0
     */
    [[nodiscard]] JSONObject mirror_json(std::uint64_t since = 0) const;

    //=========================================================================================================
    /**
     * Shows a session of another process from what its mirror_json() returned, e.g. MNE Scan's window shows the
     * digitization of its acquisition service in the views of MNE Digitize. A mirror has no digitizer of its own; it
     * reports the other's in device() and device_description().
     *
     * @param[in] state   What mirror_json() returned.
     *
     * @return Nothing, or why the digitization cannot be read.
     *
     * @since 3.0.0
     */
    Expected<void> mirror(const JSONObject& state);

    //=========================================================================================================
    /**
     * Replaces the digitization by a section written by to_json().
     *
     * @param[in] section   The section.
     *
     * @return Nothing, or why it cannot be read.
     */
    Expected<void> from_json(const JSONObject& section);

private:
    void notify(Change change);
    void hover();

    HeadDigitization m_digitization;
    std::map<std::string, std::string> m_montageFiles; /**< The FIFF file of each montage read from one, by its name. */
    int m_changes = 0;
    std::string m_changesCommand;
    std::string m_changesLabel;
    std::optional<HeadDigitization> m_changesBefore;
    std::unique_ptr<SimulatedDigitizer> m_simulated;
    std::unique_ptr<PolhemusDigitizer> m_polhemus;
    std::string m_simulatedHead;
    std::string m_description;
    std::optional<StylusSample> m_stylus;
    std::optional<Eigen::Vector3d> m_stationStylus;
    std::optional<StylusSample> m_stationReference;
    std::vector<StylusSample> m_pressed;
    std::optional<DigitizeHeadSurface> m_surface;
    bool m_surfaceTried = false;
    std::string m_view = "front";
    std::vector<std::filesystem::path> m_saved;
    std::uint64_t m_revision = 0;
    std::string m_mirroredDevice; /**< The digitizer of the session mirrored. */
    std::map<int, Listener> m_listeners;
    int m_nextListener = 1;
    History m_history;
};

} // namespace mne

#endif // MNE_DIGITIZE_SESSION_H
