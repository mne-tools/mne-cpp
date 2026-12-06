//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_preset.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanPreset and ScanPresetTable: the kinds of sources MNE Scan offers, as data (D41).
 *
 * A preset is how an operator picks a source: a name, the modality, the URI template that mne_acq opens with the
 * values the operator fills in, the panels the window offers for it, and the setup and layout it starts with. The
 * presets are data, resources/mne_scan/presets.json, installed with the application; MNE Scan contains no
 * acquisition code (T4.1): a preset only builds a URI, and mne_acq's DeviceRegistry opens it.
 *
 * A template names its parameters in braces: "fiff://{file}?realtime={realtime}". Values are percent-encoded where
 * a URI needs it; a query parameter whose value is empty is left out, so optional parameters need no second template.
 */

#ifndef MNE_SCAN_PRESET_H
#define MNE_SCAN_PRESET_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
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
 * @brief One value an operator fills in for a preset: name, label, type, default and description.
 *
 * @since 3.0.0
 */
struct ScanPresetParameter
{
    std::string name{};                 /**< Placeholder in the URI template, e.g. "file". */
    std::string label{};                /**< Label in the user interface. */
    std::string type{"string"};         /**< "string", "file", "int", "double", "bool" or "choice". */
    std::string default_value{};        /**< Value when none is given; a "file" without one must be given. */
    std::string description{};          /**< One sentence. */
    std::vector<std::string> options{}; /**< Values of a "choice". */
};

//=============================================================================================================
/**
 * @brief A kind of source: id, name, modality, URI template with parameters, panels, default setup and layout.
 *
 * @since 3.0.0
 */
struct ScanPreset
{
    std::string id{};                              /**< Stable id, e.g. "fiff_replay". */
    std::string name{};                            /**< Name in the user interface, e.g. "FIFF replay". */
    std::string modality{};                        /**< "eeg", "meg", "meg+eeg", "eeg+meg", "fnirs", ... */
    std::string description{};                     /**< One or two sentences. */
    std::string scheme{};                          /**< mne_acq scheme the template opens, e.g. "fiff"; empty for a setup preset. */
    std::string uri{};                             /**< URI template, e.g. "fiff://{file}?realtime={realtime}"; empty for a setup preset. */
    std::vector<ScanPresetParameter> parameters{}; /**< The values of the template. */
    std::vector<std::string> panels{};             /**< Panels the window offers, e.g. "device_controls", "impedance". */
    std::string setup{};                           /**< Setup it starts with, e.g. "default". */
    std::string layout{};                          /**< Workspace layout it starts with, e.g. "eeg". */
    bool hardware = false;                         /**< Needs a device (or its simulate=1 mode). */

    /**
     * @return Whether the preset opens a device of mne_acq by its URI; a setup preset (no URI) instead loads its
     *         setup, whose own source reads the data, e.g. the folder watch of real-time fMRI.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool opens_device() const
    {
        return !uri.empty();
    }

    /** @return The preset as JSON, as presets.json stores it. */
    [[nodiscard]] JSONObject to_json() const;

    /** @param[in] json   A preset as presets.json stores it. @return The preset. */
    [[nodiscard]] static ScanPreset from_json(const JSONObject& json);

    //=========================================================================================================
    /**
     * Fills in the URI template.
     *
     * @param[in] values   Values by parameter name (strings, numbers or booleans); missing ones take their defaults.
     *
     * @return The URI, or InvalidParameter (a file is missing, a value is not one of a choice's
     *         options, a value is given for an unknown parameter, or the template names an unknown parameter).
     */
    [[nodiscard]] EngineExpected<std::string> expand(const JSONObject& values) const;
};

//=============================================================================================================
/**
 * The presets of MNE Scan, read from presets.json.
 *
 * @brief The table of source presets, read from data.
 *
 * @since 3.0.0
 */
class ScanPresetTable
{
public:
    /** An empty table. */
    ScanPresetTable() = default;

    //=========================================================================================================
    /**
     * @param[in] file   A presets file; empty for default_file().
     *
     * @return The table, or Source (the file cannot be read) or InvalidParameter (it is not a presets file, or two
     *         presets share an id).
     */
    [[nodiscard]] static EngineExpected<ScanPresetTable> read(const std::filesystem::path& file = {});

    //=========================================================================================================
    /**
     * @param[in] json   {"schema": "mne-cpp.scan-presets/1", "presets": [...]}.
     *
     * @return The table, or InvalidParameter.
     */
    [[nodiscard]] static EngineExpected<ScanPresetTable> from_json(const JSONObject& json);

    /** @return resources/mne_scan/presets.json next to the executable (resource_path()). */
    [[nodiscard]] static std::filesystem::path default_file();

    /** @return The presets in the order of the file. */
    [[nodiscard]] const std::vector<ScanPreset>& presets() const noexcept;

    /** @param[in] id   A preset id. @return The preset, or nullptr. */
    [[nodiscard]] const ScanPreset* find(std::string_view id) const noexcept;

    /** @return The table as JSON, as presets.json stores it. */
    [[nodiscard]] JSONObject to_json() const;

private:
    std::vector<ScanPreset> m_presets;
};

} // namespace mne

#endif // MNE_SCAN_PRESET_H
