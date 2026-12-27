//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_session.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnalyzeSession: the document of MNE Analyze without a window - the subject, the opened files, the
 *           source estimate shown, the view state and the pick - with the operations of its commands.
 */

#ifndef MNE_ANALYZE_SESSION_H
#define MNE_ANALYZE_SESSION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_connectivity.h"
#include "analyze_coreg.h"
#include "analyze_dipoles.h"
#include "analyze_file_content.h"
#include "analyze_project.h"

#include <mne/base/base.h>
#include <mne/connectivity/connectivity.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The steps of the cookbook (MNE manual, "The Cookbook") as MNE Analyze walks them.
 *
 * @since 3.0.0
 */
struct AnalyzeStep
{
    std::string id;         /**< "data", "anatomy", "alignment", "forward", "covariance", "inverse", "results", "labels", "morph", "movie", "dipoles". */
    std::string label;      /**< Shown name. */
    std::string summary;    /**< What the step does. */
    std::string package;    /**< "A1" while it works, else the package that brings it ("A2" to "A5"). */
    bool available = false; /**< Whether it works in this version. */
    std::string python;     /**< The functions of MNE-Python's cookbook for the step, e.g. "mne.make_forward_solution". */
};

//=============================================================================================================
/**
 * @return The steps, Data to Dipoles.
 *
 * @since 3.0.0
 */
const std::vector<AnalyzeStep>& analyze_steps();

//=============================================================================================================
/**
 * @brief What the views show and how: the state the analyze.view.* commands change, undoably.
 *
 * @since 3.0.0
 */
struct AnalyzeViewState
{
    std::string surface = "inflated";                                                      /**< A surface of analyze_surface_types(): "pial", "white", "inflated", "sphere", "orig" or "smoothwm". */
    std::string hemisphere = "both";                                                       /**< "both", "lh" or "rh". */
    std::string preset = "lateral";                                                        /**< "lateral", "medial", "dorsal", "ventral", "rostral" or "caudal". */
    double time = 0.0;                                                                     /**< Time shown, in seconds. */
    bool auto_thresholds = true;                                                           /**< Thresholds at the 96th, 97.5th and 99.95th percentile of the estimate (of |estimate| for a two-sided map), as MNE-Python's clim "auto". */
    std::array<double, 3> thresholds{0, 0, 0};                                             /**< Colour thresholds of the estimate: lower, middle, upper; of |estimate| for a two-sided map (MNE-Python's pos_lims). */
    std::string colormap = "auto";                                                         /**< The colour map of the estimate, a name of viz::colormap_names() or "auto": "mne" for a signed estimate, else "hot", as MNE-Python's colormap="auto" (since 3.0.0). */
    std::map<std::string, bool> layers;                                                    /**< Shown layers by name (analyze_layer_names()). */
    std::array<double, 3> crosshair{0, 0, 0};                                              /**< MRI crosshair in surface RAS, metres. */
    int condition = 0;                                                                     /**< Condition of the evoked responses shown. */
    bool playing = false;                                                                  /**< Whether the time runs (analyze.view.playback). @since 3.0.0 */
    double speed = 1.0;                                                                    /**< Playback speed, 0.25 to 4. @since 3.0.0 */
    bool realtime = false;                                                                 /**< Real time: the time runs at speed seconds a second, in fractions of a sample; else it steps kAnalyzePlaybackSamplesPerSecond samples a second times speed. @since 3.0.0 */
    bool loop = true;                                                                      /**< Whether playback starts over at the end; else it stops there. @since 3.0.0 */
    std::string cortex_shading = "standard";                                               /**< Shading of the cortex: "standard", "holographic", "anatomical" or "xray". @since 3.0.0 */
    std::string bem_shading = "holographic";                                               /**< Shading of the BEM surfaces, as cortex_shading. @since 3.0.0 */
    std::string bem_color = "layers";                                                      /**< "layers": each BEM layer its colour; "fixed": one colour for all. @since 3.0.0 */
    std::map<std::string, bool> bem_layers;                                                /**< Shown BEM layers: "head", "outer_skull" and "inner_skull". @since 3.0.0 */
    std::map<std::string, bool> sensor_types;                                              /**< Shown sensors by type: "meg" and "eeg". @since 3.0.0 */
    std::map<std::string, bool> digitizer_kinds;                                           /**< Shown digitizer points by kind: "cardinal", "hpi", "eeg" and "extra". @since 3.0.0 */
    bool field_meg = true;                                                                 /**< Whether the field layer shows the MEG field. @since 3.0.0 */
    bool field_eeg = false;                                                                /**< Whether the field layer shows the EEG field (on the scalp). @since 3.0.0 */
    std::string field_meg_surface = "helmet";                                              /**< Where the MEG field is shown: "helmet" or "scalp". @since 3.0.0 */
    bool field_contours = true;                                                            /**< Whether the fields have contour lines. @since 3.0.0 */
    double network_threshold = 0.5;                                                        /**< Edges of the network shown: those of at least this fraction of the strongest. @since 3.0.0 */
    std::string network_colormap = "viridis";                                              /**< The colour map of the network's edges, a name of viz::colormap_names(). @since 3.0.0 */
    int views = 1;                                                                         /**< Views of the brain tile, 1 to 4, each with its own camera. @since 3.0.0 */
    std::array<std::string, 4> viewport_presets{"lateral", "medial", "dorsal", "ventral"}; /**< The direction of each of several views, as preset. @since 3.0.0 */

    /** A view state with every layer of analyze_layer_names() at its default. */
    AnalyzeViewState();

    /** @return The state as JSON. */
    [[nodiscard]] JSONObject to_json() const;

    /** @param[in] json State as to_json() writes it; missing keys keep their value. */
    void merge(const JSONObject& json);
};

//=============================================================================================================
/**
 * @return The FreeSurfer surfaces of a subject MNE Analyze reads and shows, as MNE Inspect did: "pial", "white",
 *         "inflated", "sphere", "orig" and "smoothwm".
 *
 * @since 3.0.0
 */
const std::vector<std::string>& analyze_surface_types();

//=============================================================================================================
/**
 * @return The directions the views look from, as MNE-Python's views: "lateral", "medial", "dorsal", "ventral",
 *         "rostral" and "caudal".
 *
 * @since 3.0.0
 */
const std::vector<std::string>& analyze_view_directions();

//=============================================================================================================
/**
 * Samples a second the time steps by while playing at speed 1 out of real time, as MNE Inspect's animation did.
 *
 * @since 3.0.0
 */
inline constexpr double kAnalyzePlaybackSamplesPerSecond = 30.0;

//=============================================================================================================
/**
 * @brief The times the views play through: those of the source estimate shown, else of the evoked responses.
 *
 * @since 3.0.0
 */
struct AnalyzeTimeline
{
    double tmin = 0.0;  /**< The first time, s. */
    double tmax = 0.0;  /**< The last time, s. */
    double tstep = 0.0; /**< The time between samples, s. */
    std::string source; /**< "estimate" or "evoked". */
};

//=============================================================================================================
/**
 * @brief Where playback is after a step: the time and whether it ended.
 *
 * @since 3.0.0
 */
struct AnalyzePlaybackStep
{
    double time = 0.0;  /**< The time shown next, s. */
    bool ended = false; /**< Whether it reached the end without loop and stops. */
};

//=============================================================================================================
/**
 * One step of playback: the time runs on by @p elapsed seconds of the clock at the view's speed, in real time or
 * kAnalyzePlaybackSamplesPerSecond samples a second; past the last sample it starts over at the first (loop) or
 * stops at the last. A time outside the timeline starts at its first sample.
 *
 * @param[in] view      The view state: time, speed, realtime and loop.
 * @param[in] timeline  The times played through.
 * @param[in] elapsed   Seconds of the clock since the last step.
 *
 * @return The next time and whether playback ended.
 *
 * @since 3.0.0
 */
AnalyzePlaybackStep analyze_playback_step(const AnalyzeViewState& view, const AnalyzeTimeline& timeline, double elapsed);

//=============================================================================================================
/**
 * @return The layers of the brain scene: "cortex", "annotation", "estimate", "dipoles", "sensors", "digitizer",
 *         "helmet", "bem", "source_space", "field", "mri", "electrodes" and "video".
 *
 * @since 3.0.0
 */
const std::vector<std::string>& analyze_layer_names();

//=============================================================================================================
/**
 * @brief The subject of a session: its FreeSurfer surfaces and parcellation.
 *
 * @since 3.0.0
 */
struct AnalyzeSubject
{
    std::filesystem::path subjects_dir;                                       /**< SUBJECTS_DIR. */
    std::string name;                                                         /**< The subject, a folder of SUBJECTS_DIR. */
    std::map<std::string, std::shared_ptr<const FreeSurferSurface>> surfaces; /**< By "<hemi>_<type>", e.g. "lh_pial". */
    std::array<std::shared_ptr<const FreeSurferAnnotation>, 2> aparc;         /**< The aparc parcellation per hemisphere; empty if the subject has none. */
    Eigen::Matrix3d talairach_rotation = Eigen::Matrix3d::Identity();         /**< MRI surface RAS to the Talairach-aligned axes the views face, as mne.viz.Brain's (estimate_talairach_rigid()); the identity without mri/transforms/talairach.xfm. @since 3.0.0 */

    /** @return Whether a subject is open. */
    [[nodiscard]] bool empty() const
    {
        return name.empty();
    }

    /** @return Its T1 volume, mri/T1.mgz; empty without a subject. */
    [[nodiscard]] std::filesystem::path t1() const;
};

//=============================================================================================================
/**
 * Reads a FreeSurfer subject as MNE Analyze shows it: its pial, white and inflated surfaces, the aparc
 * parcellation of both hemispheres and the rotation of its Talairach alignment.
 *
 * @param[in] subjects_dir  SUBJECTS_DIR.
 * @param[in] subject       The subject.
 *
 * @return The subject, or why it does not open (NotFound without surfaces).
 *
 * @since 3.0.0
 */
Expected<AnalyzeSubject> load_analyze_subject(const std::filesystem::path& subjects_dir, const std::string& subject);

//=============================================================================================================
/**
 * Reads the head surface of a subject as mne.get_head_surf(subject, source=("bem", "head")) finds it, the surface
 * mne.make_field_map maps the EEG field (and the MEG field with meg_surf="head") onto: bem/<subject>-bem.fif, else the
 * first of bem/<subject>*bem.fif in sorted order with a head surface, then the same for "head" (<subject>-head.fif).
 * For the MNE sample subject that is the head of sample-5120-5120-5120-bem.fif, 2562 vertices.
 *
 * @param[in] subjects_dir  SUBJECTS_DIR.
 * @param[in] subject       The subject.
 *
 * @return The head surface (FIFFV_BEM_SURF_ID_HEAD), or NotFound.
 *
 * @since 3.0.0
 */
Expected<BEMSurface> read_analyze_head_surface(const std::filesystem::path& subjects_dir, const std::string& subject);

//=============================================================================================================
/**
 * @brief A source estimate shown on the cortex.
 *
 * @since 3.0.0
 */
struct AnalyzeEstimate
{
    SourceEstimate stc;                         /**< Both hemispheres, the left first. */
    Eigen::Index left_rows = 0;                 /**< Rows of the left hemisphere. */
    std::shared_ptr<const SourceSpaces> src;    /**< The source spaces of a computed estimate; empty for one read from files. */
    std::array<std::filesystem::path, 2> files; /**< The files of an estimate read from them, left and right. */
    std::string method;                         /**< "dSPM", "sLORETA", "MNE", "eLORETA", or "file". */
    std::string condition;                      /**< The evoked condition it was computed from. */
    int condition_index = 0;                    /**< Index in the original evoked set, independent of view selection. */
    bool baseline = true;                       /**< Whether apply_inverse removed the pre-stimulus mean. */
    double snr = 3.0;                           /**< The SNR it was computed with (lambda2 = 1 / SNR^2). */
    std::string inverse_id;                     /**< The file id of the inverse operator. */
    std::string evoked_id;                      /**< The file id of the evoked responses. */
    std::string subject;                        /**< The subject whose cortex it lies on, also of one read from files (as MNE-Python's stc.subject). @since 3.0.0 */
    bool normal = false;                        /**< Whether it is the component normal to the cortex (pick_ori="normal"), else the norm. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief Label time courses of the Labels step: the estimate shown reduced to labels of a parcellation, as
 * mne.extract_label_time_course(stc, labels, src, mode) for every mode.
 *
 * @since 3.0.0
 */
struct AnalyzeLabelCourses
{
    std::string parcellation = "aparc"; /**< The parcellation of the labels. */
    std::vector<std::string> labels;    /**< The labels, e.g. "superiortemporal-lh". */
    std::vector<std::string> modes;     /**< The modes: "mean", "mean_flip", "pca_flip" or "max". */
    std::vector<int> sources;           /**< The sources of the estimate inside each label. */
    Eigen::MatrixXd courses;            /**< One row per label and mode, row label * modes.size() + mode; one column per sample. */
    Eigen::RowVectorXf times;           /**< The times of the samples, s. */
    std::string method;                 /**< The method of the estimate, e.g. "dSPM". */
    std::string condition;              /**< Its condition. */
    bool normal = false;                /**< Whether the estimate is the normal component. */

    /** @param[in] label  A row of labels. @param[in] mode  A row of modes. @return Its time course. */
    [[nodiscard]] Eigen::RowVectorXd course(std::size_t label, std::size_t mode) const
    {
        return courses.row(static_cast<Eigen::Index>(label * modes.size() + mode));
    }

    /** @return {"parcellation", "labels", "modes", "method", "condition", "pick_ori", "courses": [{"label", "mode", "sources", "peak_time", "peak_value"}]}. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief Where the estimate is largest after the stimulus, and on what.
 *
 * @since 3.0.0
 */
struct AnalyzePeak
{
    double time = 0.0;                                  /**< Its time in seconds. */
    int sample = 0;                                     /**< Its sample. */
    int hemisphere = 0;                                 /**< 0 left, 1 right. */
    int vertex = 0;                                     /**< Its vertex of the subject's surfaces. */
    double value = 0.0;                                 /**< Its value. */
    std::string label;                                  /**< Its aparc label; "unknown" without a parcellation. */
    Eigen::Vector3d position = Eigen::Vector3d::Zero(); /**< Position of the source in MRI surface RAS, metres. */

    /** @return The peak as JSON, positions in mm with their frame. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief What a pick on the cortex names: the vertex, its label and where it lies in the MRI.
 *
 * @since 3.0.0
 */
struct AnalyzePick
{
    int hemisphere = -1;                                /**< 0 left, 1 right. */
    int vertex = -1;                                    /**< Vertex of the subject's surfaces. */
    std::string surface;                                /**< The surface whose vertex position is given: pial or white (also for a pick on inflated). */
    std::string label;                                  /**< aparc label; "unknown" without a parcellation. */
    Eigen::Vector3d position = Eigen::Vector3d::Zero(); /**< MRI surface RAS, metres. */
    std::optional<Eigen::Vector3d> scanner;             /**< Scanner RAS of the subject's T1, metres, when the T1 is loaded. */
    std::optional<Eigen::Vector3i> voxel;               /**< Voxel of the T1 when it is loaded. */
    std::optional<double> value;                        /**< The estimate at this vertex at the time shown, if it has one. */

    /** @return The pick as JSON, positions in mm with their frame named. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @brief The document of MNE Analyze: subject, opened files, estimate, view and pick, and their operations.
 *
 * Every operation changes the document and tells the listeners what changed, so the window redraws; the commands
 * of analyze_commands.h call these. Qt-free and without a window, so tests and the headless runner use it alike.
 *
 * @since 3.0.0
 */
class AnalyzeSession
{
public:
    /** @brief What changed. */
    enum class Change
    {
        Subject,        /**< The subject or its surfaces. */
        Files,          /**< A file was opened or closed. */
        Estimate,       /**< The source estimate. */
        View,           /**< The view state. */
        Step,           /**< The workflow step. */
        Pick,           /**< The pick. */
        Selection,      /**< The file shown in the File contents tile. */
        Coregistration, /**< The coregistration of the Alignment step. */
        Labels,         /**< The label time courses of the Labels step. @since 3.0.0 */
        Dipoles         /**< The dipoles of the Dipoles step or the one selected. @since 3.0.0 */
    };

    /** @brief A file of the session. */
    struct File
    {
        std::string id;                                    /**< "f1", "f2", ... */
        std::shared_ptr<const AnalyzeFileContent> content; /**< What it holds. */
        std::string project;                               /**< The id of the project it came from; empty if opened alone. */
        std::string subject;                               /**< The subject it belongs to: that of a source estimate (named by a -stc.h5 or given, an .stc names none), a head to MRI transform, a forward or inverse operator (the subject open when it opened, or the next one opened); empty when unknown or for files of no subject. @since 3.0.0 */
        std::filesystem::file_time_type modified{};        /**< When the file was written, as it was read: one written again since is read again when it is opened again. @since 3.0.0 */
        JSONArray processing{};                            /**< Batch nodes that produced this file, in input order. @since 3.0.0 */
    };

    /**
     * @brief What apply_inverse() replaces and exchange_estimate() brings back: the estimate on the subject's own
     * cortex with the label time courses, the pick, the view and whether a morph was shown instead.
     *
     * @since 3.0.0
     */
    struct EstimateState
    {
        std::optional<AnalyzeEstimate> estimate;            /**< The estimate on the cortex of the subject's own; none before one. */
        std::optional<AnalyzeLabelCourses> labels;          /**< The label time courses shown. */
        std::shared_ptr<const ConnectivityNetwork> network; /**< Connectivity derived from the replaced estimate. */
        std::optional<AnalyzePick> pick;                    /**< The pick. */
        AnalyzeViewState view;                              /**< The view. */
        bool morph_shown = false;                           /**< Whether the morph of show_morph() was shown. */
    };

    /**
     * @brief What apply_inverse() computes from, taken from the session by plan_estimate() so that
     * compute_estimate() may run on another thread while the session changes: the inverse operator and the evoked
     * responses opened last, the subject the estimate goes on, what to compute and eLORETA weights to reuse. Holds
     * only immutable data shared with the session.
     *
     * @since 3.0.0
     */
    struct EstimateRequest
    {
        std::string method = "dSPM";                       /**< "dSPM", "sLORETA", "MNE" or "eLORETA". */
        double snr = 3.0;                                  /**< The SNR; lambda2 = 1 / snr^2. */
        int condition = 0;                                 /**< Index of the condition. */
        bool baseline = true;                              /**< Whether the pre-stimulus mean is subtracted. */
        bool normal = false;                               /**< Whether the normal component is kept (pick_ori="normal"). */
        std::string inverse_id;                            /**< The file id of the inverse operator. */
        std::shared_ptr<const AnalyzeFileContent> inverse; /**< The inverse operator. */
        std::string evoked_id;                             /**< The file id of the evoked responses. */
        std::shared_ptr<const AnalyzeFileContent> evoked;  /**< The evoked responses. */
        AnalyzeSubject subject;                            /**< The subject the estimate goes on: the subject's own, also while a morph is shown. */
        std::shared_ptr<const ELoretaWeights> eloreta;     /**< eLORETA weights of an earlier estimate of this operator and SNR; nullptr for none. */
    };

    /**
     * @brief What compute_estimate() makes: the estimate and, for eLORETA, its source weights to reuse.
     *
     * @since 3.0.0
     */
    struct ComputedEstimate
    {
        AnalyzeEstimate estimate;                      /**< The estimate. */
        std::shared_ptr<const ELoretaWeights> eloreta; /**< The eLORETA weights; nullptr for another method. */
    };

    AnalyzeSession();

    //=========================================================================================================
    /**
     * @param[in] listener  Called after a change.
     *
     * @return Its id for remove_listener().
     */
    int add_listener(std::function<void(Change change)> listener);

    /** @param[in] id   A listener. */
    void remove_listener(int id);

    //=========================================================================================================
    /**
     * Opens a FreeSurfer subject: its pial, white and inflated surfaces and the aparc parcellation of both
     * hemispheres. What belongs to another subject is not shown on it (D45): the estimate of another subject goes
     * (its file stays open; the Morph step morphs an estimate), the head to MRI transforms, forward and inverse
     * operators and the coregistration of another subject are no longer used; subject_notes() says what went.
     * Files opened before any subject belong to this one; an estimate file of this subject is shown.
     *
     * @param[in] subjects_dir  SUBJECTS_DIR.
     * @param[in] subject       The subject.
     *
     * @return Nothing, or why it does not open (NotFound without surfaces).
     */
    Expected<void> open_subject(const std::filesystem::path& subjects_dir, const std::string& subject);

    /** @return What the last open_subject(), open_file() or set_file_subject() did not show or use, and why; one line each. @since 3.0.0 */
    [[nodiscard]] const std::vector<std::string>& subject_notes() const
    {
        return m_subjectNotes;
    }

    /** @return A number that changes with every note of subject_notes(), so that each is told once. @since 3.0.0 */
    [[nodiscard]] std::uint64_t subject_notes_serial() const
    {
        return m_subjectNotesSerial;
    }

    /** @return The subject. */
    [[nodiscard]] const AnalyzeSubject& subject() const
    {
        return m_subject;
    }

    //=========================================================================================================
    /**
     * Opens a file: reads it with the reader of its kind; a project opens every file it holds or names (a file
     * already open stays open once), a source estimate of one hemisphere the other one too.
     *
     * An estimate is shown when it belongs to the subject open (or none is open): a -stc.h5 names its subject, an
     * .stc does not, so it waits for @p subject or set_file_subject(), as MNE-Python's stc.plot() needs a subject;
     * subject_notes() says why one is not shown.
     *
     * @param[in] path      The file.
     * @param[in] kind      Its kind; Unknown to find it.
     * @param[in] subject   The subject it belongs to (File::subject); empty to take it from the file or, for a
     *                      transform or an operator, the subject open. A -stc.h5 of another subject is refused.
     *
     * @return The ids of the opened files, the file itself first; or why it does not open.
     */
    Expected<std::vector<std::string>> open_file(const std::filesystem::path& path, AnalyzeFileKind kind = AnalyzeFileKind::Unknown, const std::string& subject = {});

    /**
     * Names the subject an opened file belongs to: a source estimate read from an .stc (with the other hemisphere's
     * file), a head to MRI transform or an operator. An estimate of the subject open is shown.
     *
     * @param[in] id        The file.
     * @param[in] subject   The subject.
     *
     * @return Nothing, or why not: NotFound without the file, InvalidArgument for an estimate whose vertices are not
     *         of the subject open or of a -stc.h5 that names another subject.
     *
     * @since 3.0.0
     */
    Expected<void> set_file_subject(const std::string& id, const std::string& subject);

    /**
     * Opens a file closed by an undo again under the id it had, which agents and later steps name it by; a new id
     * when that one is open.
     *
     * @param[in] path  The file.
     * @param[in] id    The id it had.
     *
     * @return The ids of the opened files, the file itself first; or why it does not open.
     *
     * @since 3.0.0
     */
    Expected<std::vector<std::string>> reopen_file(const std::filesystem::path& path, const std::string& id);

    /** @return Revision used to discard staged work if its document changed. @since 3.0.0 */
    [[nodiscard]] std::uint64_t revision() const
    {
        return m_revision;
    }

    /** Install a verified set of new files, assigning stable IDs on first use. @since 3.0.0 */
    void append_results(std::vector<File>& files);

    /** Attach the processing nodes to a recording, evoked, covariance or inverse result. Never runs saved operations. @since 3.0.0 */
    void set_processing(const std::string& id, const JSONArray& processing);

    /** @param[in] id   A file. @return Whether it was open. */
    bool close_file(const std::string& id);

    /** Closes every file, the subject and the estimate, and resets the view. */
    void clear();

    /** @return The opened files, in the order they were opened. */
    [[nodiscard]] const std::vector<File>& files() const
    {
        return m_files;
    }

    /** @param[in] id   A file id. @return The file, or nullptr. */
    [[nodiscard]] const File* file(const std::string& id) const;

    /** @param[in] kind  A kind. @return The file of that kind opened last, or nullptr. */
    [[nodiscard]] const File* latest(AnalyzeFileKind kind) const;

    /** @return The selected evoked response, otherwise the most recently opened one. @since 3.0.0 */
    [[nodiscard]] const File* displayed_evoked() const;

    /**
     * @param[in] kind  A kind.
     *
     * @return The file of that kind opened last that belongs to the subject open (or to no subject while none is
     *         open), or nullptr: a head to MRI transform of another subject places nothing on this one.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const File* latest_of_subject(AnalyzeFileKind kind) const;

    /** @param[in] id   The file the File contents tile shows. @return Whether it is open. */
    bool select_file(const std::string& id);

    /** @return The file the File contents tile shows; empty for none. */
    [[nodiscard]] const std::string& selected_file() const
    {
        return m_selected;
    }

    //=========================================================================================================
    /**
     * Applies the inverse operator opened last to a condition of the displayed evoked responses, as
     * mne.minimum_norm.apply_inverse with pick_ori=None: the mean of @p baseline subtracted, lambda2 = 1 / SNR^2.
     *
     * @param[in] method        "dSPM", "sLORETA", "MNE" or "eLORETA".
     * @param[in] snr           The SNR; lambda2 = 1 / snr^2.
     * @param[in] condition     Index of the condition.
     * @param[in] baseline      Whether the mean of the pre-stimulus interval is subtracted first.
     * @param[in] normal        Whether the component normal to the cortex is kept (pick_ori="normal"), else the norm of
     *                          the orientations (pick_ori=None).
     *
     * @return What the estimate replaced, for exchange_estimate() to bring back; or why there is none (NotFound
     *         without an inverse or evoked responses; InvalidArgument for a condition the evoked responses do not have,
     *         an SNR that is not positive or an inverse operator whose source space is not on the cortex of the
     *         subject), and nothing changed. A morph shown goes back to the subject. estimate() is the new estimate.
     */
    Expected<EstimateState> apply_inverse(const std::string& method, double snr, int condition, bool baseline = true, bool normal = false);

    //=========================================================================================================
    /**
     * The first of the three parts of apply_inverse(): takes what the estimate is computed from out of the session.
     *
     * @param[in] method        "dSPM", "sLORETA", "MNE" or "eLORETA".
     * @param[in] snr           The SNR; lambda2 = 1 / snr^2.
     * @param[in] condition     Index of the condition.
     * @param[in] baseline      Whether the mean of the pre-stimulus interval is subtracted first.
     * @param[in] normal        Whether the normal component is kept, else the norm of the orientations.
     *
     * @return The request, or why there is none (NotFound, InvalidArgument as apply_inverse()).
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<EstimateRequest> plan_estimate(const std::string& method, double snr, int condition, bool baseline = true, bool normal = false) const;

    //=========================================================================================================
    /**
     * The second part of apply_inverse(), on any thread: reads the condition, checks that the source space of the
     * inverse operator lies on the subject's cortex and applies the operator. Touches no session.
     *
     * @param[in] request   What plan_estimate() took.
     *
     * @return The estimate, or why there is none (InvalidArgument as apply_inverse(), Io).
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<ComputedEstimate> compute_estimate(const EstimateRequest& request);

    //=========================================================================================================
    /**
     * The last part of apply_inverse(): shows the estimate computed, as apply_inverse() does, if what it was
     * computed from is still open.
     *
     * @param[in] request   What plan_estimate() took.
     * @param[in] computed  What compute_estimate() made of it.
     *
     * @return What the estimate replaced, for exchange_estimate(); or InvalidArgument if the inverse operator,
     *         the evoked responses or the subject changed meanwhile, and nothing changed.
     *
     * @since 3.0.0
     */
    Expected<EstimateState> show_estimate(const EstimateRequest& request, ComputedEstimate computed);

    /**
     * Swaps the estimate on the subject's own cortex, the label time courses, the pick, the view and whether a morph
     * is shown with @p state: what apply_inverse() replaced comes back and @p state then holds what was shown, so
     * the same call undoes and redoes it. Nothing is copied. Listeners hear Subject (when a morph comes or goes),
     * Estimate, Labels, Pick and View.
     *
     * @param[in, out] state    What apply_inverse() returned, or what the call before left.
     *
     * @since 3.0.0
     */
    void exchange_estimate(EstimateState& state);

    //=========================================================================================================
    /**
     * Reduces the estimate shown to labels of a parcellation of the subject, as
     * mne.extract_label_time_course(stc, labels, src, mode) for each mode; listeners hear Labels.
     *
     * @param[in] labels        Labels of the parcellation, e.g. "superiortemporal-lh"; empty for the label of the peak.
     * @param[in] modes         "mean", "mean_flip", "pca_flip", "max" or "auto"; mean_flip and pca_flip need the
     *                          source space of a computed estimate.
     * @param[in] parcellation  The parcellation, e.g. "aparc": label/<hemi>.<parcellation>.annot of the subject.
     *
     * @return The time courses, or why there are none (NotFound without an estimate or the parcellation,
     *         InvalidArgument for an unknown label or mode).
     */
    Expected<const AnalyzeLabelCourses*> extract_label_courses(const std::vector<std::string>& labels, const std::vector<std::string>& modes, const std::string& parcellation = "aparc");
    /** @return The label time courses; nullptr for none. */
    [[nodiscard]] const AnalyzeLabelCourses* label_courses() const
    {
        return m_labels ? &*m_labels : nullptr;
    }
    /** @param[in] courses  Label time courses to show, or none (undo); listeners hear Labels. */
    void set_label_courses(std::optional<AnalyzeLabelCourses> courses);
    /**
     * @param[in] parcellation  A parcellation of the subject, e.g. "aparc".
     *
     * @return The names of its labels, as mne.read_labels_from_annot names and sorts them; NotFound without it.
     */
    [[nodiscard]] Expected<std::vector<std::string>> label_names(const std::string& parcellation = "aparc") const;

    //=========================================================================================================
    /**
     * Shows an estimate morphed to another subject on that subject's cortex; the subject and estimate shown so far
     * are kept to go back to (swap_morph()). Listeners hear Subject and Estimate.
     *
     * @param[in] subject   The subject morphed to, e.g. fsaverage, as load_analyze_subject() reads it.
     * @param[in] estimate  The morphed estimate, on the vertices of @p subject.
     */
    void show_morph(AnalyzeSubject subject, AnalyzeEstimate estimate);
    /** Swaps the subject and estimate shown with the ones kept by show_morph(). @return Whether there was a morph. */
    bool swap_morph();
    /** @return Whether the estimate shown is a morph of show_morph(). */
    [[nodiscard]] bool morph_shown() const
    {
        return m_morphShown;
    }
    /** @return The subject of the side not shown, of show_morph(); empty without a morph. */
    [[nodiscard]] std::string morph_other_subject() const
    {
        return m_morphOther ? m_morphOther->first.name : std::string();
    }

    /** @return The estimate shown; nullptr for none. */
    [[nodiscard]] const AnalyzeEstimate* estimate() const
    {
        return m_estimate ? &*m_estimate : nullptr;
    }

    /** @return Where the estimate shown is largest after the stimulus; nothing without an estimate. */
    [[nodiscard]] std::optional<AnalyzePeak> peak() const;

    //=========================================================================================================
    /** @return The dipoles of the Dipoles step; nullptr for none. @since 3.0.0 */
    [[nodiscard]] const AnalyzeDipoles* dipoles() const
    {
        return m_dipoles ? &*m_dipoles : nullptr;
    }

    /** @param[in] dipoles  The dipoles to show, or none; listeners hear Dipoles. @since 3.0.0 */
    void set_dipoles(std::optional<AnalyzeDipoles> dipoles);

    /**
     * @param[in] index     A dipole, or -1 for none.
     *
     * @return Whether it is one of the dipoles (or -1); listeners hear Dipoles.
     *
     * @since 3.0.0
     */
    bool select_dipole(int index);

    /**
     * @param[in] index     A dipole.
     *
     * @return Where it lies: in the head, in the MRI with the session's head to MRI transform and next to which vertex
     *         of the subject's white matter surfaces (both hemispheres searched), with its aparc label; nothing for
     *         no dipole.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<AnalyzeDipolePlace> dipole_place(int index) const;

    /**
     * @param[in] ecd       A dipole in head coordinates, e.g. a kept one.
     *
     * @return Where it lies, as dipole_place() gives it for the dipoles of the step.
     *
     * @since 3.0.0
     */
    [[nodiscard]] AnalyzeDipolePlace place_of(const ECD& ecd) const;

    //=========================================================================================================
    /**
     * Picks a vertex of the subject's cortex: its label, position and MRI voxel; the crosshair moves there.
     *
     * @param[in] hemisphere    0 left, 1 right.
     * @param[in] vertex        The vertex.
     *
     * @return The pick, or why it is no vertex of the subject (InvalidArgument, NotFound without a subject).
     */
    Expected<AnalyzePick> pick(int hemisphere, int vertex);

    /** @return The last pick; nothing before one. */
    [[nodiscard]] const std::optional<AnalyzePick>& last_pick() const
    {
        return m_pick;
    }

    //=========================================================================================================
    /** @return The view state. */
    [[nodiscard]] const AnalyzeViewState& view() const
    {
        return m_view;
    }

    /** @param[in] view  The new view state; listeners hear View. */
    void set_view(AnalyzeViewState view);

    /** @return The thresholds the views use: the automatic ones of the estimate, or the view's. */
    [[nodiscard]] std::array<double, 3> effective_thresholds() const;

    /**
     * @return The colour map the estimate is drawn with: the view's, or for "auto" the one of MNE-Python's
     *         colormap="auto": "mne" (two-sided) when the estimate has a negative value, else "hot".
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string shown_colormap() const;

    /**
     * What the connectivity of the labels of the Labels step needs, as MNE-Python's example of label connectivity: the
     * epochs of the raw data, the inverse operator, method, SNR and orientation of the estimate shown, the labels and
     * the first mode of their time courses.
     *
     * @param[in] raw      The raw data; empty for the raw data opened last.
     * @param[in] events   The event ids of the epochs.
     * @param[in] epochs   Window, baseline and rejection.
     *
     * @return The request; NotFound without raw data (spectral connectivity needs single trials, not the averaged
     *         time courses), without an estimate computed here or without time courses of two labels or more.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<AnalyzeLabelEpochsRequest> plan_label_epochs(const std::filesystem::path& raw, const std::vector<int>& events, const EpochParameters& epochs) const;

    /**
     * @return The centroids of the labels of the Labels step on the white matter surface (MRI surface RAS, m), one row
     *         per label; NotFound without them or a label without vertices.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Expected<Eigen::MatrixX3f> label_centroids() const;

    /**
     * Shows a connectivity network of the labels of the Labels step; listeners hear Labels.
     *
     * @param[in] network   The network, one node per label.
     *
     * @since 3.0.0
     */
    void set_network(ConnectivityNetwork network);

    /** @return The network of set_network(); nullptr for none. @since 3.0.0 */
    [[nodiscard]] const ConnectivityNetwork* network() const
    {
        return m_network.get();
    }

    /** @return The displayed estimate's clock, or the evoked clock when comparing another response. @since 3.0.0 */
    [[nodiscard]] std::optional<AnalyzeTimeline> timeline() const;

    /**
     * Plays on: while the view plays, the time runs by @p elapsed seconds of the clock (analyze_playback_step());
     * playback stops at the end without loop and without a timeline. Not undoable: playback is not an edit.
     *
     * @param[in] elapsed   Seconds of the clock since the last call.
     *
     * @return Whether the view changed; listeners hear View.
     *
     * @since 3.0.0
     */
    bool advance_playback(double elapsed);

    /**
     * Shows the source estimate of an opened .stc file (with the other hemisphere's file if it is open), so that
     * several estimates opened can be switched between.
     *
     * @param[in] id    The id of an opened source estimate file.
     *
     * @return What the estimate replaced, for exchange_estimate(); or why it is not shown (NotFound for no such file,
     *         InvalidArgument for another kind or while a morph is shown).
     *
     * @since 3.0.0
     */
    Expected<EstimateState> show_estimate_file(const std::string& id);

    /** @return The workflow step. */
    [[nodiscard]] const std::string& step() const
    {
        return m_step;
    }

    /** @param[in] step  A step id of analyze_steps(). @return Whether it is one. */
    bool set_step(const std::string& step);

    //=========================================================================================================
    /** @return The coregistration of the Alignment step. */
    [[nodiscard]] const AnalyzeCoregistration& coregistration() const
    {
        return m_coreg;
    }

    /** @param[in] coreg   The new coregistration; listeners hear Coregistration. */
    void set_coregistration(AnalyzeCoregistration coreg);

    //=========================================================================================================
    /**
     * @return The head to MRI transform: of the coregistration of the Alignment step, else of a transform file
     *         opened, else of the inverse operator or forward solution opened (inverted); nothing if none is there.
     */
    [[nodiscard]] std::optional<Transform> head_to_mri() const;

    /** @return Where head_to_mri() comes from, e.g. "sample_audvis_raw-trans.fif" or "coregistration"; empty without one. */
    [[nodiscard]] std::string head_to_mri_source() const;

    //=========================================================================================================
    /**
     * @param[in] step   A step of analyze_steps().
     *
     * @return Whether the session has what the step makes, as the stepper marks it done: data a file or a subject,
     *         anatomy a source space and a BEM solution, alignment a head to MRI transform, forward a forward solution,
     *         covariance a noise covariance, inverse an inverse operator, results an estimate, labels label time
     *         courses, morph a morphed estimate and dipoles dipoles; the movie is the window's.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool step_done(std::string_view step) const;

    //=========================================================================================================
    /**
     * @return The MRI volume of the session: the volume opened last, else the T1 of the subject, read once.
     *         nullptr without either.
     */
    [[nodiscard]] std::shared_ptr<const MRIVolume> mri() const;

    /** @return The opened MNA project the files came from, the last one; nullptr for none. */
    [[nodiscard]] std::shared_ptr<const Project> project() const;

    //=========================================================================================================
    /**
     * Writes an MNA project of the opened files, as MNE Inspect exported one.
     *
     * @param[in] path      The project file: .mna references the files, .mnx embeds them.
     *
     * @return Nothing, or why it was not written.
     */
    Expected<void> write_project(const std::filesystem::path& path) const;

    //=========================================================================================================
    /** @return The session as JSON, for the session document: subject, files, estimate, view and step. */
    [[nodiscard]] JSONObject to_json() const;

    /**
     * Opens what a document of to_json() names; files that do not open are reported, the rest opens.
     *
     * @param[in] json  The document.
     *
     * @return The files that did not open, with why.
     */
    std::vector<std::string> from_json(const JSONObject& json);

    /** @return The state for status commands and ui.inspect: subject, files, step, estimate, peak, pick, view. */
    [[nodiscard]] JSONObject status() const;

    //=========================================================================================================
    /**
     * @param[in] hemisphere    0 (left) or 1 (right).
     * @param[in] vertex        A vertex of the subject's surfaces.
     * @param[in] surface       The surface, e.g. "white" or "pial".
     *
     * @return Where the vertex lies on that surface in MRI surface RAS (m); none for no such vertex or surface.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<Eigen::Vector3d> vertex_position(int hemisphere, int vertex, const std::string& surface) const;

private:
    void notify(Change change);
    [[nodiscard]] Expected<EstimateRequest> plan_estimate_for(const File* inverseFile, const File* evokedFile, const std::string& method, double snr, int condition, bool baseline, bool normal) const;
    Expected<EstimateState> apply_planned_estimate(Expected<EstimateRequest> request);
    void swap_morph_sides();
    std::string add_file(std::shared_ptr<const AnalyzeFileContent> content, const std::string& project, const std::string& subject);
    [[nodiscard]] std::string subject_of(const AnalyzeFileContent& content, const std::string& given) const;
    void add_subject_note(std::string note);
    Expected<void> load_estimate_files(const File& file);
    Expected<void> show_estimate_files(AnalyzeEstimate estimate);
    [[nodiscard]] std::string label_of(int hemisphere, int vertex) const;
    [[nodiscard]] Expected<std::vector<Label>> parcellation_labels(const std::string& parcellation) const;

    AnalyzeSubject m_subject;
    std::vector<File> m_files;
    std::optional<AnalyzeEstimate> m_estimate;
    std::optional<AnalyzeLabelCourses> m_labels;
    std::shared_ptr<const ConnectivityNetwork> m_network;
    std::optional<AnalyzeDipoles> m_dipoles;
    std::optional<std::pair<AnalyzeSubject, std::optional<AnalyzeEstimate>>> m_morphOther;
    bool m_morphShown = false;
    std::optional<AnalyzePick> m_pick;
    AnalyzeViewState m_view;
    AnalyzeCoregistration m_coreg;
    std::string m_step{"data"};
    std::string m_selected;
    std::uint64_t m_revision = 0;
    int m_nextFile = 1;
    std::string m_reopenedId; /**< The id the next added file takes (reopen_file()); empty for a new one. */
    std::map<int, std::function<void(Change)>> m_listeners;
    int m_nextListener = 1;
    std::vector<std::string> m_subjectNotes; // what the last change of subject or file did not show, and why
    std::uint64_t m_subjectNotesSerial = 0;
    mutable std::optional<std::tuple<const double*, bool, std::array<double, 3>>> m_autoThresholds; // the automatic thresholds of the estimate's data, one- or two-sided
    mutable std::shared_ptr<const MRIVolume> m_t1;
    mutable std::filesystem::path m_t1Path;
    std::vector<std::pair<std::weak_ptr<const AnalyzeFileContent>, std::shared_ptr<const ELoretaWeights>>> m_eloreta;
};

} // namespace mne

#endif // MNE_ANALYZE_SESSION_H
