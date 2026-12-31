//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_channels_ieeg.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Tests for channels/ieeg: lead grouping, BIDS iEEG reading, bipolar montages and surface mapping.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/channels/channel_derivation.h>
#include <mne/channels/ieeg/bids_implantation.h>
#include <mne/channels/ieeg/ieeg_implantation.h>
#include <mne/channels/ieeg/ieeg_surface_map.h>
#include <mne/dsp/eeg_reference.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <vector>
#include <cmath>
#include <limits>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

IEEGContact contact(const std::string& name, float xMm, float yMm, float zMm, const std::string& lead = std::string())
{
    IEEGContact c;
    c.name = name;
    c.position = Eigen::Vector3f(xMm, yMm, zMm) * 0.001f;
    c.lead = lead;
    return c;
}

void writeFile(const std::filesystem::path& path, const std::string& content)
{
    std::ofstream file(path);
    MNE_VERIFY(file.is_open());
    file << content;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestChannelsIeeg
 */
class TestChannelsIeeg
{
public:
    void groupsContactsIntoLeads();
    void readsBidsElectrodes();
    void bipolarPairsFollowLeads();
    void surfaceMapMatchesStcNearSensors();
    void readsBidsUnitsAndDeclarations();
    void handlesDegenerateInput();
};

//=============================================================================================================

void TestChannelsIeeg::readsBidsUnitsAndDeclarations()
{
    const mne::TemporaryDirectory dir{"test_channels_ieeg"};
    MNE_VERIFY(dir.is_valid());
    const std::string tsv = mne::utf8_from_path(dir.file_path(("sub-01_ses-02_electrodes.tsv")));
    // seeg type on a grouped lead, grid by type without a shape, depth declared on a contact without group
    writeFile(tsv,
              "name\tx\ty\tz\tsize\ttype\tgroup\tdimension\n"
              "B1\t0\t0\t0\tn/a\tseeg\tB\tn/a\n"
              "B2\t0\t0\t1\tn/a\tn/a\tB\tn/a\n"
              "H1\t5\t0\t0\tn/a\tGRID\tH\t3x1\n"
              "H2\t6\t0\t0\tn/a\tn/a\tH\tn/a\n"
              "D1\t-5\t0\t0\tn/a\tdepth\tn/a\tn/a\n"
              "D2\t-5\t0\t2\tn/a\tn/a\tn/a\tn/a\n");
    // The sidecar sharing the longer prefix (ses-02) wins over another session's
    writeFile(dir.file_path(("sub-01_ses-01_coordsystem.json")),
              R"({"iEEGCoordinateSystem": "Other", "iEEGCoordinateUnits": "mm"})");
    writeFile(dir.file_path(("sub-01_ses-02_coordsystem.json")),
              R"({"iEEGCoordinateSystem": "Other", "iEEGCoordinateUnits": "cm"})");
    std::string error;
    IEEGImplantation implantation = read_implantation_bids(tsv, &error);
    MNE_VERIFY2(error.empty(), error.c_str());
    MNE_VERIFY(!implantation.isScannerRas());
    MNE_VERIFY(implantation.contacts()[1].position.isApprox(Eigen::Vector3f(0.0f, 0.0f, 0.01f))); // cm -> m
    const std::vector<IEEGLead>& leads = implantation.leads();
    MNE_COMPARE(leads.size(), 3);
    MNE_COMPARE(leads[0].type, IEEGLeadType::Depth); // seeg, although 10 mm apart
    MNE_COMPARE(leads[1].type, IEEGLeadType::Grid);  // declared by type; 3x1 does not fit two contacts
    MNE_COMPARE(leads[1].rows, 0);
    MNE_COMPARE(leads[2].name, std::string("D"));
    MNE_COMPARE(leads[2].type, IEEGLeadType::Depth);

    writeFile(dir.file_path(("sub-01_ses-02_coordsystem.json")),
              R"({"iEEGCoordinateSystem": "ScanRAS", "iEEGCoordinateUnits": "m"})");
    implantation = read_implantation_bids(tsv);
    MNE_VERIFY(implantation.isScannerRas());
    MNE_VERIFY(implantation.contacts()[1].position.isApprox(Eigen::Vector3f(0.0f, 0.0f, 1.0f)));

    // Only contacts without coordinates: nothing to place
    writeFile(tsv, "name\tx\ty\tz\nA1\tn/a\tn/a\tn/a\nA2\t1\tn/a\t0\n");
    MNE_VERIFY(read_implantation_bids(tsv, &error).empty());
    MNE_VERIFY2(error.find("no contacts") != std::string::npos, error.c_str());
}

//=============================================================================================================

void TestChannelsIeeg::handlesDegenerateInput()
{
    IEEGImplantation implantation({contact("A1", 0, 0, 0), contact("A2", 0, 0, 3), contact("A3", 0, 0, 6), contact("A4", 0, 0, 9)});
    MNE_VERIFY(!implantation.setLeadType("nope", IEEGLeadType::Grid));
    MNE_VERIFY(implantation.setLeadType("A", IEEGLeadType::Grid, 2, 2));
    MNE_COMPARE(implantation.leads()[0].rows, 2);
    // A shape that does not fit the contacts is dropped, so the lead is paired as a single row
    MNE_VERIFY(implantation.setLeadType("A", IEEGLeadType::Grid, 3, 2));
    MNE_COMPARE(implantation.leads()[0].cols, 0);
    // 4 x 1073741825 wraps to 4 in 32-bit int arithmetic; it must not pass as a 4-contact grid
    MNE_VERIFY(implantation.setLeadType("A", IEEGLeadType::Grid, 4, 1073741825));
    MNE_COMPARE(implantation.leads()[0].cols, 0);
    MNE_COMPARE(ChannelDerivation::buildBipolar(implantation).size(), 3);
    MNE_COMPARE(ChannelDerivation::buildBipolar(IEEGImplantation()).size(), 0);
    MNE_COMPARE(ChannelDerivation::apply(Eigen::MatrixXd::Zero(4, 2), {"A1", "A2", "A3", "A4"}, {}).first.rows(), Eigen::Index(0));

    Eigen::MatrixX3f vertices = Eigen::MatrixX3f::Zero(2, 3);
    vertices(1, 0) = 0.001f;
    const Eigen::MatrixX3f contacts = Eigen::MatrixX3f::Zero(1, 3);
    MNE_COMPARE(IEEGSurfaceMap::weights(contacts, Eigen::MatrixX3f(0, 3), 0.005, IEEGSurfaceMapMode::Sum, false).nonZeros(), Eigen::Index(0));
    MNE_COMPARE(IEEGSurfaceMap::weights(Eigen::MatrixX3f(0, 3), vertices, 0.005, IEEGSurfaceMapMode::Sum, false).nonZeros(), Eigen::Index(0));
    MNE_COMPARE(IEEGSurfaceMap::weights(contacts, vertices, 0.0, IEEGSurfaceMapMode::Sum, false).nonZeros(), Eigen::Index(0));
    // A vertex exactly at the reach gets weight 0 and is left out; normalising cannot divide by zero
    const Eigen::MatrixXd w = IEEGSurfaceMap::weights(contacts, vertices, 0.001, IEEGSurfaceMapMode::Weighted, false);
    MNE_COMPARE(w(0, 0), 1.0);
    MNE_COMPARE(w(1, 0), 0.0);
}

//=============================================================================================================

void TestChannelsIeeg::groupsContactsIntoLeads()
{
    // File order is not lead order; numbers order a lead, A' never merges with A
    const IEEGImplantation implantation({contact("LA10", 0, 0, 31.5),
                                         contact("LA1", 0, 0, 0),
                                         contact("A'1", -30, 0, 0),
                                         contact("LA2", 0, 0, 3.5),
                                         contact("A'2", -30, 0, 10),
                                         contact("A1", 30, 0, 0),
                                         contact("REF", 0, 50, 0)},
                                        "ACPC");
    MNE_COMPARE(implantation.coordinateSystem(), std::string("ACPC"));
    const std::vector<IEEGLead>& leads = implantation.leads();
    MNE_COMPARE(leads.size(), 4);
    MNE_COMPARE(leads[0].name, std::string("LA"));
    MNE_COMPARE(leads[0].contacts, std::vector<int>({1, 3, 0}));
    MNE_COMPARE(leads[0].type, IEEGLeadType::Depth); // 3.5 mm apart
    MNE_COMPARE(leads[1].name, std::string("A'"));
    MNE_COMPARE(leads[1].type, IEEGLeadType::Strip); // 10 mm apart
    MNE_COMPARE(leads[2].name, std::string("A"));
    MNE_COMPARE(leads[3].name, std::string("REF")); // no number: the name is the lead
    MNE_COMPARE(implantation.contacts()[0].lead, std::string("LA"));
    MNE_COMPARE(implantation.index_of("A1"), 5);
    MNE_COMPARE(implantation.index_of("nope"), -1);
    MNE_COMPARE(implantation.positions().row(0), Eigen::RowVector3f(0.0f, 0.0f, 0.0315f));

    // Separators between the lead name and the number are not part of the lead
    const IEEGImplantation separated({contact("LB_1", 0, 0, 0), contact("LB-2", 0, 0, 3), contact("LB 3", 0, 0, 6), contact("7", 9, 0, 0)});
    MNE_COMPARE(separated.leads().size(), std::size_t{2});
    MNE_COMPARE(separated.leads()[0].name, std::string("LB"));
    MNE_COMPARE(separated.leads()[0].contacts, std::vector<int>({0, 1, 2}));
    MNE_COMPARE(separated.leads()[1].name, std::string("7"));
}

//=============================================================================================================

void TestChannelsIeeg::readsBidsElectrodes()
{
    const mne::TemporaryDirectory dir{"test_channels_ieeg"};
    MNE_VERIFY(dir.is_valid());
    const std::string tsv = mne::utf8_from_path(dir.file_path(("sub-01_ses-01_electrodes.tsv")));
    // A grid declared by group and dimension, a strip declared by type, a depth lead named only
    writeFile(tsv,
              "name\tx\ty\tz\tsize\ttype\tgroup\tdimension\n"
              "G1\t0\t0\t0\tn/a\tn/a\tGridA\t[2x2]\n"
              "G2\t10\t0\t0\tn/a\tn/a\tGridA\t[2x2]\n"
              "G3\t0\t10\t0\tn/a\tn/a\tGridA\t[2x2]\n"
              "G4\t10\t10\t0\tn/a\tn/a\tGridA\t[2x2]\n"
              "S1\t50\t0\t0\tn/a\tstrip\tn/a\tn/a\n"
              "S2\t53\t0\t0\tn/a\tstrip\tn/a\tn/a\n"
              "LA1\t-30\t0\t0\tn/a\tn/a\tn/a\tn/a\n"
              "LA2\t-30\t0\t3.5\tn/a\tn/a\tn/a\tn/a\n"
              "NOPOS\tn/a\tn/a\tn/a\tn/a\tn/a\tn/a\tn/a\n");

    // Units are unknown without a coordsystem sidecar, so the file is refused
    std::string error;
    MNE_VERIFY(read_implantation_bids(tsv, &error).empty());
    MNE_VERIFY2(error.find("_coordsystem.json") != std::string::npos, error.c_str());

    writeFile(dir.file_path(("sub-01_ses-01_coordsystem.json")),
              R"({"iEEGCoordinateSystem": "ACPC", "iEEGCoordinateUnits": "furlong"})");
    MNE_VERIFY(read_implantation_bids(tsv, &error).empty());
    MNE_VERIFY2(error.find("furlong") != std::string::npos, error.c_str());

    writeFile(dir.file_path(("sub-01_ses-01_coordsystem.json")),
              R"({"iEEGCoordinateSystem": "ACPC", "iEEGCoordinateUnits": "mm"})");
    const IEEGImplantation implantation = read_implantation_bids(tsv, &error);
    MNE_COMPARE(implantation.contacts().size(), 8);
    MNE_COMPARE(implantation.coordinateSystem(), std::string("ACPC"));
    MNE_VERIFY(implantation.contacts()[1].position.isApprox(Eigen::Vector3f(0.01f, 0.0f, 0.0f))); // mm -> m

    // ACPC is scanner RAS of the T1 (as MNE-BIDS reads it): moving it into surface RAS keeps the leads
    MNE_VERIFY(implantation.isScannerRas());
    Eigen::Matrix4f scannerToSurface = Eigen::Matrix4f::Identity();
    scannerToSurface.block<3, 1>(0, 3) = Eigen::Vector3f(-0.005f, 0.02f, 0.0f);
    const IEEGImplantation surfaceRas = implantation.transformed(scannerToSurface, "surface RAS");
    MNE_VERIFY(!surfaceRas.isScannerRas());
    MNE_VERIFY(surfaceRas.contacts()[1].position.isApprox(Eigen::Vector3f(0.005f, 0.02f, 0.0f)));
    MNE_COMPARE(surfaceRas.leads().size(), implantation.leads().size());
    const std::vector<IEEGLead>& leads = implantation.leads();
    MNE_COMPARE(leads.size(), 3);
    MNE_COMPARE(leads[0].name, std::string("GridA"));
    MNE_COMPARE(leads[0].type, IEEGLeadType::Grid);
    MNE_COMPARE(leads[0].rows, 2);
    MNE_COMPARE(leads[0].cols, 2);
    MNE_COMPARE(leads[1].type, IEEGLeadType::Strip); // declared, although 3 mm apart
    MNE_COMPARE(leads[2].name, std::string("LA"));
    MNE_COMPARE(leads[2].type, IEEGLeadType::Depth);

    // A grid of known shape is paired along its rows, then down its columns
    std::vector<std::string> names;
    for (const DerivationRule& rule : ChannelDerivation::buildBipolar(implantation))
        names.push_back(rule.outputName);
    MNE_COMPARE(names, std::vector<std::string>({"G1-G2", "G3-G4", "G1-G3", "G2-G4", "S1-S2", "LA1-LA2"}));
}

//=============================================================================================================

void TestChannelsIeeg::bipolarPairsFollowLeads()
{
    // A depth lead whose last contact is too far for a neighbour, and six grid contacts of unknown shape
    std::vector<IEEGContact> contacts = {contact("LA1", 0, 0, 0), contact("LA2", 0, 0, 3.5), contact("LA3", 0, 0, 7),
                                         contact("LA4", 0, 0, 40)};
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 3; ++c)
            contacts.push_back(contact(std::format("G{}", r * 3 + c + 1), 50.0f + 10.0f * float(c), 10.0f * float(r), 0, std::string("G")));
    }
    IEEGImplantation implantation(contacts);
    MNE_COMPARE(implantation.leads()[1].type, IEEGLeadType::Strip); // no declared shape: one row

    // Without a known shape the grid is paired as one row: G3-G4 spans 22 mm and is dropped
    const std::vector<DerivationRule> pairs = ChannelDerivation::buildBipolar(implantation);
    StringList names;
    for (const DerivationRule& rule : pairs)
        names.push_back(rule.outputName);
    MNE_COMPARE(names, StringList({"LA1-LA2", "LA2-LA3", "G1-G2", "G2-G3", "G4-G5", "G5-G6"}));
    MNE_COMPARE(pairs[0].inputWeights, (std::map<std::string, double>{{"LA1", 1.0}, {"LA2", -1.0}}));
    StringList contactNames;
    for (const IEEGContact& c : contacts)
        contactNames.push_back(c.name);

    // The montage subtracts the cathode from the anode
    Eigen::MatrixXd data = Eigen::MatrixXd::Zero(contacts.size(), 2);
    data(0, 0) = 5.0;
    data(1, 0) = 2.0;
    data(1, 1) = 1.0;
    const Eigen::MatrixXd bipolar = ChannelDerivation::apply(data, contactNames, pairs).first;
    MNE_COMPARE(bipolar.rows(), Eigen::Index(6));
    MNE_COMPARE(bipolar(0, 0), 3.0);
    MNE_COMPARE(bipolar(0, 1), -1.0);
    MNE_COMPARE(bipolar(1, 0), 2.0);

    // It equals the sensor-space derivation on the same pairs, which appends the bipolar rows last
    Info info;
    StringList anodes, cathodes;
    for (const IEEGContact& c : contacts) {
        ChannelInfo ch;
        ch.ch_name = c.name;
        ch.kind = FIFFV_SEEG_CH;
        info.chs.push_back(ch);
        info.ch_names.push_back(c.name);
    }
    info.nchan = int(contacts.size());
    for (const DerivationRule& rule : pairs) {
        for (const auto& [name, weight] : rule.inputWeights)
            (weight > 0.0 ? anodes : cathodes).push_back(name);
    }
    Eigen::MatrixXd derived = Eigen::MatrixXd::Random(contacts.size(), 5);
    const Eigen::MatrixXd expected = ChannelDerivation::apply(derived, contactNames, pairs).first;
    mne::set_bipolar_reference(derived, info, anodes, cathodes);
    MNE_COMPARE(derived.bottomRows(pairs.size()), expected);
    MNE_COMPARE(StringList(info.ch_names.begin() + info.nchan - int(pairs.size()), info.ch_names.end()), names);
}

//=============================================================================================================

void TestChannelsIeeg::surfaceMapMatchesStcNearSensors()
{
    // Vertices every 2 mm along x; contacts at 0.8 mm and 8 mm; the reach is 5 mm
    Eigen::MatrixX3f vertices = Eigen::MatrixX3f::Zero(6, 3);
    for (int v = 0; v < 6; ++v)
        vertices(v, 0) = 0.002f * float(v);
    Eigen::MatrixX3f contacts(3, 3);
    contacts << 0.0008f, 0.0f, 0.0f, 0.008f, 0.0f, 0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f;
    const double reach = 0.005;
    auto near = [](double a, double b) {
        return std::abs(a - b) < 1e-6;
    };

    // Sum, without projection: w = 1 - d / reach within reach, as MNE-Python
    Eigen::MatrixXd w = IEEGSurfaceMap::weights(contacts, vertices, reach, IEEGSurfaceMapMode::Sum, false);
    MNE_COMPARE(w.rows(), Eigen::Index(6));
    MNE_COMPARE(w.cols(), Eigen::Index(3));
    MNE_VERIFY(near(w(0, 0), 0.84) && near(w(1, 0), 0.76) && near(w(2, 0), 0.36) && near(w(3, 0), 0.0));
    MNE_VERIFY(near(w(2, 1), 0.2) && near(w(3, 1), 0.6) && near(w(4, 1), 1.0) && near(w(5, 1), 0.6));
    MNE_COMPARE(w.col(2).norm(), 0.0); // no position: empty column

    // Weighted: the weights of vertex 2 (0.36 and 0.2) are normalised to sum to 1
    w = IEEGSurfaceMap::weights(contacts, vertices, reach, IEEGSurfaceMapMode::Weighted, false);
    MNE_VERIFY(near(w(2, 0), 0.36 / 0.56) && near(w(2, 1), 0.2 / 0.56) && near(w(4, 1), 1.0));

    // Single and nearest keep the nearest contact only
    w = IEEGSurfaceMap::weights(contacts, vertices, reach, IEEGSurfaceMapMode::Single, false);
    MNE_VERIFY(near(w(2, 0), 0.36) && near(w(2, 1), 0.0));
    w = IEEGSurfaceMap::weights(contacts, vertices, reach, IEEGSurfaceMapMode::Nearest, false);
    MNE_VERIFY(near(w(2, 0), 1.0) && near(w(2, 1), 0.0) && near(w(5, 1), 1.0));

    // Projection snaps contact 0 to vertex 0
    w = IEEGSurfaceMap::weights(contacts, vertices, reach, IEEGSurfaceMapMode::Sum, true);
    MNE_VERIFY(near(w(0, 0), 1.0) && near(w(1, 0), 0.6) && near(w(2, 0), 0.2));
}

//=============================================================================================================

MNE_TEST_MAIN(TestChannelsIeeg, MNE_TEST(groupsContactsIntoLeads), MNE_TEST(readsBidsElectrodes), MNE_TEST(bipolarPairsFollowLeads), MNE_TEST(surfaceMapMatchesStcNearSensors), MNE_TEST(readsBidsUnitsAndDeclarations), MNE_TEST(handlesDegenerateInput))
