//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_dicom.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_dicom() and write_dicom() on small synthetic DICOM files written by the test.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/dicom/dicom_file.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

/** A 5 x 6 axial MR image with negative and positive integer values. */
DICOMImage axial_image()
{
    DICOMImage image;
    image.rows = 5;
    image.columns = 6;
    image.pixel_spacing = {2.0, 3.0};
    image.slice_thickness = 4.0;
    image.spacing_between_slices = 4.5;
    image.image_position = std::array<double, 3>{-100.0, -120.0, 30.0};
    image.image_orientation = std::array<double, 6>{1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    image.slice_location = 30.0;
    image.series_number = 7;
    image.acquisition_number = 12;
    image.instance_number = 3;
    image.images_in_acquisition = 30;
    image.acquisition_time = 12 * 3600.0 + 34 * 60.0 + 56.25;
    image.repetition_time = 2000.0;
    image.echo_time = 30.0;
    image.series_instance_uid = "1.2.3.4";
    for (int i = 0; i < 30; ++i) {
        image.pixels.push_back(static_cast<float>(i * 37 - 400));
    }
    return image;
}

std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void write_bytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/** An implicit VR little endian element. */
void implicit_element(std::vector<std::uint8_t>& out, std::uint16_t group, std::uint16_t element, const std::vector<std::uint8_t>& value,
                      std::uint32_t length)
{
    for (const std::uint16_t word : {group, element}) {
        out.push_back(static_cast<std::uint8_t>(word & 0xFFU));
        out.push_back(static_cast<std::uint8_t>(word >> 8U));
    }
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>((length >> shift) & 0xFFU));
    }
    out.insert(out.end(), value.begin(), value.end());
}

void implicit_element(std::vector<std::uint8_t>& out, std::uint16_t group, std::uint16_t element, const std::vector<std::uint8_t>& value)
{
    implicit_element(out, group, element, value, static_cast<std::uint32_t>(value.size()));
}

std::vector<std::uint8_t> text_value(const std::string& text)
{
    std::vector<std::uint8_t> value(text.begin(), text.end());
    if (value.size() % 2 != 0) {
        value.push_back(' ');
    }
    return value;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIoDicom
 *
 * @brief Tests the minimal DICOM reader and writer.
 */
class TestIoDicom : public QObject
{
    Q_OBJECT

private slots:
    void roundTrip_data();
    void roundTrip();
    void rescale();
    void mosaic();
    void affine();
    void skipsSequences();
    void errors();

private:
    QTemporaryDir m_dir;
};

//=============================================================================================================

void TestIoDicom::roundTrip_data()
{
    QTest::addColumn<bool>("implicitVR");
    QTest::addColumn<bool>("preamble");
    QTest::newRow("explicit VR, Part 10") << false << true;
    QTest::newRow("implicit VR, Part 10") << true << true;
    QTest::newRow("implicit VR, bare data set") << true << false;
}

void TestIoDicom::roundTrip()
{
    QFETCH(bool, implicitVR);
    QFETCH(bool, preamble);
    QVERIFY(m_dir.isValid());
    const std::filesystem::path path = std::filesystem::path(m_dir.path().toStdString()) / "image.dcm";
    const DICOMImage written = axial_image();
    QVERIFY(write_dicom(path, written, {.implicit_vr = implicitVR, .preamble = preamble}).has_value());
    auto read = read_dicom(path);
    QVERIFY2(read.has_value(), read ? "" : read.error().what());
    QCOMPARE(read->rows, written.rows);
    QCOMPARE(read->columns, written.columns);
    QCOMPARE(read->frames, 1U);
    QCOMPARE(read->pixel_spacing, written.pixel_spacing);
    QCOMPARE(read->slice_thickness, 4.0);
    QCOMPARE(read->spacing_between_slices, 4.5);
    QVERIFY(read->image_position.has_value() && *read->image_position == *written.image_position);
    QVERIFY(read->image_orientation.has_value() && *read->image_orientation == *written.image_orientation);
    QCOMPARE(read->slice_location.value_or(0.0), 30.0);
    QCOMPARE(read->series_number, 7);
    QCOMPARE(read->acquisition_number, 12);
    QCOMPARE(read->instance_number, 3);
    QCOMPARE(read->images_in_acquisition, 30U);
    QVERIFY(std::abs(read->acquisition_time.value_or(0.0) - written.acquisition_time.value_or(-1.0)) < 1e-6);
    QCOMPARE(read->repetition_time, 2000.0);
    QCOMPARE(read->echo_time, 30.0);
    QCOMPARE(read->modality, std::string("MR"));
    QCOMPARE(read->series_instance_uid, std::string("1.2.3.4"));
    QVERIFY(!read->is_mosaic());
    QCOMPARE(read->slice_count(), 1U);
    QCOMPARE(read->pixels, written.pixels);
    QCOMPARE(read->voxels(), written.pixels);
}

//=============================================================================================================

void TestIoDicom::rescale()
{
    const std::filesystem::path path = std::filesystem::path(m_dir.path().toStdString()) / "rescaled.dcm";
    DICOMImage image = axial_image();
    image.rescale_slope = 0.5;
    image.rescale_intercept = -1000.0;
    for (std::size_t i = 0; i < image.pixels.size(); ++i) {
        image.pixels[i] = static_cast<float>(-1000.0 + 0.5 * static_cast<double>(i * 101));
    }
    QVERIFY(write_dicom(path, image).has_value());
    auto read = read_dicom(path);
    QVERIFY(read.has_value());
    QCOMPARE(read->rescale_slope, 0.5);
    QCOMPARE(read->rescale_intercept, -1000.0);
    QCOMPARE(read->pixels, image.pixels);
}

//=============================================================================================================

void TestIoDicom::mosaic()
{
    // Five slices of 3 x 2 voxels in a 3 x 3 mosaic of 9 x 6 pixels: voxel value = 100 slice + 10 y + x
    const std::filesystem::path path = std::filesystem::path(m_dir.path().toStdString()) / "mosaic.dcm";
    DICOMImage image = axial_image();
    image.rows = 6;
    image.columns = 9;
    image.mosaic_images = 5;
    image.pixels.assign(54, 0.0F);
    for (int k = 0; k < 5; ++k) {
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 3; ++x) {
                const int at = ((k / 3) * 2 + y) * 9 + (k % 3) * 3 + x;
                image.pixels[static_cast<std::size_t>(at)] = static_cast<float>(100 * k + 10 * y + x);
            }
        }
    }
    QVERIFY(write_dicom(path, image).has_value());
    auto read = read_dicom(path);
    QVERIFY(read.has_value());
    QVERIFY(read->is_mosaic());
    QVERIFY(read->image_type.find("MOSAIC") != std::string::npos);
    QCOMPARE(read->mosaic_images, 5U);
    QCOMPARE(read->mosaic_tiles(), 3U);
    QCOMPARE(read->slice_count(), 5U);
    QCOMPARE(read->slice_rows(), 2U);
    QCOMPARE(read->slice_columns(), 3U);
    const std::vector<float> voxels = read->voxels();
    QCOMPARE(voxels.size(), std::size_t{30});
    for (int k = 0; k < 5; ++k) {
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 3; ++x) {
                QCOMPARE(voxels[static_cast<std::size_t>((k * 2 + y) * 3 + x)], static_cast<float>(100 * k + 10 * y + x));
            }
        }
    }
    // The first slice lies (9 - 3) / 2 columns of 3 mm and (6 - 2) / 2 rows of 2 mm in from the mosaic's corner
    const std::array<double, 16> affine = read->affine();
    QCOMPARE(affine[3], 100.0 - 9.0);
    QCOMPARE(affine[7], 120.0 - 4.0);
}

//=============================================================================================================

void TestIoDicom::affine()
{
    // Axial: the row direction is patient left (L), the columns run posterior (P); RAS negates both
    const std::array<double, 16> axial = axial_image().affine();
    const std::array<double, 16> expected{-3.0, 0.0, 0.0, 100.0, 0.0, -2.0, 0.0, 120.0, 0.0, 0.0, 4.5, 30.0, 0.0, 0.0, 0.0, 1.0};
    QCOMPARE(axial, expected);
    // Sagittal: rows along anterior-posterior, columns head to foot; the normal is the cross product
    DICOMImage sagittal = axial_image();
    sagittal.image_orientation = std::array<double, 6>{0.0, 1.0, 0.0, 0.0, 0.0, -1.0};
    sagittal.spacing_between_slices = 0.0;
    const std::array<double, 16> m = sagittal.affine();
    QCOMPARE(m[1 * 4 + 0], -3.0); // x index -> RAS y (P negated)
    QCOMPARE(m[2 * 4 + 1], -2.0); // y index -> RAS z (foot)
    QCOMPARE(m[0 * 4 + 2], 4.0);  // slices along -L x -> RAS x, the slice thickness without a spacing
    DICOMImage bare;
    QCOMPARE(bare.affine()[0], -1.0);
}

//=============================================================================================================

void TestIoDicom::skipsSequences()
{
    // An implicit VR data set with an undefined-length sequence of an undefined-length item that nests a sequence
    std::vector<std::uint8_t> bytes;
    implicit_element(bytes, 0x0008, 0x0060, text_value("MR"));
    implicit_element(bytes, 0x0008, 0x1140, {}, 0xFFFFFFFFU); // Referenced Image Sequence, undefined length
    implicit_element(bytes, 0xFFFE, 0xE000, {}, 0xFFFFFFFFU); // item, undefined length
    implicit_element(bytes, 0x0008, 0x1150, text_value("1.2.840.10008.5.1.4.1.1.4"));
    implicit_element(bytes, 0x0040, 0xA730, {}, 0xFFFFFFFFU);  // nested sequence
    implicit_element(bytes, 0xFFFE, 0xE000, text_value("ab")); // item of defined length
    implicit_element(bytes, 0xFFFE, 0xE0DD, {});
    implicit_element(bytes, 0xFFFE, 0xE00D, {});
    implicit_element(bytes, 0xFFFE, 0xE0DD, {});
    implicit_element(bytes, 0x0028, 0x0010, {2, 0});
    implicit_element(bytes, 0x0028, 0x0011, {2, 0});
    implicit_element(bytes, 0x0028, 0x0100, {8, 0});
    implicit_element(bytes, 0x0028, 0x0103, {0, 0});
    implicit_element(bytes, 0x7FE0, 0x0010, {1, 2, 3, 250});
    const std::filesystem::path path = std::filesystem::path(m_dir.path().toStdString()) / "sequence.dcm";
    write_bytes(path, bytes);
    auto read = read_dicom(path);
    QVERIFY2(read.has_value(), read ? "" : read.error().what());
    QCOMPARE(read->modality, std::string("MR"));
    QCOMPARE(read->pixels, (std::vector<float>{1.0F, 2.0F, 3.0F, 250.0F}));
}

//=============================================================================================================

void TestIoDicom::errors()
{
    const std::filesystem::path dir(m_dir.path().toStdString());
    auto missing = read_dicom(dir / "missing.dcm");
    QVERIFY(!missing.has_value());
    QCOMPARE(missing.error().code, ErrorCode::Io);

    // A file cut in its pixel data, as a scanner writes it while the reader polls
    const std::filesystem::path whole = dir / "whole.dcm";
    QVERIFY(write_dicom(whole, axial_image()).has_value());
    std::vector<std::uint8_t> bytes = read_bytes(whole);
    const std::vector<std::uint8_t> cut(bytes.begin(), bytes.end() - 10);
    write_bytes(dir / "cut.dcm", cut);
    auto truncated = read_dicom(dir / "cut.dcm");
    QVERIFY(!truncated.has_value());
    QCOMPARE(truncated.error().code, ErrorCode::Format);

    // Big endian (same length of the UID) is refused
    const std::string little = "1.2.840.10008.1.2.1";
    const auto at = std::search(bytes.begin(), bytes.end(), little.begin(), little.end());
    QVERIFY(at != bytes.end());
    *(at + static_cast<std::ptrdiff_t>(little.size()) - 1) = '2';
    write_bytes(dir / "big.dcm", bytes);
    auto big = read_dicom(dir / "big.dcm");
    QVERIFY(!big.has_value());
    QCOMPARE(big.error().code, ErrorCode::Unsupported);

    write_bytes(dir / "text.dcm", std::vector<std::uint8_t>{'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o', 'r', 'l', 'd', '!'});
    QVERIFY(!read_dicom(dir / "text.dcm").has_value());

    DICOMImage wrong = axial_image();
    wrong.pixels.pop_back();
    QVERIFY(!write_dicom(dir / "wrong.dcm", wrong).has_value());
    QVERIFY(!write_dicom(dir / "bare.dcm", axial_image(), {.implicit_vr = false, .preamble = false}).has_value());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestIoDicom)
#include "test_io_dicom.moc"
