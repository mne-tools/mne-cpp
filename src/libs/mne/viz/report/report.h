//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     report.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    HTML report builder, mne-cpp's counterpart of @c mne.Report for summarising analysis pipelines.
 *
 * @ref mne::viz::Report collects titled sections (free text, tables, key-value pairs, preformatted code and figures)
 * and emits a single self-contained HTML document that opens directly in a browser or can be attached to an email.
 * Figures are embedded as base64 data, so the page needs no files next to it; CSS is inline and there is no
 * JavaScript, so it stays readable in restricted environments where MEG/EEG processing reports are typically
 * reviewed. A table of contents links the sections. All text is HTML-escaped; strings are UTF-8.
 */

#ifndef VIZ_REPORT_H
#define VIZ_REPORT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>

#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * Encoding of an embedded figure.
 */
enum class ReportImageFormat
{
    Png,  /**< image/png, e.g. a rendered plot or screenshot. */
    Jpeg, /**< image/jpeg, e.g. a photograph of the electrode cap. */
    Svg   /**< image/svg+xml; embedded as an image, so scripts in it never run. */
};

//=============================================================================================================
/**
 * @brief Simple HTML report builder for MEG/EEG analysis results.
 *
 * @snippet ex_report/main.cpp report_usage
 */
class VIZSHARED_EXPORT Report
{
public:
    //=========================================================================================================
    /**
     * Constructs an empty report.
     *
     * @param[in] title  Report title, used for the HTML page title and the main heading.
     */
    explicit Report(std::string title = "MNE-CPP Report");

    //=========================================================================================================
    /**
     * Adds a paragraph of plain text.
     *
     * @param[in] title  Section heading.
     * @param[in] text   Text; it is HTML-escaped.
     */
    void add_text(std::string_view title, std::string_view text);

    //=========================================================================================================
    /**
     * Adds a table.
     *
     * @param[in] title    Section heading.
     * @param[in] headers  Column headers.
     * @param[in] rows     Cells, one list per row.
     */
    void add_table(std::string_view title, const mne::StringList& headers, const std::vector<mne::StringList>& rows);

    //=========================================================================================================
    /**
     * Links the first cell of each row to a companion HTML report in the same folder.
     *
     * @param[in] title     Section heading.
     * @param[in] headers   Column headings.
     * @param[in] rows      Plain text cells, starting with a descriptive link label.
     * @param[in] files     One filename per row: ASCII letters, digits, hyphens or underscores followed by .html.
     * @return False without adding a section for missing labels, invalid names or a mismatched file count.
     * @since 3.0.0
     */
    [[nodiscard]] bool add_linked_table(std::string_view title, const mne::StringList& headers, const std::vector<mne::StringList>& rows, const mne::StringList& files);

    //=========================================================================================================
    /**
     * Adds a list of key-value pairs.
     *
     * @param[in] title  Section heading.
     * @param[in] pairs  (key, value) pairs, in display order.
     */
    void add_key_value(std::string_view title, const std::vector<std::pair<std::string, std::string>>& pairs);

    //=========================================================================================================
    /**
     * Adds a preformatted code block.
     *
     * @param[in] title  Section heading.
     * @param[in] code   Code text; it is HTML-escaped.
     */
    void add_code(std::string_view title, std::string_view code);

    //=========================================================================================================
    /**
     * Adds a figure, embedded in the page.
     *
     * @param[in] title    Section heading, also the image's alternative text.
     * @param[in] data     Encoded image, e.g. the bytes of a PNG file or the text of an SVG document.
     * @param[in] format   Encoding of @p data.
     * @param[in] caption  Text shown below the figure; none if empty.
     */
    void add_image(std::string_view title, std::string_view data, ReportImageFormat format, std::string_view caption = {});

    //=========================================================================================================
    /**
     * Adds a figure from a .png, .jpg, .jpeg or .svg file (case-insensitive extension), embedded in the page.
     *
     * @param[in] title    Section heading, also the image's alternative text.
     * @param[in] path     Image file.
     * @param[in] caption  Text shown below the figure; none if empty.
     *
     * @return True on success, false if the file cannot be read or its format is not supported.
     */
    bool add_image_file(std::string_view title, const std::filesystem::path& path, std::string_view caption = {});

    //=========================================================================================================
    /**
     * @return Number of sections added so far.
     */
    std::size_t section_count() const;

    //=========================================================================================================
    /**
     * @return Self-contained HTML document with the title, a table of contents (from two sections on), all
     *         sections in the order they were added, and a footer with the generation time (UTC).
     */
    std::string to_html() const;

    //=========================================================================================================
    /**
     * Writes @ref to_html to a file.
     *
     * @param[in] path  Output file; an existing file is overwritten.
     *
     * @return True on success, false if the file could not be written.
     */
    bool save(const std::filesystem::path& path) const;

    //=========================================================================================================
    /**
     * @return The title passed at construction.
     */
    const std::string& title() const;

private:
    void add_section(std::string_view title, std::string html);

    /** A titled block of ready-to-insert HTML. */
    struct Section
    {
        std::string title; /**< Heading, not yet escaped. */
        std::string html;  /**< Escaped HTML content. */
    };

    std::string m_title;             /**< Page title and main heading. */
    std::vector<Section> m_sections; /**< Sections in the order they were added. */
};

//=============================================================================================================
/**
 * Escapes the characters that are special in HTML text and attribute values: & < > " '.
 *
 * @param[in] text   UTF-8 text.
 *
 * @return The escaped text.
 */
VIZSHARED_EXPORT std::string html_escape(std::string_view text);

//=============================================================================================================
/**
 * Encodes bytes as base64 (RFC 4648, with padding), as used in data URIs.
 *
 * @param[in] data   Bytes to encode.
 *
 * @return The encoded text.
 */
VIZSHARED_EXPORT std::string base64_encode(std::string_view data);

} // namespace mne::viz

#endif // VIZ_REPORT_H
