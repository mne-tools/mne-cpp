//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     settingscontrollercl.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Wayne Mead <wayne.mead@uth.tmc.edu>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           John C. Mosher <John.C.Mosher@uth.tmc.edu>
 * @since    0.1.0
 * @date     September, 2019
 * @brief    SettingsControllerCl class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "settingscontrollercl.h"

#include <anonymize_commands.h>
#include <anonymize_session.h>

#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>
#include <cstdlib>
#include <format>
#include <iostream>
#include <optional>
#include <print>
#include <random>
#include <string_view>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEANONYMIZE;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

const char* const kDescription =
    "\nMNE-CPP Project. UT-Health (McGovern Medical School) Houston, Tx."
    "\nMNE_ANONYMIZE"
    "\nMain authors: Juan Garcia-Prieto <juangpc@gmail.com>"
    "\n              Wayne Mead <wayne.mead@uth.tmc.edu>"
    "\n              Lorenz Esch <lesch@mgh.harvard.edu>"
    "\n"
    "\nMNE_ANONYMIZE removes or modifies Personal Health Information and Personal Identifiable information from a FIFF file."
    "\n\nIf the information exists in the input file, the output file holds what MNE-Python's mne.io.anonymize_info leaves:"
    "\n"
    "\n - Every date (measurement date, file and block IDs, processing history, helium info, annotations, the subject's"
    "\n   birthday) is shifted by one time span, so that the measurement date becomes 2000-01-01 00:00:00 UTC (or the"
    "\n   day of --measurement_date, or every date moves back by --measurement_date_offset days); the age is kept"
    "\n - MAC addresses of the IDs are cleared, the UTC offset is removed"
    "\n - Experimenter, description, subject's names, comment and ID are replaced, the hospital ID becomes 0"
    "\n - Subject's sex becomes unknown and the handedness is removed (unless --keep_his), weight and height 0"
    "\n - Project ID, name, aim, persons and comment, device serial number and site, helium file GUID are replaced"
    "\n - The MNE environment (working directory, command line, the files a solution was computed from) is replaced"
    "\n   unless --keep_mne_environment"
    "\n - The other parts of a split recording are anonymized with its first part and named after its output"
    "\n - The FreeSurfer subject of source spaces is kept unless --source_space_subject gives another"
    "\n "
    "\n - A file with MRI data, from which a face can be reconstructed, is written only with --allow_mri.\n"
    "\nmne_anonymize works on the command line; mne_anonymize_gui is its graphical user interface.\n";

const char* const kGuiHint = "The graphical user interface of mne_anonymize is mne_anonymize_gui.";

std::vector<mne::CommandLineOption> options()
{
    return {
        {{"no-gui"}, "Accepted for compatibility; mne_anonymize always runs on the command line (the GUI is mne_anonymize_gui).", {}, {}},
        {{"version"}, "Show the version of this application.", {}, {}},
        {{"i", "in"}, "File to anonymize.", "infile", {}},
        {{"o", "out"}, "Output file <outfile>. Default \"_anonymized.fif\" will be attached to the input file name.", "outfile", {}},
        {{"v", "verbose"}, "Prints out more information, about each specific anonymized field. Default: false", {}, {}},
        {{"s", "silent"}, "Prints no output to the terminal, other than execution or configuration errors. Default: false", {}, {}},
        {{"d", "delete_input_file_after"},
         "Delete input fiff file after anonymization. A confirmation message will be prompted to the user."
         "Default: false",
         {},
         {}},
        {{"f", "avoid_delete_confirmation"}, "Avoid confirming the deletion of the input fiff file. Default: false", {}, {}},
        {{"md", "measurement_date"},
         "The day the measurement date moves to, at 00:00:00 UTC; every other date moves by the same time span. Format: DDMMYYYY or YYYY-MM-DD, "
         "from 1901-12-14 to 2038-01-19. Default: 01012000, as MNE-Python",
         "date",
         {}},
        {{"mdo", "measurement_date_offset"}, "Shift every date back by this number of days instead (MNE-Python's daysback).", "days", {}},
        {{"his"}, "The subject's ID within the hospital information system written. Default: 0, as MNE-Python", "id#", {}},
        {{"keep_his"}, "Keep these subject fields, as MNE-Python's keep_his: his_id, sex and hand separated by commas, or all.", "fields", {}},
        {{"keep_mne_environment"}, "Keep the working directory and command line of the MNE tools that wrote the file and the files a solution was computed from.", {}, {}},
        {{"source_space_subject"},
         "The FreeSurfer subject written into the source spaces of forward and inverse solutions; rename the subject's folder alike. "
         "Default: kept",
         "subject",
         {}},
        {{"allow_mri"}, "Write a file that holds MRI data, from which a face can be reconstructed and which MNE Anonymize does not anonymize.", {}, {}},
    };
}

// The option named @p name, or nullptr
const mne::CommandLineOption* findOption(const std::vector<mne::CommandLineOption>& all, std::string_view name)
{
    for (const mne::CommandLineOption& option : all) {
        for (const std::string& optionName : option.names) {
            if (optionName == name) {
                return &option;
            }
        }
    }
    return nullptr;
}

// Splits compacted one-letter options as QCommandLineParser does: -vb is -v -b and -ifile.fif is -i file.fif.
// A single dash before a longer option name (-md) stays that option.
std::vector<std::string> expandCompactedOptions(const std::vector<std::string>& arguments)
{
    std::vector<mne::CommandLineOption> all = options();
    all.push_back({{"h", "help"}, {}, {}, {}});

    std::vector<std::string> expanded;
    bool optionsEnded = false;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string& argument = arguments[i];
        optionsEnded = optionsEnded || argument == "--";
        const bool compacted = i > 0 && !optionsEnded && argument.size() > 2 && argument[0] == '-' && argument[1] != '-' && argument.find('=') == std::string::npos;
        const std::string_view body = std::string_view(argument).substr(1);
        if (!compacted || findOption(all, body) != nullptr || findOption(all, body.substr(0, 1)) == nullptr) {
            expanded.push_back(argument);
            continue;
        }
        for (std::size_t k = 0; k < body.size(); ++k) {
            expanded.push_back("-" + std::string(1, body[k]));
            const mne::CommandLineOption* option = findOption(all, body.substr(k, 1));
            if (option != nullptr && !option->valueName.empty()) {
                if (k + 1 < body.size()) {
                    expanded.emplace_back(body.substr(k + 1));
                }
                break;
            }
        }
    }
    return expanded;
}

std::filesystem::path absolutePath(const std::filesystem::path& path)
{
    std::error_code error;
    return std::filesystem::absolute(path, error).lexically_normal();
}

std::string fileName(const std::filesystem::path& path)
{
    return mne::utf8_from_path(path.filename());
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SettingsControllerCl::SettingsControllerCl()
: m_pAnonymizer(std::make_shared<FiffAnonymizer>())
, m_sAppName(APPLICATION_NAME)
, m_sAppVer(APPLICATION_VERSION)
, m_sBuildDate(mne::build_date_time())
, m_sBuildHash(mne::build_hash())
, m_sProgramName("mne_anonymize")
, m_bDeleteInputFileAfter(false)
, m_bDeleteInputFileConfirmation(true)
, m_bHisIdSpecified(false)
, m_bVerboseMode(false)
, m_bSilentMode(false)
, m_bInOutFileNamesEqual(false)
, m_bInputFileDeleted(false)
, m_bOutFileRenamed(false)
{
}

//=============================================================================================================

SettingsControllerCl::SettingsControllerCl(const std::vector<std::string>& arguments)
: SettingsControllerCl()
{
    initParser();
    if (parseInputs(arguments)) {
        mne::Log::critical("Something went wrong during the parsing of input options.");
        return;
    }

    printHeaderIfVerbose();
    printIfVerbose("Executing command: " + mne::join(arguments, " "));
}

//=============================================================================================================

void SettingsControllerCl::initParser()
{
    m_parser = mne::CommandLineParser(kDescription);
    m_parser.add_help_option();
    for (mne::CommandLineOption& option : options()) {
        m_parser.add_option(std::move(option));
    }
}

//=============================================================================================================

void SettingsControllerCl::failUsage(const std::string& message) const
{
    std::println(stderr, "{}: {}", m_sProgramName, message);
    std::exit(2);
}

//=============================================================================================================

void SettingsControllerCl::showHelp(int exitCode) const
{
    std::print("{}", m_parser.help_text(m_sProgramName));
    std::exit(exitCode);
}

//=============================================================================================================

int SettingsControllerCl::parseInputs(const std::vector<std::string>& arguments)
{
    if (!arguments.empty()) {
        m_sProgramName = fileName(mne::path_from_utf8(arguments.front()));
    }
    if (!m_parser.parse(expandCompactedOptions(arguments))) {
        std::println(stderr, "{}: {}", m_sAppName, m_parser.error_text());
        std::exit(1);
    }

    if (m_parser.describe_requested()) {
        std::println("{}", mne::JSONDocument(m_parser.describe_json("mne_anonymize", m_sAppVer)).to_json());
        std::exit(0);
    }

    if (m_parser.is_set("help")) {
        showHelp();
    }

    if (m_parser.is_set("version")) {
        std::println("{} {}", m_sAppName, m_sAppVer);
        std::exit(0);
    }

    if (parseInOutFiles()) {
        return 1;
    }

    if (m_parser.is_set("verbose")) {
        m_bVerboseMode = true;
        m_options.verbose = true;
    }

    if (m_parser.is_set("silent")) {
        m_bSilentMode = true;
        m_bVerboseMode = false;
        m_options.verbose = false;
    }

    if (m_parser.is_set("delete_input_file_after")) {
        m_bDeleteInputFileAfter = true;
    }

    if (m_parser.is_set("avoid_delete_confirmation")) {
        m_bDeleteInputFileConfirmation = false;
    }

    if (m_parser.is_set("measurement_date")) {
        if (m_parser.is_set("measurement_date_offset")) {
            failUsage("Give the measurement date or the measurement date offset, not both.");
        }
        m_options.measurement_date = m_parser.value("measurement_date");
    }

    if (m_parser.is_set("measurement_date_offset")) {
        const std::optional<int> days = mne::to_int(m_parser.value("measurement_date_offset"));
        if (!days) {
            failUsage(std::format("The measurement date offset '{}' is no number of days.", m_parser.value("measurement_date_offset")));
        }
        m_options.shift_measurement_date = true;
        m_options.measurement_date_offset = *days;
    }

    if (m_parser.is_set("his")) {
        m_bHisIdSpecified = true;
        m_options.his_id = m_parser.value("his");
    }

    if (m_parser.is_set("keep_his")) {
        for (const std::string& field : mne::split(m_parser.value("keep_his"), ',', true)) {
            if (field == "all") {
                m_options.keep_his_id = m_options.keep_sex = m_options.keep_hand = true;
            } else if (field == "his_id") {
                m_options.keep_his_id = true;
            } else if (field == "sex") {
                m_options.keep_sex = true;
            } else if (field == "hand") {
                m_options.keep_hand = true;
            } else {
                failUsage(std::format("--keep_his takes his_id, sex, hand or all, not '{}'.", field));
            }
        }
    }

    if (m_parser.is_set("keep_mne_environment")) {
        m_options.keep_mne_environment = true;
    }

    if (m_parser.is_set("source_space_subject")) {
        m_options.source_space_subject = m_parser.value("source_space_subject");
    }

    m_bAllowMri = m_parser.is_set("allow_mri");

    if (const std::vector<std::string> errors = m_options.errors(); !errors.empty()) {
        failUsage(errors.front());
    }

    m_options.configure(*m_pAnonymizer);

    return 0;
}

//=============================================================================================================

int SettingsControllerCl::parseInOutFiles()
{
    if (m_parser.is_set("in")) {
        m_fiInFile = mne::path_from_utf8(m_parser.value("in"));
        std::error_code error;
        if (!std::filesystem::is_regular_file(m_fiInFile, error)) {
            mne::Log::critical("Input file is not a file.");
            return 1;
        }
        m_pAnonymizer->setInFile(mne::utf8_from_path(absolutePath(m_fiInFile)));
    } else {
        mne::Log::critical("No valid input file specified.");
        if (!m_parser.is_set("no-gui")) {
            // Without --no-gui, mne_anonymize used to open its graphical user interface
            mne::Log::critical("{}", kGuiHint);
            std::print("{}", m_parser.help_text(m_sProgramName));
            std::exit(1);
        }
        showHelp(1);
    }

    if (m_parser.is_set("out")) {
        m_fiOutFile = mne::path_from_utf8(m_parser.value("out"));
        std::error_code error;
        if (std::filesystem::is_directory(m_fiOutFile, error)) {
            mne::Log::critical("Error. Output file is infact a folder.");
            return 1;
        }
        if (absolutePath(m_fiInFile) == absolutePath(m_fiOutFile)) {
            m_bInOutFileNamesEqual = true;
            m_fiOutFile = absolutePath(m_fiInFile).parent_path() / mne::path_from_utf8(generateRandomFileName());
        }
    } else {
        generateDefaultOutputFileName();
    }
    // The output differs from the input here (a random name replaces an equal one), so FiffAnonymizer accepts it
    return m_pAnonymizer->setOutFile(mne::utf8_from_path(absolutePath(m_fiOutFile)));
}

//=============================================================================================================

int SettingsControllerCl::run()
{
    if (!m_pAnonymizer->isFileInSet()) {
        mne::Log::critical("Input file has not been specified.");
        mne::Log::critical("Error. Program ends now.");
        return 1;
    }
    if (!m_pAnonymizer->isFileOutSet()) {
        mne::Log::critical("Output file has not been specified.");
        mne::Log::critical("Error. Program ends now.");
        return 1;
    }

    // A face can be reconstructed from MRI data, which is not anonymized: written only when asked for
    if (std::unique_ptr<mne::ByteStream> in = mne::FileByteStream::open(absolutePath(m_fiInFile), mne::FileByteStream::Mode::Read)) {
        if (read_fiff_outline(*in).mri) {
            if (!m_bAllowMri) {
                std::println(stderr, "{}: {} holds MRI data, from which a face can be reconstructed and which MNE Anonymize does not anonymize; "
                                     "nothing is written. Pass --allow_mri to write it anyway.",
                             m_sProgramName, fileName(m_fiInFile));
                return 1;
            }
            std::println(stderr, "{}: warning: {} holds MRI data, from which a face can be reconstructed; it is written unchanged.", m_sProgramName, fileName(m_fiInFile));
        }
    }

    // The command the window of MNE Anonymize and agents run, on a session of its own
    mne::AnonymizeSession session;
    mne::CommandRegistry registry;
    const mne::EngineExpected<void> added = mne::add_anonymize_commands(registry, session);
    mne::JSONObject params = m_options.to_json();
    params.insert("file", m_pAnonymizer->getFileNameIn());
    // Without --out the output is the command's own, so a later part of a split recording writes the whole recording
    // after its first part
    if (m_parser.is_set("out")) {
        params.insert("output", m_pAnonymizer->getFileNameOut());
    }
    // A registry that refuses the commands fails like the command itself
    const mne::CommandOutcome done = added ? registry.invoke("anonymize.run", params)
                                           : mne::CommandOutcome(std::unexpected(mne::CommandError{"failed", added.error().message, ""}));
    if (!done) {
        mne::Log::critical("Error. Program ends now.");
        return 1;
    }

    if (checkDeleteInputFile()) {
        deleteInputFile();
    }

    if (checkRenameOutputFile()) {
        renameOutputFileAsInputFile();
    }

    if (!m_bSilentMode) {
        // The parts of a split recording, each with its output
        const mne::JSONArray written = (*done)["written"].to_array();
        std::string output = fileName(m_fiOutFile);
        for (std::size_t k = 0; k < written.size(); ++k) {
            const std::string part = fileName(mne::path_from_utf8(written[k]["file"].to_std_string()));
            const std::string partOutput = fileName(mne::path_from_utf8(written[k]["output"].to_std_string()));
            if (written.size() > 1) {
                mne::Log::info("{} -> {}", part, partOutput);
            }
            if (part == fileName(m_fiInFile) && !m_bInOutFileNamesEqual) {
                output = partOutput;
            }
        }
        mne::Log::info("\n{}", "MNE Anonymize finished correctly: " + fileName(m_fiInFile) + " -> " + output);
    }

    printFooterIfVerbose();

    return 0;
}

//=============================================================================================================

bool SettingsControllerCl::checkDeleteInputFile()
{
    if (m_bDeleteInputFileAfter) //false by default
    {
        if (!m_bSilentMode) {
            mne::Log::info("You have requested to delete the input file: {}", fileName(m_fiInFile));
        }

        if (m_bDeleteInputFileConfirmation) //true by default
        {
            mne::Log::info("You can avoid this confirmation by using the delete_confirmation [-f] option.");
            // A prompt is not a log message: it must show regardless of the log level.
            std::print("Are you sure you want to delete the input file? [Y/n] ");
            std::fflush(stdout);
            std::string confirmation;
            std::cin >> confirmation;

            if (confirmation == "Y") {
                return true;
            }
        } else {
            return true;
        }
    }
    return false;
}

//=============================================================================================================

void SettingsControllerCl::deleteInputFile()
{
    const std::filesystem::path inFile = absolutePath(m_fiInFile);
    std::error_code error;
    if ((m_bInputFileDeleted = std::filesystem::remove(inFile, error))) {
        printIfVerbose("Input file deleted.");
    } else {
        mne::Log::critical("Unable to delete the input file: {}", mne::utf8_from_path(inFile));
    }
}

//=============================================================================================================

bool SettingsControllerCl::checkRenameOutputFile()
{
    //if both files in and out have the same name, this controller class would already know and a temporary
    //random filename will be in use, during the anonymizing process, for the output file.
    //When this function is called we will check if this needs to be reverted:
    // -if the infile has been deleted already there is no conflict->outfile name = infile name.
    // -if the infile has not been deleted but the user has never been asked. They is asked.
    // -if the infile has not been deleted but the user was already asked, it means they answered NO.
    //      Thus, a warning is shown.
    if (m_bInOutFileNamesEqual) {
        if (m_bDeleteInputFileAfter) {
            if (m_bInputFileDeleted) {
                return true;
            }
        } else {
            m_bDeleteInputFileAfter = true;
            if (checkDeleteInputFile()) {
                deleteInputFile();
                // Renaming over an input that could not be deleted would fail
                return m_bInputFileDeleted;
            } else {
                if (!m_bSilentMode) {
                    mne::Log::warning("You have requested to save the output file with the same name as the input file.");
                    mne::Log::warning("This cannot be done without deleting or modifying the input file.");
                }
            }
        }
    }

    return false;
}

//=============================================================================================================

void SettingsControllerCl::renameOutputFileAsInputFile()
{
    const std::filesystem::path auxFile = absolutePath(m_fiOutFile);
    const std::filesystem::path inFile = absolutePath(m_fiInFile);
    // Called once the input is deleted (checkRenameOutputFile), so the rename does not replace a file
    std::error_code error;
    std::filesystem::rename(auxFile, inFile, error);
    m_bOutFileRenamed = !error;
    if (m_bOutFileRenamed) {
        if (m_bVerboseMode) {
            mne::Log::info("Output file named: {} --> renamed as: {}", fileName(m_fiOutFile), fileName(m_fiInFile));
        }
        m_fiOutFile = inFile;
    } else {
        mne::Log::critical("Error while renaming the output file: {} as {}", mne::utf8_from_path(auxFile), fileName(m_fiInFile));
    }
}

//=============================================================================================================

void SettingsControllerCl::printHeaderIfVerbose()
{
    printIfVerbose(" ");
    printIfVerbose("=============================================================================================");
    printIfVerbose(" ");
    printIfVerbose(m_sAppName + "    Version: " + m_sAppVer);
    printIfVerbose("Build Date: " + m_sBuildDate);
    printIfVerbose("Build Hash: " + m_sBuildHash);
    printIfVerbose(" ");
    printIfVerbose(std::string("Fiff Lib Build Date: ") + mne::build_date_time());
    printIfVerbose(std::string("Fiff Lib Build Hash: ") + mne::build_hash());
    printIfVerbose(" ");
}

//=============================================================================================================

void SettingsControllerCl::printFooterIfVerbose()
{
    printIfVerbose("=============================================================================================");
    printIfVerbose(" ");
}

//=============================================================================================================

void SettingsControllerCl::printIfVerbose(const std::string& str) const
{
    if (m_bVerboseMode) {
        mne::Log::info("{}", str);
    }
}

//=============================================================================================================

std::string SettingsControllerCl::generateRandomFileName()
{
    std::string randomFileName("mne_anonymize_");
    const std::string_view charPool("abcdefghijklmnopqrstuvwxyz1234567890");
    const int randomLength(12);

    // Like the QRandomGenerator::bounded(randomLength) it replaces, only the first randomLength characters are drawn
    static std::mt19937 generator{std::random_device{}()};
    std::uniform_int_distribution<int> distribution(0, randomLength - 1);
    for (int i = 0; i < randomLength; ++i) {
        randomFileName.push_back(charPool[static_cast<std::size_t>(distribution(generator))]);
    }

    return randomFileName.append(".fif");
}

//=============================================================================================================

std::string SettingsControllerCl::generateDefaultOutputFileName()
{
    // QFileInfo's baseName() and completeSuffix(): the name up to and after its first dot
    const std::string name = fileName(m_fiInFile);
    const std::size_t dot = name.find('.');
    const std::string baseName = name.substr(0, dot);
    const std::string completeSuffix = dot == std::string::npos ? std::string() : name.substr(dot + 1);
    m_fiOutFile = absolutePath(m_fiInFile).parent_path() / mne::path_from_utf8(baseName + "_anonymized." + completeSuffix);
    return mne::utf8_from_path(m_fiOutFile);
}

//=============================================================================================================

std::filesystem::path SettingsControllerCl::getFiInFile() const
{
    return m_fiInFile;
}

//=============================================================================================================

std::filesystem::path SettingsControllerCl::getFiOutFile() const
{
    return m_fiOutFile;
}
