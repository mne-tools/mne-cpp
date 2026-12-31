//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     2001
 * @brief    Convert LISP-format covariance matrix to FIFF format.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <istream>
#include <optional>
#include <ostream>
#include <print>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================

#define PROGRAM_VERSION MNE_CPP_VERSION

//=============================================================================================================
// LISP S-expression parser
//=============================================================================================================

struct LspToken
{
    enum Type
    {
        LeftParen,
        RightParen,
        Number,
        Symbol,
        EndOfFile
    };
    Type type;
    double numVal;
    std::string strVal;
};

//=============================================================================================================

class LspParser
{
public:
    explicit LspParser(std::istream& stream)
    : m_stream(stream)
    , m_pos(0)
    {
    }

    LspToken next()
    {
        skipWhitespace();
        if (m_pos >= m_buffer.size() && !readMore()) {
            return {LspToken::EndOfFile, 0.0, {}};
        }

        char c = m_buffer[m_pos];
        if (c == '(') {
            m_pos++;
            return {LspToken::LeftParen, 0.0, {"("}};
        }
        if (c == ')') {
            m_pos++;
            return {LspToken::RightParen, 0.0, {")"}};
        }

        // Read a token (number or symbol)
        std::string tok;
        while (m_pos < m_buffer.size()) {
            char ch = m_buffer[m_pos];
            if (isSpace(ch) || ch == '(' || ch == ')')
                break;
            tok += ch;
            m_pos++;
        }

        const std::optional<double> val = mne::to_double(tok);
        if (val)
            return {LspToken::Number, *val, tok};
        return {LspToken::Symbol, 0.0, tok};
    }

private:
    static bool isSpace(char c)
    {
        return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
    }

    bool atEnd()
    {
        return m_stream.peek() == std::istream::traits_type::eof();
    }

    void skipWhitespace()
    {
        while (true) {
            while (m_pos < m_buffer.size() && isSpace(m_buffer[m_pos]))
                m_pos++;
            if (m_pos < m_buffer.size())
                return;
            if (!readMore())
                return;
        }
    }

    bool readMore()
    {
        if (atEnd())
            return false;
        std::getline(m_stream, m_buffer);
        // Strip comment lines (starting with ;); '#' starts the LISP array prefix of the matrix, e.g. #2A((...))
        if (m_buffer.starts_with(';')) {
            m_buffer.clear();
        }
        m_pos = 0;
        return !m_buffer.empty() || !atEnd();
    }

    std::istream& m_stream;
    std::string m_buffer;
    std::size_t m_pos;
};

//=============================================================================================================

static bool parseLspMatrix(std::istream& stream, MatrixXd& mat)
{
    LspParser parser(stream);
    std::vector<std::vector<double>> rows;

    // Skip tokens until we find the opening parenthesis of the matrix
    LspToken tok;
    bool foundStart = false;
    while (true) {
        tok = parser.next();
        if (tok.type == LspToken::EndOfFile)
            break;
        if (tok.type == LspToken::LeftParen) {
            foundStart = true;
            break;
        }
    }
    if (!foundStart)
        return false;

    // Parse rows: each row is ( num num num ... )
    while (true) {
        tok = parser.next();
        if (tok.type == LspToken::EndOfFile)
            return false;
        if (tok.type == LspToken::RightParen)
            break;

        if (tok.type != LspToken::LeftParen)
            return false;
        {
            std::vector<double> row;
            while (true) {
                tok = parser.next();
                if (tok.type == LspToken::RightParen)
                    break;
                if (tok.type != LspToken::Number || !std::isfinite(tok.numVal))
                    return false;
                row.push_back(tok.numVal);
            }
            rows.push_back(row);
        }
    }

    if (rows.empty())
        return false;

    const int n = static_cast<int>(rows.size());
    mat.resize(n, n);
    for (int i = 0; i < n; ++i) {
        if (std::ssize(rows[i]) != n) {
            Log::critical("Row {} has {} values, expected {} (matrix must be square).", i, static_cast<long long>(rows[i].size()), n);
            return false;
        }
        for (int j = 0; j < n; ++j) {
            mat(i, j) = rows[i][j];
        }
    }

    return true;
}

//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser(
        "Convert a LISP-format covariance matrix to FIFF format.\n\n"
        "The LISP format stores symmetric matrices as nested S-expressions\n"
        "produced by external graph tools. The tool reads the matrix, matches\n"
        "it against the channel information from a FIFF measurement file,\n"
        "and writes a standard FIFF covariance file.\n\n"
        "Port of the MNE-C mne_convert_lspcov utility.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_option({{"lspcov"}, "Input LISP-format covariance file.", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"meas"}, "Measurement FIFF file (for channel names).", "file", {}, CommandLineValueInfo::input_file(true)});
    parser.add_option({{"out"}, "Output FIFF covariance file.", "file", {}, CommandLineValueInfo::output_file()});
    parser.add_option({{"outasc"}, "Output text (ASCII) covariance file.", "file", {}, CommandLineValueInfo::output_file()});
    parser.add_json_option(JSONObject{{"type", "object"},
                                      {"properties",
                                       JSONObject{{"files", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"minItems", 1}}},
                                                  {"channels", JSONObject{{"type", "integer"}}},
                                                  {"channel_names", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"minItems", 1}}}}},
                                      {"required", JSONArray{"files", "channels", "channel_names"}}});
    parser.set_effects({"write_file"});

    parser.process(argc, argv, "mne_convert_lspcov", PROGRAM_VERSION);

    const std::string lspcovFile = parser.value("lspcov");
    const std::string measFile = parser.value("meas");
    const std::string outFile = parser.value("out");
    const std::string outascFile = parser.value("outasc");

    if (lspcovFile.empty()) {
        return parser.fail("usage", "--lspcov is required.");
    }
    if (measFile.empty()) {
        return parser.fail("usage", "--meas is required.");
    }
    if (outFile.empty() && outascFile.empty()) {
        return parser.fail("usage", "At least one of --out or --outasc is required.");
    }

    //=========================================================================
    // Read measurement info for channel names
    //=========================================================================
    auto raw = read_raw_fif(mne::path_from_utf8(measFile));
    if (!raw || raw->info.empty()) {
        return parser.fail("format", std::format("Cannot read measurement info from: {}", measFile));
    }
    const Info& info = raw->info;

    int nChan = info.nchan;
    Log::info("Measurement file: {} channels", nChan);

    //=========================================================================
    // Parse LISP covariance matrix
    //=========================================================================
    std::ifstream lspStream(mne::path_from_utf8(lspcovFile));
    if (!lspStream) {
        return parser.fail("io", std::format("Cannot open LISP covariance file: {}", lspcovFile));
    }

    MatrixXd covMat;
    if (!parseLspMatrix(lspStream, covMat)) {
        return parser.fail("format", std::format("Failed to parse LISP covariance matrix from: {}", lspcovFile));
    }
    lspStream.close();

    Log::info("Parsed {}x{} matrix from LISP file", static_cast<int>(covMat.rows()), static_cast<int>(covMat.cols()));

    if (!covMat.allFinite()) {
        return parser.fail("format", "Non-finite entries in the covariance matrix.");
    }
    if (covMat.rows() != nChan) {
        return parser.fail("format", std::format("Matrix dimension ({}) does not match channel count ({}).", static_cast<int>(covMat.rows()), nChan));
    }

    const auto same_file = [](const std::string& a, const std::string& b) {
        std::error_code error;
        return !a.empty() && !b.empty() && std::filesystem::equivalent(path_from_utf8(a), path_from_utf8(b), error);
    };
    if (same_file(outFile, measFile) || same_file(outFile, lspcovFile) || same_file(outascFile, measFile) || same_file(outascFile, lspcovFile)) {
        return parser.fail("usage", "Choose output paths distinct from the measurement and LISP files.");
    }
    if (!outFile.empty() && !outascFile.empty() &&
        (same_file(outFile, outascFile) || path_from_utf8(outFile).lexically_normal() == path_from_utf8(outascFile).lexically_normal())) {
        return parser.fail("usage", "Choose distinct paths for the text and FIFF covariance files.");
    }

    // Symmetrize
    covMat = (0.5 * covMat + 0.5 * covMat.transpose()).eval();
    JSONArray paths, names;
    for (const auto& channel : info.chs)
        names.append(channel.ch_name);

    //=========================================================================
    // Write ASCII output
    //=========================================================================
    if (!outascFile.empty()) {
        std::ofstream out(mne::path_from_utf8(outascFile));
        if (!out) {
            return parser.fail("io", std::format("Cannot open output file: {}", outascFile));
        }
        std::print(out, "# Covariance matrix converted from LISP format\n");
        std::print(out, "# Channels: {}\n", nChan);
        for (int i = 0; i < nChan; ++i) {
            for (int j = 0; j < nChan; ++j) {
                std::print(out, "{}", mne::format_number(covMat(i, j), 'e', 8));
                if (j < nChan - 1)
                    std::print(out, "\t");
            }
            std::print(out, "\n");
        }
        out.close();
        if (!out)
            return parser.fail("io", std::format("Cannot write output file: {}", outascFile));
        paths.append(outascFile);
        Log::info("Written ASCII covariance to: {}", outascFile);
    }

    //=========================================================================
    // Write FIFF covariance
    //=========================================================================
    if (!outFile.empty()) {
        // Build channel name list
        StringList chNames;
        for (int i = 0; i < nChan; ++i) {
            chNames.push_back(info.chs[i].ch_name);
        }

        Covariance cov;
        cov.kind = FIFFV_MNE_NOISE_COV;
        cov.diag = false;
        cov.dim = nChan;
        cov.names = chNames;
        cov.data = covMat;
        cov.nfree = 1;

        if (!write_cov(mne::path_from_utf8(outFile), cov)) {
            return parser.fail("io", std::format("Cannot write output file: {}", outFile));
        }

        paths.append(outFile);
        Log::info("Written FIFF covariance to: {}", outFile);
    }

    parser.print_result(JSONObject{{"files", paths},
                                   {"channels", nChan},
                                   {"channel_names", names}});
    return 0;
}
