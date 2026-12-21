//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     settingscontrollercl.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Wayne Mead <wayne.mead@uth.tmc.edu>;
 *           John C. Mosher <John.C.Mosher@uth.tmc.edu>
 * @since    0.1.0
 * @date     September, 2019
 * @brief     SettingsControllerCl class declaration.
 */

#ifndef MNEANONYMIZE_SETTINGSCONTROLLERCL_H
#define MNEANONYMIZE_SETTINGSCONTROLLERCL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mne_anonymize.h"

#include <anonymize_options.h>
#include <fiffanonymizer.h>

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE MNEANONYMIZE
//=============================================================================================================

namespace MNEANONYMIZE
{

//=============================================================================================================
/**
 * Description of what this class is intended to do (in detail).
 *
 * @brief Interface between main and fiffAnonymizer object.
 * @details Handles command line input parameters, parses them and sets up anynymizer member objects, properly,
 *          depending on the different options.
 */
class SettingsControllerCl
{
public:
    using SPtr = std::shared_ptr<SettingsControllerCl>;            /**< Shared pointer type for SettingsControllerCl. */
    using ConstSPtr = std::shared_ptr<const SettingsControllerCl>; /**< Const shared pointer type for SettingsControllerCl. */

    //=========================================================================================================
    /**
     * Default constructor for SettingsControllerCl object.
     */
    SettingsControllerCl();

    //=========================================================================================================
    /**
     * Constructs a SettingsControllerCl object. Like QCommandLineParser::process(), it prints the help or the
     * version and exits when asked for, and exits with 1 on an unknown option.
     *
     * @param[in] arguments    The command line, arguments[0] being the program, as UTF-8.
     */
    explicit SettingsControllerCl(const std::vector<std::string>& arguments);

    //=========================================================================================================
    /**
     * Destroys the SettingsControllerCl object.
     */
    virtual ~SettingsControllerCl() = default;

    SettingsControllerCl(const SettingsControllerCl&) = delete;
    SettingsControllerCl& operator=(const SettingsControllerCl&) = delete;

    //=========================================================================================================
    /**
     * Return the input file, as given or as set.
     *
     */
    std::filesystem::path getFiInFile() const;

    //=========================================================================================================
    /**
     * Return the output file, as given or as set.
     *
     */
    std::filesystem::path getFiOutFile() const;

    //=========================================================================================================
    /**
     * Anonymizes the input file with the command anonymize.run of MNE Anonymize - the command its window and agents
     * run - then deletes or replaces the input as asked.
     *
     * @return 0 on success, 1 otherwise.
     */
    virtual int run();

protected:
    //=========================================================================================================
    /**
     * Configures the CommandLineParser member object with all the necesarry options.
     */
    void initParser();

    //=========================================================================================================
    /**
     * Processes the input parser and configures the state of the FiffAnonymizer instance according to
     * the options selected. Including input and output files treatment, execution modes and anonymizing options.
     *
     * @param[in] arguments The arguments to parse.
     *
     * @return Returns 0 if parsing was successful, 1 otherwise.
     */
    int parseInputs(const std::vector<std::string>& arguments);

    //=========================================================================================================
    /**
     * If the user wants the name of the input file and the output file to be the same, well... it is not possible
     * in this universe other than masking this behaviour with an auxiliary output filename to be used during the
     * anonymizing process. Eventually, once the reading has finished correctly, the input file can be deleted and
     * the output file can then be called as the original input file. This function helps with this process.
     */
    std::string generateRandomFileName();

    //=========================================================================================================
    /**
     * If an output filename is not provided this method generates a default output name.
     */
    std::string generateDefaultOutputFileName();

    //=========================================================================================================
    /**
     * Prints the help text and exits, like QCommandLineParser::showHelp().
     *
     * @param[in] exitCode   The exit code: 0 when the help was asked for, 1 after an error in the options.
     */
    [[noreturn]] void showHelp(int exitCode = 0) const;

private:
    //=========================================================================================================
    /**
     * Processes the input parser and configures the input and output files of the FiffAnonymizer instance.
     *
     * @return Returns 0 if parsing was successful, 1 otherwise.
     */
    int parseInOutFiles();

    //=========================================================================================================
    /**
     * The user might request throught the flag "--delete_input_file_after" to have the input file deleted. If the
     * necessary control measures allow for it, then this function will delete the input file and set the control
     * member bool variable m_bInputFileDeleted to true.
     */
    void deleteInputFile();

    //=========================================================================================================
    /**
     * This function checks if the user has requested to have the input file deleted and if the deletion has been
     * confirmed by the user througha  command line prompt. This command line promt can be bypassed through the
     * m_bDeleteInputFileConfirmation flag, which is accessed through the setDeleteInputFileAfterConfirmation public
     * method.
     */
    bool checkDeleteInputFile();

    //=========================================================================================================
    /**
     * This method is responsible to perform a complete check to see if the output filename should be changed.
     * If the outpuf file has a random name, because the user requested this name to be equal to the input filename.
     * And if the output filename has already been deleted, then it should return a true value. If the input file
     * has not been deleted, this method will prompt the user to delete it. The user might still answer no to this
     * confirmation.
     */
    bool checkRenameOutputFile();

    //=========================================================================================================
    /**
     * This method will rename the output file as the input file. It will be called only after all the necessary
     * verification steps have been tested through the checkRenameOutputFile method.
     * It sets the control member bool flag m_bOutputFileRenamed to true and if verbose mode is on, prints a
     * description message.
     */
    void renameOutputFileAsInputFile();

    //=========================================================================================================
    /**
     * Prints a header message if the Verbose option has been set, a header will be printed during execution, right before the
     * file anonymizationFile signal is sent.
     */
    void printHeaderIfVerbose();

    //=========================================================================================================
    /**
     * Prints a footer line or message if the Verbose option has been set, a header will be printed during execution, right before the
     * file anonymizationFile signal is sent.
     */
    void printFooterIfVerbose();

    //=========================================================================================================
    /**
     *
     * @brief print string to console if the object is set to Verbose Mode on. Or if Silent Mode has not been set.
     *
     * @details Many memeber functions require some text to be printed in the console. This member method allows to abstract from that call
     * the state of the object (Verbose Mode On/Off, Silent Mode On/Off) making it more easily readable.
     *
     * @param[in] str String to print.
     *
     */
    void printIfVerbose(const std::string& str) const;

    //=========================================================================================================
    /**
     * Ends the program with exit code 2 after printing what is wrong with the command line.
     *
     * @param[in] message   What is wrong.
     *
     * @since 3.0.0
     */
    [[noreturn]] void failUsage(const std::string& message) const;

protected:
    FiffAnonymizer::SPtr m_pAnonymizer; /**< The FiffAnonymizer as the options configure it, with the input and output files.*/
    mne::AnonymizeOptions m_options;    /**< The options of anonymize.run, from the command line.*/
    std::string m_sAppName;             /**< Application name.*/
    std::string m_sAppVer;              /**< Application version number.*/
    std::string m_sBuildDate;           /**< Application build date.*/
    std::string m_sBuildHash;           /**< Repository hash whenever the application was built.*/
    std::string m_sProgramName;         /**< Name of the program in the help text.*/

    mne::CommandLineParser m_parser; /**< Parser of the command line options.*/

    std::filesystem::path m_fiInFile;  /**< Input file, as given.*/
    std::filesystem::path m_fiOutFile; /**< Output file, as given or generated.*/

    bool m_bDeleteInputFileAfter;        /**< User's request to delete the input file after anonymization.*/
    bool m_bDeleteInputFileConfirmation; /**< User's request to avoid confirmation prompt for input file deletion.*/
    bool m_bHisIdSpecified;              /**< User specified a "his_id" field to be used if that info is present in the input file.*/

private:
    bool m_bVerboseMode;         /**< Show header when executing.*/
    bool m_bSilentMode;          /**< Avoid any message to the user.*/
    bool m_bInOutFileNamesEqual; /**< Flags user's request to have both input and output files with the same name.*/
    bool m_bInputFileDeleted;    /**< Flags if the input file has been deleted. */
    bool m_bOutFileRenamed;      /**< Flags if the output file has been renamed to match the name the input file had. */
    bool m_bAllowMri = false;    /**< Write a file with MRI data, from which a face can be reconstructed. */
};

} // namespace MNEANONYMIZE

#endif // MNEANONYMIZE_SETTINGSCONTROLLERCL_H
