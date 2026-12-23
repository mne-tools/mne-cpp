//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_profile.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MNE Inspect, the light quick viewer beside MNE Analyze (D62, T27.1): a profile of MNE Analyze's core and
 *           views - its name, gold icon and accent, a registry of commands that only read, the viewer's window, and
 *           the hand-over of the opened files to MNE Analyze and MNE Browse.
 */

#ifndef MNE_INSPECT_PROFILE_H
#define MNE_INSPECT_PROFILE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <analyze_session.h>
#include <analyze_window.h>

#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @return The application icon of MNE Inspect ("In" with the gold waves of 2.x), 256 x 256 PNG compiled into the
 *         program by mne_embed_resource() from resources/images/appIcons/icon_mne_inspect_256x256.png.
 *
 * @since 3.0.0
 */
std::span<const std::uint8_t> inspect_icon_png();

//=============================================================================================================
/**
 * @return The description of MNE Inspect: its program, title, version, icon and the gold accent of its icon; the
 *         files given on its command line are opened.
 *
 * @since 3.0.0
 */
viz::ApplicationDescription inspect_application_description();

//=============================================================================================================
/**
 * @return What the window of MNE Analyze shows as MNE Inspect: no cookbook, the subject a file lies beside opened
 *         with it, and the hand-over to MNE Analyze and MNE Browse under the opened files.
 *
 * @since 3.0.0
 */
AnalyzeWindowProfile inspect_window_profile();

//=============================================================================================================
/**
 * The admission of MNE Inspect's registry (CommandRegistry::set_admission()): it takes the commands that read and
 * those that change only what is shown (effects observe and configure), and withholds the others - every command
 * that writes files ("read_only") or talks to the network - and the steps of the analysis, which belong to MNE
 * Analyze ("analysis_only": the cookbook's step, anatomy, alignment, forward, covariance, inverse, morph, movie and
 * dipole fit, computing an estimate, label time courses or connectivity, and the sample data with its dSPM). The one
 * exception on desktop is explicit: the library's flag, rate and note (InspectLibraryCommands::kAnnotationWriters)
 * may write annotations in the user's settings. The browser also withholds desktop actions and agent consent.
 *
 * @param[in] entry     An entry of the registry.
 *
 * @return Nothing for an entry MNE Inspect has, else the error invoking it answers with: the code, what it would
 *         do and the hint to continue in MNE Analyze (inspect.handover.analyze).
 *
 * @since 3.0.0
 */
std::optional<CommandError> inspect_admission(const CommandEntry& entry);

//=============================================================================================================
/**
 * @return The folder of the installed programs MNE Inspect is one of (bin): the folder of its executable, or of
 *         its application bundle on macOS (bin/mne_inspect.app/Contents/MacOS gives bin).
 *
 * @since 3.0.0
 */
std::filesystem::path inspect_bin_dir();

//=============================================================================================================
/**
 * @brief The command line that hands the opened files over to another application.
 *
 * @since 3.0.0
 */
struct InspectHandover
{
    std::string application{};                  /**< "mne_analyze" or "mne_browse". */
    std::filesystem::path program{};            /**< Its executable beside MNE Inspect. */
    std::vector<std::filesystem::path> files{}; /**< The files and subject folder it opens, in order. */

    /** @return The arguments: the files in UTF-8. @since 3.0.0 */
    [[nodiscard]] std::vector<std::string> arguments() const;
};

//=============================================================================================================
/**
 * Says how MNE Inspect hands what is open over to another application: MNE Analyze gets the subject's folder and
 * every file opened (a project's members come with the project), MNE Browse the raw data shown in the file
 * inspector, else the last raw data opened.
 *
 * @param[in] application   "mne_analyze" or "mne_browse".
 * @param[in] session       The session of the opened files.
 * @param[in] bin_dir       The folder of the programs (inspect_bin_dir()).
 *
 * @return The command line, or an error: unknown_application, nothing_open (no file for MNE Analyze), no_raw (no
 *         raw data for MNE Browse), not_installed (the program is not in @p bin_dir).
 *
 * @since 3.0.0
 */
std::expected<InspectHandover, CommandError> inspect_handover(std::string_view application, const AnalyzeSession& session, const std::filesystem::path& bin_dir);

//=============================================================================================================
/**
 * @brief Registers the commands of MNE Inspect beside the analyze.* commands it keeps.
 *
 * | Id | Does |
 * |---|---|
 * | inspect.handover.analyze | Continue in MNE Analyze: starts it with the subject and the files opened |
 * | inspect.handover.browse | Open in MNE Browse: starts it with the raw data shown |
 *
 * Both take {"launch": false} to return the command line without starting the program.
 *
 * @since 3.0.0
 */
class InspectCommands
{
public:
    //=========================================================================================================
    /**
     * Registers the commands.
     *
     * @param[in] application   The application; it outlives the commands.
     * @param[in] session       The session; it outlives the commands.
     * @param[in] bin_dir       The folder of the programs handed over to; empty for inspect_bin_dir().
     */
    InspectCommands(viz::Application& application, const AnalyzeSession& session, std::filesystem::path bin_dir = {});

    InspectCommands(const InspectCommands&) = delete;
    InspectCommands& operator=(const InspectCommands&) = delete;

    /** @return The errors of registering the commands; empty when every command registered. */
    [[nodiscard]] const std::vector<std::string>& errors() const
    {
        return m_errors;
    }

private:
    void add_handover(std::string id, std::string application, std::string label, std::string description);

    viz::Application& m_application;
    const AnalyzeSession& m_session;
    std::filesystem::path m_binDir;
    std::vector<std::string> m_errors;
};

} // namespace mne

#endif // MNE_INSPECT_PROFILE_H
