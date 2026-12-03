//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     settingscontrollergui.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.3
 * @date     May, 2020
 * @brief    SettingsControllerGui class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "settingscontrollergui.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <fstream>
#include <system_error>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEANONYMIZE;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

// QFileInfo's baseName() and completeSuffix(): the file name up to and after its first dot
std::pair<std::string, std::string> splitAtFirstDot(const std::filesystem::path& path)
{
    const std::string name = mne::utf8_from_path(path.filename());
    const std::size_t dot = name.find('.');
    return {name.substr(0, dot), dot == std::string::npos ? std::string() : name.substr(dot + 1)};
}

bool isFifFile(const std::filesystem::path& path)
{
    return path.extension() == ".fif";
}

std::filesystem::path absolutePath(const std::filesystem::path& path)
{
    std::error_code error;
    return std::filesystem::absolute(path, error).lexically_normal();
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SettingsControllerGui::SettingsControllerGui(const std::vector<std::string>& arguments, View& view)
: m_view(view)
{
    initParser();
    m_bGuiMode = true;
    parseInputs(arguments);
    if (m_pAnonymizer->isFileInSet() && !m_pAnonymizer->isFileOutSet()) {
        // The default output file, as on the command line and when the input file is chosen in the window
        generateDefaultOutputFileName();
        m_pAnonymizer->setOutFile(absoluteFilePath(m_fiOutFile));
    }
    m_pAnonymizer->setCallbacks(m_view.inputInfoCallbacks());
}

//=============================================================================================================

void SettingsControllerGui::showInitialState()
{
    if (m_pAnonymizer->isFileInSet()) {
        m_view.showInFile(absoluteFilePath(m_fiInFile));
    }
    if (m_pAnonymizer->isFileOutSet()) {
        m_view.showOutFile(absoluteFilePath(m_fiOutFile));
    }

    Options options;
    options.bruteMode = m_pAnonymizer->getBruteMode();
    options.mneEnvironment = m_pAnonymizer->getMNEEnvironmentMode();
    options.measurementDate = m_pAnonymizer->getMeasurementDate();
    options.useMeasurementDateOffset = m_pAnonymizer->getUseMeasurementDayOffset();
    options.measurementDateOffset = m_pAnonymizer->getMeasurementDayOffset();
    options.useSubjectBirthdayOffset = m_pAnonymizer->getUseSubjectBirthdayOffset();
    options.subjectBirthday = m_pAnonymizer->getSubjectBirthday();
    options.subjectBirthdayOffset = m_pAnonymizer->getSubjectBirthdayOffset();
    if (m_bHisIdSpecified) {
        options.subjectHisId = m_pAnonymizer->getSubjectHisID();
    }
    m_view.showOptions(options);

    m_view.showStatus("Ready.", 2000);
}

//=============================================================================================================

FiffAnonymizer& SettingsControllerGui::anonymizer()
{
    return *m_pAnonymizer;
}

//=============================================================================================================

std::string SettingsControllerGui::absoluteFilePath(const std::filesystem::path& path)
{
    if (path.empty()) {
        return {};
    }
    const std::u8string generic = absolutePath(path).generic_u8string();
    return {generic.begin(), generic.end()};
}

//=============================================================================================================

void SettingsControllerGui::executeAnonymizer()
{
    if (!m_pAnonymizer->isFileInSet()) {
        m_view.showPopup("Please specify a valid input file first.");
        return;
    }
    if (!m_pAnonymizer->isFileOutSet()) {
        m_view.showPopup("Please specify a valid output file first.");
        return;
    }
    m_view.showStatus("Anonymizing the input file into the output file.", 2000);
    if (m_pAnonymizer->anonymizeFile() != 0) {
        m_view.showPopup("The input file could not be anonymized into the output file.");
        return;
    }
    m_view.showOutputFileReady();
}

//=============================================================================================================

void SettingsControllerGui::readData()
{
    if (!m_pAnonymizer->isFileInSet()) {
        m_view.showPopup("Cannot read data. Please select a valid input file first.");
        return;
    }
    m_view.showStatus("Reading input file information...", 0);
    std::error_code error;
    const std::filesystem::path fileOut = std::filesystem::temp_directory_path(error) / mne::path_from_utf8(generateRandomFileName());
    m_pAnonymizer->setOutFile(mne::utf8_from_path(fileOut));
    m_view.clearInputInfo();
    const bool verboseMode(m_pAnonymizer->getVerboseMode());
    m_pAnonymizer->setVerboseMode(false);
    m_pAnonymizer->anonymizeFile();
    std::filesystem::remove(fileOut, error);
    m_pAnonymizer->setOutFile(absoluteFilePath(m_fiOutFile));
    m_pAnonymizer->setVerboseMode(verboseMode);
    m_view.showStatus("Input file information read correctly.", 2000);
    m_view.showInputInfo();
}

//=============================================================================================================

void SettingsControllerGui::fileInChanged(const std::string& inFile)
{
    const std::filesystem::path path = mne::path_from_utf8(inFile);

    if (std::filesystem::is_directory(path)) {
        m_view.showStatus("Invalid input file. That's a directory", 0);
        m_view.showInFile(absoluteFilePath(m_fiInFile));
        return;
    }
    if (!isFifFile(path)) {
        m_view.showStatus("The input file extension must be \".fif\".", 0);
        m_view.showInFile(absoluteFilePath(m_fiInFile));
        return;
    }
    if (!std::ifstream(path).is_open()) {
        m_view.showStatus("You might not have reading permissions to this folder", 0);
        m_view.showInFile(absoluteFilePath(m_fiInFile));
        return;
    }

    m_fiInFile = absolutePath(path);
    m_pAnonymizer->setInFile(absoluteFilePath(m_fiInFile));

    generateDefaultOutputFileName();
    m_view.showOutFile(absoluteFilePath(m_fiOutFile));
    m_pAnonymizer->setOutFile(absoluteFilePath(m_fiOutFile));
}

//=============================================================================================================

void SettingsControllerGui::fileOutChanged(const std::string& outFile)
{
    const std::filesystem::path path = mne::path_from_utf8(outFile);
    if (std::filesystem::is_directory(path)) {
        const auto [baseName, completeSuffix] = splitAtFirstDot(m_fiInFile);
        m_fiOutFile = absolutePath(path) / mne::path_from_utf8(baseName + "_anonymized." + completeSuffix);
        m_view.showOutFile(absoluteFilePath(m_fiOutFile));
        m_pAnonymizer->setOutFile(absoluteFilePath(m_fiOutFile));
        return;
    }

    if (!isFifFile(path)) {
        m_view.showStatus("The output file extension must be \".fif\".", 0);
        m_view.showOutFile(absoluteFilePath(m_fiOutFile));
        return;
    }

    m_fiOutFile = absolutePath(path);
    m_pAnonymizer->setOutFile(absoluteFilePath(m_fiOutFile));
}

//=============================================================================================================

int SettingsControllerGui::run()
{
    return 0;
}
