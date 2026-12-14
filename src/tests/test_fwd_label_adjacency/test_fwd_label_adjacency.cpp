//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fwd_label_adjacency.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    label_adjacency() and volume_label_adjacency() against MNE-Python.
 *
 * The expected adjacencies were generated with MNE-Python 1.13.2 (data/make_label_adjacency_oracle.py,
 * label_adjacency_oracle.json): mne.label_adjacency of the aparc and aparc.a2009s labels of the MNE sample subject on
 * sample-oct-6-src.fif, and mne.volume_label_adjacency of volume-7mm-src.fif with aparc+aseg.mgz (aseg="auto"),
 * aseg.mgz and six named labels. Compared are the labels of the rows and every adjacent pair; where (D45): the sources
 * each volume label holds (those whose nearest atlas voxel has the label) and that the superior temporal cortex touches
 * the transverse temporal one and not the occipital lobe.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/base/json.h>
#include <mne/fs/freesurfer_annotation.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/fs/label.h>
#include <mne/fwd/source_space/label_adjacency.h>
#include <mne/fwd/source_space/source_spaces.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

std::filesystem::path subjects()
{
    return resource_path("data") / "MNE-sample-data" / "subjects";
}

JSONDocument read_oracle()
{
    std::ifstream in(LABEL_ADJACENCY_ORACLE_FILE);
    return JSONDocument::from_json(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

std::vector<std::string> names_of(const JSONValue& value)
{
    std::vector<std::string> out;
    for (const JSONValue& name : value.to_array()) {
        out.push_back(name.to_std_string());
    }
    return out;
}

std::set<std::pair<int, int>> pairs_of(const Eigen::SparseMatrix<int>& adjacency)
{
    std::set<std::pair<int, int>> out;
    for (int k = 0; k < adjacency.outerSize(); ++k) {
        for (Eigen::SparseMatrix<int>::InnerIterator it(adjacency, k); it; ++it) {
            if (it.value() != 0) {
                out.emplace(std::min(it.row(), it.col()), std::max(it.row(), it.col()));
            }
        }
    }
    return out;
}

std::set<std::pair<int, int>> pairs_of(const JSONValue& value)
{
    std::set<std::pair<int, int>> out;
    for (const JSONValue& pair : value.to_array()) {
        out.emplace(static_cast<int>(pair.to_array().at(0).to_integer()), static_cast<int>(pair.to_array().at(1).to_integer()));
    }
    return out;
}

bool symmetric(const Eigen::SparseMatrix<int>& adjacency)
{
    return Eigen::MatrixXi(adjacency) == Eigen::MatrixXi(adjacency).transpose();
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestFwdLabelAdjacency
 *
 * @brief Tests the adjacency of cortical and volume labels against MNE-Python.
 */
class TestFwdLabelAdjacency
{
public:
    void initTestCase();
    void testCorticalLabels();
    void testVolumeLabels();
    void testRefused();

private:
    std::vector<Label> labels_in_order(const std::string& parcellation, const std::vector<std::string>& order) const;

    JSONDocument m_oracle;
    SourceSpaces m_surface;
    SourceSpaces m_volume;
};

//=============================================================================================================

void TestFwdLabelAdjacency::initTestCase()
{
    m_oracle = read_oracle();
    m_surface = SourceSpaces(subjects() / "sample" / "bem" / "sample-oct-6-src.fif");
    m_volume = SourceSpaces(subjects() / "sample" / "bem" / "volume-7mm-src.fif");
    MNE_COMPARE(m_surface.size(), 2);
    MNE_COMPARE(m_volume.size(), 1);
}

//=============================================================================================================

std::vector<Label> TestFwdLabelAdjacency::labels_in_order(const std::string& parcellation, const std::vector<std::string>& order) const
{
    std::vector<Label> labels;
    std::vector<Eigen::RowVector4i> colors;
    for (int hemi = 0; hemi < 2; ++hemi) {
        FreeSurferAnnotation annotation;
        FreeSurferSurface white;
        const std::string file = std::string(hemi == 0 ? "lh." : "rh.") + parcellation + ".annot";
        if (!FreeSurferAnnotation::read(subjects() / "sample" / "label" / file, annotation) || !FreeSurferSurface::read("sample", hemi, "white", subjects(), white, false) || !annotation.toLabels(white, labels, colors)) {
            return {};
        }
    }
    std::vector<Label> ordered;
    for (const std::string& name : order) {
        const auto found = std::ranges::find(labels, name, &Label::name);
        if (found == labels.end()) {
            std::printf("no label %s in %s\n", name.c_str(), parcellation.c_str());
            return {};
        }
        ordered.push_back(*found);
    }
    return ordered;
}

//=============================================================================================================

void TestFwdLabelAdjacency::testCorticalLabels()
{
    int compared = 0;
    for (const JSONValue& entry : m_oracle["cases"].to_array()) {
        if (entry["kind"].to_std_string() != "surface") {
            continue;
        }
        const std::vector<std::string> order = names_of(entry["labels"]);
        const std::vector<Label> labels = labels_in_order(entry["parcellation"].to_std_string(), order);
        MNE_COMPARE(labels.size(), order.size());
        const Expected<Eigen::SparseMatrix<int>> adjacency = label_adjacency(labels, m_surface);
        MNE_VERIFY2(adjacency.has_value(), adjacency ? "" : adjacency.error().what());
        const std::set<std::pair<int, int>> found = pairs_of(*adjacency);
        const std::set<std::pair<int, int>> expected = pairs_of(entry["pairs"]);
        std::printf("%s: %zu labels, %zu adjacent pairs (MNE-Python %zu)\n", entry["parcellation"].to_std_string().c_str(), labels.size(), found.size(), expected.size());
        MNE_VERIFY(found == expected);
        MNE_VERIFY(symmetric(*adjacency));
        if (entry["parcellation"].to_std_string() == "aparc") {
            // Where: the superior temporal gyrus touches the transverse temporal gyrus, not the lateral occipital cortex
            const auto index = [&order](const char* name) {
                return static_cast<int>(std::distance(order.begin(), std::ranges::find(order, std::string(name))));
            };
            MNE_COMPARE(adjacency->coeff(index("superiortemporal-lh"), index("transversetemporal-lh")), 1);
            MNE_COMPARE(adjacency->coeff(index("superiortemporal-lh"), index("lateraloccipital-lh")), 0);
            MNE_COMPARE(adjacency->coeff(index("superiortemporal-lh"), index("superiortemporal-rh")), 0);
        }
        ++compared;
    }
    MNE_COMPARE(compared, 2);
}

//=============================================================================================================

void TestFwdLabelAdjacency::testVolumeLabels()
{
    int compared = 0;
    for (const JSONValue& entry : m_oracle["cases"].to_array()) {
        if (entry["kind"].to_std_string() != "volume") {
            continue;
        }
        const std::filesystem::path atlas = subjects() / "sample" / "mri" / entry["atlas"].to_std_string();
        const Expected<VolumeLabelAdjacency> result = volume_label_adjacency(m_volume, atlas, names_of(entry["requested"]));
        MNE_VERIFY2(result.has_value(), result ? "" : result.error().what());
        const std::vector<std::string> wantLabels = names_of(entry["labels"]);
        for (std::size_t l = 0; l < std::max(result->labels.size(), wantLabels.size()); ++l) {
            const std::string have = l < result->labels.size() ? result->labels[l] : std::string("-");
            const std::string want = l < wantLabels.size() ? wantLabels[l] : std::string("-");
            if (have != want) {
                std::printf("  label %zu: %s, MNE-Python %s\n", l, have.c_str(), want.c_str());
            }
        }
        MNE_COMPARE(result->labels, wantLabels);
        const JSONArray& sources = entry["sources"].to_array();
        int sourcesDiffer = 0;
        for (std::size_t l = 0; l < sources.size() && l < result->vertices.size(); ++l) {
            sourcesDiffer += static_cast<std::int64_t>(result->vertices[l].size()) == sources.at(l).to_integer() ? 0 : 1;
        }
        const std::set<std::pair<int, int>> found = pairs_of(result->adjacency);
        const std::set<std::pair<int, int>> expected = pairs_of(entry["pairs"]);
        std::printf("%s (%zu named): %zu labels, %d with another number of sources, %zu adjacent pairs (MNE-Python %zu)\n",
                    entry["atlas"].to_std_string().c_str(),
                    entry["requested"].to_array().size(),
                    result->labels.size(),
                    sourcesDiffer,
                    found.size(),
                    expected.size());
        MNE_COMPARE(sourcesDiffer, 0);
        MNE_VERIFY(found == expected);
        MNE_VERIFY(symmetric(result->adjacency));
        ++compared;
    }
    MNE_COMPARE(compared, 3);
}

//=============================================================================================================

void TestFwdLabelAdjacency::testRefused()
{
    // A volume source space for cortical labels, a surface source space for an atlas, an unknown label, an atlas of
    // another MRI (the one-voxel-per-mm grid of T1.mgz matches; a missing file does not)
    MNE_COMPARE(label_adjacency({}, m_volume).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(volume_label_adjacency(m_surface, subjects() / "sample" / "mri" / "aseg.mgz").error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(volume_label_adjacency(m_volume, subjects() / "sample" / "mri" / "aseg.mgz", {"Left-Nowhere"}).error().code, ErrorCode::InvalidArgument);
    MNE_COMPARE(volume_label_adjacency(m_volume, subjects() / "sample" / "mri" / "missing.mgz").error().code, ErrorCode::Io);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestFwdLabelAdjacency, MNE_TEST(testCorticalLabels), MNE_TEST(testVolumeLabels), MNE_TEST(testRefused))
