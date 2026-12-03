//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     electrode_tables.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The electrode tables of MNE Inspect in standard C++: contacts from CSV, values per contact name.
 */

#ifndef ELECTRODESPLUGIN_ELECTRODE_TABLES_H
#define ELECTRODESPLUGIN_ELECTRODE_TABLES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/channels/ieeg/ieeg_implantation.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <expected>
#include <filesystem>
#include <map>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE ELECTRODESPLUGIN
//=============================================================================================================

namespace ELECTRODESPLUGIN
{

//=============================================================================================================
/**
 * Reads contacts from rows "name, x, y, z[, lead[, type]]" with positions in metres; empty and '#' lines and rows
 * whose x, y or z is not a number (a header) are skipped. A row without lead goes to a lead named after the file
 * (up to its first dot), a contact without name gets "<lead>_<n>". The type ("depth", "strip", "grid") of a lead
 * is its first non-depth declaration.
 *
 * @param[in] path   The CSV file.
 *
 * @return The implantation, or why there is none.
 *
 * @since 3.0.0
 */
std::expected<mne::IEEGImplantation, std::string> readElectrodeCsv(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Reads rows "name, value" or "name<TAB>value"; empty and '#' lines are skipped, as is a first row that is not
 * "name, value" (a header).
 *
 * @param[in] path   The file.
 *
 * @return The value of every name, or why the file could not be read.
 *
 * @since 3.0.0
 */
std::expected<std::map<std::string, float>, std::string> readContactValues(const std::filesystem::path& path);

} // namespace ELECTRODESPLUGIN

#endif // ELECTRODESPLUGIN_ELECTRODE_TABLES_H
