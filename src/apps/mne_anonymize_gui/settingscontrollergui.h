//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     settingscontrollergui.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.0
 * @date     May, 2020
 * @brief    SettingsControllerGui class declaration.
 */

#ifndef MNEANONYMIZE_SETTINGSCONTROLLERGUI_H
#define MNEANONYMIZE_SETTINGSCONTROLLERGUI_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "settingscontrollercl.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE MNEANONYMIZE
//=============================================================================================================

namespace MNEANONYMIZE
{

//=============================================================================================================
/**
 * Controller of mne_anonymize_gui, the GUI version of mne_anonymize, in standard C++. It owns the FiffAnonymizer
 * configured from the command line, checks the files the user picks and runs the anonymizer; what it shows goes
 * to a View, which the main window implements, so it runs without a GUI as well.
 *
 * @brief Controller for the GUI version of mne_anonymize.
 */
class SettingsControllerGui : public SettingsControllerCl
{
public:
    //=========================================================================================================
    /**
     * The options of the anonymizer the window shows, as the command line set them.
     *
     * @since 3.0.0
     */
    struct Options
    {
        bool bruteMode = false;                      /**< Anonymize more fields. */
        bool mneEnvironment = false;                 /**< Anonymize the MNE environment. */
        std::chrono::year_month_day measurementDate; /**< Measurement date of the output. */
        bool useMeasurementDateOffset = false;       /**< Shift the measurement date instead. */
        int measurementDateOffset = 0;               /**< Days to shift the measurement date. */
        std::chrono::year_month_day subjectBirthday; /**< Birthday of the output. */
        bool useSubjectBirthdayOffset = false;       /**< Shift the birthday instead. */
        int subjectBirthdayOffset = 0;               /**< Days to shift the birthday. */
        std::optional<std::string> subjectHisId;     /**< HIS ID given on the command line. */
    };

    //=========================================================================================================
    /**
     * What the controller shows. Paths are absolute and UTF-8.
     *
     * @since 3.0.0
     */
    class View
    {
    public:
        virtual ~View() = default;

        /**
         * @param[in] path   The input file to show; empty for none.
         */
        virtual void showInFile(const std::string& path) = 0;

        /**
         * @param[in] path   The output file to show; empty for none.
         */
        virtual void showOutFile(const std::string& path) = 0;

        /**
         * @param[in] options   The options to show.
         */
        virtual void showOptions(const Options& options) = 0;

        /**
         * @param[in] message     A status message.
         * @param[in] timeoutMs   How long to show it; 0 until the next one.
         */
        virtual void showStatus(const std::string& message, int timeoutMs) = 0;

        /**
         * @param[in] message   A message the user has to acknowledge.
         */
        virtual void showPopup(const std::string& message) = 0;

        /** Clears the fields that show the information of the input file. */
        virtual void clearInputInfo() = 0;

        /** Shows the information of the input file that the callbacks of inputInfoCallbacks() received. */
        virtual void showInputInfo() = 0;

        /** The output file has been written. */
        virtual void showOutputFileReady() = 0;

        /**
         * @return The callbacks that receive the information of the input file while it is read.
         */
        virtual FiffAnonymizerCallbacks inputInfoCallbacks() = 0;
    };

    //=========================================================================================================
    /**
     * Configures the anonymizer from the command line and connects it to @p view.
     *
     * @param[in] arguments    The command line, arguments[0] being the program, as UTF-8.
     * @param[in] view         What shows the files, options and messages; must outlive the controller.
     */
    SettingsControllerGui(const std::vector<std::string>& arguments, View& view);

    //=========================================================================================================
    /**
     * Shows the files and options of the command line and a ready message.
     *
     * @since 3.0.0
     */
    void showInitialState();

    //=========================================================================================================
    /**
     * @return The anonymizer the options of the view configure.
     *
     * @since 3.0.0
     */
    FiffAnonymizer& anonymizer();

    //=========================================================================================================
    /**
     * Takes the input file the user picked: a readable .fif file, which also sets the default output file;
     * otherwise the view shows why and the previous input file again.
     *
     * @param[in] inFile   Path of the input file, UTF-8.
     */
    void fileInChanged(const std::string& inFile);

    //=========================================================================================================
    /**
     * Takes the output file the user picked: a .fif file, or a directory for the default name in it;
     * otherwise the view shows why and the previous output file again.
     *
     * @param[in] outFile   Path of the output file or directory, UTF-8.
     */
    void fileOutChanged(const std::string& outFile);

    //=========================================================================================================
    /**
     * Anonymizes the input file into the output file.
     */
    void executeAnonymizer();

    //=========================================================================================================
    /**
     * Reads the information of the input file into the view, through a temporary anonymization that is removed.
     *
     * @since 3.0.0
     */
    void readData();

    //=========================================================================================================
    /**
     * Runs the anonymizer.
     */
    int run() override;

private:
    //=========================================================================================================
    /**
     * @return @p path as absolute UTF-8 path with forward slashes, empty for an empty path.
     */
    static std::string absoluteFilePath(const std::filesystem::path& path);

    View& m_view; /**< What shows the files, options and messages. */
};

} // namespace MNEANONYMIZE

#endif // MNEANONYMIZE_SETTINGSCONTROLLERGUI_H
