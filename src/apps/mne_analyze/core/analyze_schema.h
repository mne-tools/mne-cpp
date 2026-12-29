//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_schema.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The parts of the analyze.* command schemas every step uses - objects, enumerations, numbers, files - the
 *           command error of a library error and the file a step writes.
 */

#ifndef MNE_ANALYZE_SCHEMA_H
#define MNE_ANALYZE_SCHEMA_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** Read one bounded JSON document, rejecting duplicate keys before building the object. @since 3.0.0 */
[[nodiscard]] std::expected<JSONDocument, CommandError> read_analyze_json(const std::filesystem::path& path, std::size_t maxBytes);

//=============================================================================================================
/**
 * @param[in] properties    The parameters by name.
 * @param[in] required      The parameters that must be given.
 *
 * @return The JSON Schema of an object with these properties and no others.
 *
 * @since 3.0.0
 */
JSONObject analyze_object_schema(JSONObject properties = {}, const std::vector<std::string>& required = {});

/** @param[in] description  What the result holds. @return The schema of a result object. @since 3.0.0 */
JSONObject analyze_result_schema(std::string_view description);

/**
 * @param[in] values        The allowed strings.
 * @param[in] description   What the parameter is.
 * @param[in] fallback      Its default; empty for none.
 *
 * @return The schema of a string out of @p values.
 *
 * @since 3.0.0
 */
JSONObject analyze_enum_schema(const std::vector<std::string>& values, const std::string& description, const std::string& fallback = {});

/**
 * @param[in] title         The label of the control.
 * @param[in] description   What the parameter is.
 * @param[in] fallback      Its default.
 * @param[in] minimum       The smallest value.
 * @param[in] maximum       The largest value.
 * @param[in] unit          Its unit, e.g. "mm"; empty for none.
 *
 * @return The schema of a number.
 *
 * @since 3.0.0
 */
JSONObject analyze_number_property(const std::string& title, const std::string& description, double fallback, double minimum, double maximum,
                                   const std::string& unit = {});

/**
 * @param[in] title         The label of the control.
 * @param[in] description   What the parameter is.
 * @param[in] fallback      Its default.
 *
 * @return The schema of a boolean.
 *
 * @since 3.0.0
 */
JSONObject analyze_bool_property(const std::string& title, const std::string& description, bool fallback);

/** @param[in] title  The label. @param[in] description  Which file. @return The schema of a file, empty by default. @since 3.0.0 */
JSONObject analyze_file_property(const std::string& title, const std::string& description);

/** @return The schema of "overwrite": whether a file that exists is replaced, false by default. @since 3.0.0 */
JSONObject analyze_overwrite_property();

//=============================================================================================================
/**
 * @param[in] error     A library error.
 * @param[in] hint      What to do about it.
 *
 * @return The command error: not_found, invalid_params, io_error, cancelled or failed by the error's code.
 *
 * @since 3.0.0
 */
CommandError analyze_error_of(const Error& error, std::string hint = {});

//=============================================================================================================
/**
 * @param[in] params    The parameters with "file" and "overwrite".
 * @param[in] fallback  The file when "file" is empty.
 *
 * @return The file a step writes, its folder made; refused (exists) if it exists and may not be replaced.
 *
 * @since 3.0.0
 */
std::expected<std::filesystem::path, CommandError> analyze_output_file(const JSONObject& params, const std::filesystem::path& fallback);

} // namespace mne

#endif // MNE_ANALYZE_SCHEMA_H
