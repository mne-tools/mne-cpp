//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_electrode_object.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for ElectrodeObject — sEEG / ECoG electrode geometry and data overlay.
 *           Tests the view of an IEEGImplantation: selection, value overlay, bounding box.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/viz/brain/electrodeobject.h>
#include <mne/channels/ieeg/ieeg_implantation.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <vector>
#include <string>
#include <cmath>
#include <map>
#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne;

namespace
{
IEEGContact makeContact(const std::string& name, const Eigen::Vector3f& position)
{
    IEEGContact contact;
    contact.name = name;
    contact.position = position;
    return contact;
}

// nLeads depth leads "S<l>_C<c>" with 3.5 mm spacing, 2 cm apart
IEEGImplantation createTestImplantation(int nLeads, int contactsPerLead)
{
    std::vector<IEEGContact> contacts;
    for (int l = 0; l < nLeads; ++l) {
        for (int c = 0; c < contactsPerLead; ++c)
            contacts.push_back(makeContact(std::format("S{}_C{}", l, c), Eigen::Vector3f(l * 0.02f, 0.0f, c * 0.0035f)));
    }
    return IEEGImplantation(contacts);
}
} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestElectrodeObject
 *
 * @brief Tests for ElectrodeObject sEEG/ECoG electrode rendering data.
 */
class TestElectrodeObject
{
public:
    void initTestCase();

    void testEmptyConstruction();
    void testSetImplantation();
    void testContactSelection();
    void testContactValues();
    void testBoundingBox();
    void testSingleContact();
    void testGeometryGeneration();

    void cleanupTestCase();
};

//=============================================================================================================

void TestElectrodeObject::initTestCase()
{
}

//=============================================================================================================

void TestElectrodeObject::testEmptyConstruction()
{
    ElectrodeObject obj;
    MNE_COMPARE(obj.totalContactCount(), 0);
    MNE_VERIFY(obj.implantation().empty());
    MNE_VERIFY(obj.selectedContact().empty());
    MNE_COMPARE(obj.contactStreams().instanceCount, 0);
}

//=============================================================================================================

void TestElectrodeObject::testSetImplantation()
{
    ElectrodeObject obj;
    obj.setImplantation(createTestImplantation(10, 12));
    MNE_COMPARE(obj.totalContactCount(), 120);
    MNE_COMPARE(obj.implantation().leads().size(), 10);
    MNE_COMPARE(obj.contactStreams().instanceCount, 120);
    MNE_COMPARE(obj.bodyStreams().instanceCount, 10); // one shaft per depth lead

    obj.setImplantation(createTestImplantation(2, 3));
    MNE_COMPARE(obj.totalContactCount(), 6);
    MNE_COMPARE(obj.contactAt(4)->name, std::string("S1_C1"));
}

//=============================================================================================================

void TestElectrodeObject::testContactSelection()
{
    ElectrodeObject obj;
    obj.setImplantation(createTestImplantation(2, 4));

    obj.selectContact("S0_C2");
    MNE_COMPARE(obj.selectedContact(), std::string("S0_C2"));
    obj.selectContact("S1_C0");
    MNE_COMPARE(obj.selectedContact(), std::string("S1_C0"));
    obj.selectContact("nope");
    MNE_VERIFY(obj.selectedContact().empty());

    obj.selectContact("S0_C1");
    obj.clearSelection();
    MNE_VERIFY(obj.selectedContact().empty());
}

//=============================================================================================================

void TestElectrodeObject::testContactValues()
{
    ElectrodeObject obj;
    obj.setImplantation(createTestImplantation(1, 4));
    const std::uint64_t generation = obj.contactStreams().instances.generation;

    std::map<std::string, float> values;
    values["S0_C0"] = 0.0f;
    values["S0_C2"] = 1.0f;
    obj.setContactValues(values, "Jet");
    MNE_COMPARE(obj.contactStreams().instances.generation, generation + 1);
    MNE_COMPARE(obj.totalContactCount(), 4);

    obj.clearContactValues();
    MNE_COMPARE(obj.contactStreams().instances.generation, generation + 2);
    MNE_VERIFY(obj.surfaceColors(Eigen::MatrixX3f::Zero(3, 3)).empty());

    // Painting the cortex: a depth contact stays in place and fades out linearly over 1 cm
    values.clear();
    values["S0_C0"] = 2.0f;
    obj.setContactValues(values);
    Eigen::MatrixX3f vertices(3, 3);
    vertices << 0.0f, 0.0f, 0.0f, -0.005f, 0.0f, 0.0f, -0.02f, 0.0f, 0.0f;
    const std::vector<uint32_t> colors = obj.surfaceColors(vertices);
    MNE_COMPARE(colors.size(), std::size_t(3));
    MNE_COMPARE(colors[0] >> 24, 255u);
    MNE_COMPARE(colors[1] >> 24, 127u);
    MNE_COMPARE(colors[1] & 0xFFFFFFu, colors[0] & 0xFFFFFFu); // same value, same colour
    MNE_COMPARE(colors[2] >> 24, 0u);
}

//=============================================================================================================

void TestElectrodeObject::testBoundingBox()
{
    ElectrodeObject obj;
    const IEEGImplantation implantation = createTestImplantation(2, 5);
    obj.setImplantation(implantation);

    const Eigen::Vector3f bbMin = obj.boundingBoxMin();
    const Eigen::Vector3f bbMax = obj.boundingBoxMax();
    const float pad = ElectrodeObject::kDepthContactRadius - 1e-6f;
    for (const IEEGContact& contact : implantation.contacts()) {
        for (int k = 0; k < 3; ++k) {
            MNE_VERIFY(bbMin[k] <= contact.position[k] - pad);
            MNE_VERIFY(bbMax[k] >= contact.position[k] + pad);
        }
    }
}

//=============================================================================================================

void TestElectrodeObject::testSingleContact()
{
    // A lead with a single contact has no body
    ElectrodeObject obj;
    obj.setImplantation(IEEGImplantation({makeContact("X1", Eigen::Vector3f(0.01f, 0.02f, 0.03f))}));
    MNE_COMPARE(obj.totalContactCount(), 1);
    MNE_COMPARE(obj.contactStreams().instanceCount, 1);
    MNE_COMPARE(obj.bodyStreams().instanceCount, 0);
}

//=============================================================================================================

void TestElectrodeObject::testGeometryGeneration()
{
    // A depth lead, a strip and a 2 x 2 grid, in metres
    std::vector<IEEGContact> contacts;
    contacts.reserve(12);
    for (int i = 0; i < 4; ++i)
        contacts.push_back(makeContact(std::format("LA{}", i + 1), Eigen::Vector3f(0.0f, 0.0f, 0.0035f * float(i))));
    for (int i = 0; i < 4; ++i)
        contacts.push_back(makeContact(std::format("ST{}", i + 1), Eigen::Vector3f(0.05f + 0.01f * float(i), 0.0f, 0.0f)));
    for (int row = 0; row < 2; ++row) {
        for (int col = 0; col < 2; ++col)
            contacts.push_back(makeContact(std::format("GR{}", row * 2 + col + 1), Eigen::Vector3f(0.01f * float(col), 0.05f + 0.01f * float(row), 0.0f)));
    }
    // A gap too wide for one array is not tied
    contacts[7].position.x() = 0.2f;
    IEEGImplantation implantation(contacts);
    MNE_VERIFY(implantation.setLeadType("GR", IEEGLeadType::Grid, 2, 2));

    ElectrodeObject obj;
    obj.setImplantation(implantation);

    // One sphere per contact; bodies: 1 shaft + 2 strip ties + 4 grid ties
    const InstancedStreams streams = obj.contactStreams();
    MNE_COMPARE(streams.instanceCount, 12);
    MNE_VERIFY(streams.indexCount > 0 && streams.vertices.bytes > 0);
    MNE_COMPARE(obj.bodyStreams().instanceCount, 1 + 2 + 4);

    // Drawn sizes follow the lead type: depth contacts are smaller than subdural ones
    float dist = 0.0f;
    const Eigen::Vector3f down(0.0f, 0.0f, -1.0f);
    MNE_COMPARE(obj.intersect(Eigen::Vector3f(ElectrodeObject::kDepthContactRadius * 0.9f, 0.0f, 1.0f), down, dist), 3);
    MNE_VERIFY(std::abs(dist - (1.0f - 0.0105f - 0.00048f)) < 1e-4f);
    MNE_COMPARE(obj.intersect(Eigen::Vector3f(ElectrodeObject::kDepthContactRadius * 1.1f, 0.0f, 1.0f), down, dist), -1);
    MNE_COMPARE(obj.intersect(Eigen::Vector3f(0.05f + ElectrodeObject::kDepthContactRadius * 1.1f, 0.0f, 1.0f), down, dist), 4);
    MNE_COMPARE(obj.contactLabel(4), std::string("ST1 (strip ST)"));
    MNE_COMPARE(obj.contactAt(9)->name, std::string("GR2"));
    MNE_VERIFY(obj.contactAt(12) == nullptr);

    // Leads get distinct colours; hovering re-uploads only the contact instances
    MNE_VERIFY(ElectrodeObject::leadColor(0) != ElectrodeObject::leadColor(1));
    const std::uint64_t bodyGeneration = obj.bodyStreams().instances.generation;
    const std::uint64_t contactGeneration = streams.instances.generation;
    obj.setHoveredContact(4);
    obj.setHoveredContact(4);
    MNE_COMPARE(obj.contactStreams().instances.generation, contactGeneration + 1);
    MNE_COMPARE(obj.bodyStreams().instances.generation, bodyGeneration);
}

//=============================================================================================================

void TestElectrodeObject::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestElectrodeObject, MNE_TEST(testEmptyConstruction), MNE_TEST(testSetImplantation), MNE_TEST(testContactSelection), MNE_TEST(testContactValues), MNE_TEST(testBoundingBox), MNE_TEST(testSingleContact), MNE_TEST(testGeometryGeneration))
