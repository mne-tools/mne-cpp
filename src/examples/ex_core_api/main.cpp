//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    The data model (core) read from FIFF (io): measurement info, channels, digitizer, transforms, projectors, covariance, events,
 *           annotations, evoked sets and the low-level file structure.
 *
 * Reads the sample recording of the MNE-CPP test data and compares every value
 * with MNE-Python 1.11 (read_raw_fif, read_cov, read_evokeds, read_trans,
 * find_events). Exits non-zero on any mismatch. With MNE_CPP_FIGURE_DIR set, the sensors and digitizer points
 * of the recording are rendered in head coordinates and written as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/channels/channels.h>
#include <mne/core/core.h>
#include <mne/core/hed_annotations.h>
#include <mne/io/io.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

bool near(double value, double expected, double relTol = 1e-6)
{
    return std::fabs(value - expected) <= relTol * std::fabs(expected);
}

//=============================================================================================================
/**
 * Renders the MEG sensors (magnetometer coils, moved into head coordinates with dev_head_t), the EEG electrodes
 * and the digitizer points of @p info from the front and from the left, and writes them as a figure.
 *
 * @param[in] info   The measurement info.
 */
void write_sensor_figure(const Info& info)
{
    using namespace mne::viz;
    if (!FigureWriter::enabled()) {
        return;
    }
    const Color megColor{90, 110, 140};
    const Color eegColor{230, 160, 30};
    const Color cardinalColor{210, 40, 40};
    const Color hpiColor{40, 160, 60};
    const Color extraColor{60, 130, 220};

    // Where the figure puts the sensors and digitizer points, in head coordinates
    FigurePlacement placement(FIFFV_COORD_HEAD);
    BrainSnapshot snapshot;
    std::vector<Eigen::Vector3f> eeg;
    eeg.reserve(info.chs.size());
    int magnetometers = 0;
    for (const ChannelInfo& ch : info.chs) {
        if (ch.kind == FIFFV_MEG_CH && ch.unit == FIFF_UNIT_T) {
            // One magnetometer per sensor location; its coil frame in head coordinates
            Eigen::Matrix4f coil = Eigen::Matrix4f::Identity();
            coil.block<3, 1>(0, 0) = ch.chpos.ex;
            coil.block<3, 1>(0, 1) = ch.chpos.ey;
            coil.block<3, 1>(0, 2) = ch.chpos.ez;
            coil.block<3, 1>(0, 3) = ch.chpos.r0;
            const Eigen::Matrix4f head = info.dev_head_t.trans * coil;
            snapshot.set_surface(std::format("sens_meg_mag_{}", ch.ch_name), MeshFactory::createPlate(head.block<3, 1>(0, 3), head, megColor, 0.014f));
            ++magnetometers;
            placement.add("magnetometer").at(Position(head.block<3, 1>(0, 3), info.dev_head_t.to)).at_channel(ch.ch_name);
        } else if (ch.kind == FIFFV_EEG_CH) {
            eeg.push_back(ch.chpos.r0); // EEG electrodes are in head coordinates already
            placement.add("electrode").at(Position(ch.chpos.r0, ch.coord_frame)).at_channel(ch.ch_name);
        }
    }
    snapshot.set_surface("sens_eeg_electrodes", MeshFactory::createBatchedSpheres(eeg, 0.004f, eegColor));

    std::vector<Eigen::Vector3f> cardinal;
    std::vector<Eigen::Vector3f> hpi;
    std::vector<Eigen::Vector3f> extra;
    cardinal.reserve(info.dig.size());
    hpi.reserve(info.dig.size());
    extra.reserve(info.dig.size());
    for (const DigPoint& point : info.dig) {
        const Eigen::Vector3f r(point.r[0], point.r[1], point.r[2]);
        if (point.kind == FIFFV_POINT_CARDINAL) {
            cardinal.push_back(r);
            placement.add("cardinal").at(Position(r, point.coord_frame));
        } else if (point.kind == FIFFV_POINT_HPI) {
            hpi.push_back(r);
            placement.add("hpi").at(Position(r, point.coord_frame));
        } else if (point.kind == FIFFV_POINT_EXTRA) {
            extra.push_back(r);
            placement.add("head_shape").at(Position(r, point.coord_frame));
        }
    }
    snapshot.set_surface("dig_cardinal", MeshFactory::createBatchedSpheres(cardinal, 0.006f, cardinalColor));
    snapshot.set_surface("dig_hpi", MeshFactory::createBatchedSpheres(hpi, 0.005f, hpiColor));
    snapshot.set_surface("dig_extra", MeshFactory::createBatchedSpheres(extra, 0.003f, extraColor));

    ViewVisibilityProfile& visible = snapshot.view().visibility;
    visible.sensMeg = visible.sensMegMag = visible.sensEeg = true;
    visible.dig = visible.digCardinal = visible.digHpi = visible.digExtra = true;
    // Sensors are drawn translucent with a glow, as in the brain view, so they show on its black background
    const Color background = Color::black();
    const Color text{230, 230, 230};
    snapshot.fit_camera();

    // From the front and from the left, side by side under a legend
    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    constexpr double kWidth = 480.0;
    constexpr double kHeight = 440.0;
    constexpr double kLegend = 36.0;
    constexpr double kCaption = 32.0;
    Canvas canvas(2 * kWidth, kLegend + kHeight + kCaption, background);
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const std::array<std::pair<Color, std::string>, 5> legend{{{megColor, std::format("{} MEG sensors", magnetometers)},
                                                               {eegColor, std::format("{} EEG electrodes", eeg.size())},
                                                               {cardinalColor, "LPA, nasion, RPA"},
                                                               {hpiColor, std::format("{} HPI coils", hpi.size())},
                                                               {extraColor, std::format("{} head shape points", extra.size())}}};
    double x = 12.0;
    for (const auto& [color, label] : legend) {
        canvas.set_pen(color);
        canvas.set_brush(Brush::solid(color));
        canvas.draw_ellipse({x + 6.0, kLegend / 2.0}, 6.0, 6.0);
        canvas.set_pen(text);
        canvas.draw_text(Rect{x + 18.0, 0.0, 240.0, kLegend}, Align::Left | Align::VCenter, label);
        x += 40.0 + metrics.advance(font, label);
    }
    const std::array<std::pair<ViewPreset, const char*>, 2> views{{{ViewPreset::Front, "from the front"}, {ViewPreset::Left, "from the left"}}};
    for (std::size_t i = 0; i < views.size(); ++i) {
        snapshot.view().preset = static_cast<int>(views[i].first);
        const auto image = std::make_shared<const Image>(snapshot.render(static_cast<int>(kWidth), static_cast<int>(kHeight), 2.0));
        const double left = static_cast<double>(i) * kWidth;
        canvas.draw_image(Rect{left, kLegend, kWidth, kHeight}, image, true);
        canvas.set_pen(text);
        canvas.draw_text(Rect{left, kLegend + kHeight, kWidth, kCaption}, Align::HCenter | Align::VCenter, views[i].second);
    }
    placement.save(FigureWriter::save(canvas.take(), "sensors_head",
                                      std::format("The {} MEG sensor locations moved into head coordinates with dev_head_t, the EEG electrodes and the "
                                                  "digitizer points of the recording, from the front and from the left.",
                                                  magnetometers)));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves
    CommandLineParser parser;
    parser.add_option({{"data"}, "Sample MEG <dir>.", "dir", appDir + "/../resources/data/mne-cpp-test-data/MEG/sample"});
    parser.process(argc, argv, "ex_core_api", MNE_CPP_VERSION);
    const std::string dir = parser.value("data");
    const TemporaryDirectory tmp("ex_core_api");
    bool ok = tmp.is_valid();

    //! [fiff_info_usage]
    Raw raw = read_raw_fif(dir + "/sample_audvis_trunc_raw.fif").value(); // reads the measurement info, raw data is read on demand
    const Info& info = raw.info;                                          // channels, sampling rate, bads, projectors, digitizer, transforms
    const ChannelInfo& first = info.chs[0];
    const RowVectorXi megPicks = info.pick_types(true, false, false, {}, info.bads); // good MEG channels
    //! [fiff_info_usage]
    // mne.io.read_raw_fif: 376 channels at 300.307 Hz, bads MEG 2443 + EEG 053, 4 projectors
    ok &= expect(info.nchan == 376 && near(info.sfreq, 300.3074951171875) && info.bads == StringList{"MEG 2443", "EEG 053"} && info.projs.size() == 4 && megPicks.size() == 305 && raw.first_samp == 12900 && raw.last_samp == 18906,
                 "Info: 376 channels at 300.307 Hz, 2 bads, 4 projectors, 305 good MEG channels");
    // ch 0: MEG 0113, planar gradiometer 3012 at (-0.1066, 0.0464, -0.0604) m, cal 3.16e-9
    ok &= expect(first.ch_name == "MEG 0113" && first.kind == FIFFV_MEG_CH && first.chpos.coil_type == FIFFV_COIL_VV_PLANAR_T1 && (first.chpos.r0 - Vector3f(-0.1066f, 0.0464f, -0.0604f)).norm() < 1e-6f && near(first.cal, 3.1600000394149674e-09),
                 "ChannelInfo/ChannelPosition: MEG0113 is a 3012 planar gradiometer at (-0.1066, 0.0464, -0.0604) m");

    //! [fiff_dig_point_set_usage]
    const DigPointSet& digitizer = info.dig;                             // 146 points in head coordinates
    DigPointSet cardinal = digitizer.pick_types({FIFFV_POINT_CARDINAL}); // LPA, nasion, RPA
    //! [fiff_dig_point_set_usage]
    // mne: 146 points; dig[0] = LPA at (-0.0713766, 0, 5.1e-9)
    ok &= expect(digitizer.size() == 146 && cardinal.size() == 3 && cardinal[0].ident == FIFFV_POINT_LPA && std::fabs(cardinal[0].r[0] + 0.07137661f) < 1e-7f,
                 "DigPointSet/DigPoint: 146 points, LPA at x = -71.38 mm");

    const std::filesystem::path datPath = tmp.file_path("electrodes.dat");
    std::ofstream(datPath) << "Nz 78 0 0.1 0\nLPA 76 -0.08 0 0\nRPA 82 0.08 0 0\nFz 1 0 0.06 0.08\nCz 2 0 0 0.1\n";
    //! [fiff_dig_montage_usage]
    const auto montage = read_dig_dat(datPath); // mne::Expected, like mne.channels.read_dig_dat
    //! [fiff_dig_montage_usage]
    ok &= expect(montage && montage->ch_names == std::vector<std::string>{"Fz", "Cz"} && montage->dig.size() == 5 && montage->dig[0].ident == FIFFV_POINT_LPA &&
                     montage->dig[4].kind == FIFFV_POINT_EEG,
                 "DigMontage: the Neuroscan .dat file holds Fz and Cz after LPA, nasion and RPA");

    //! [fiff_coord_trans_usage]
    const std::filesystem::path trans = path_from_utf8(dir + "/all-trans.fif");
    const mne::Transform headToMri = read_trans(trans, FIFFV_COORD_HEAD, FIFFV_COORD_MRI).value(); // throws mne::Error if it is missing
    const mne::Transform devHead = info.dev_head_t;                                                // device -> head, from the measurement info
    float r[3] = {0.0f, 0.0f, 0.0f};
    mne::Transform::apply_trans(r, devHead, true); // the device origin in head coordinates
    //! [fiff_coord_trans_usage]
    //! [expected_usage]
    if (auto mriToDevice = mne::read_trans(trans, FIFFV_COORD_MRI, FIFFV_COORD_DEVICE)) {
        ok = false; // all-trans.fif holds no MRI -> device transform
    } else {
        std::println("  ok   {}", mriToDevice.error().what()); // No MRI (surface RAS) -> MEG device coordinate transform in ...
    }
    //! [expected_usage]
    const mne::Transform back = devHead.inverted();
    // mne.read_trans: 1 -> 4 ... ; info["dev_head_t"] translation (-0.006129, 0.000064, 0.064742) m
    ok &= expect(devHead.from == FIFFV_COORD_DEVICE && devHead.to == FIFFV_COORD_HEAD && (Vector3f(r[0], r[1], r[2]) - Vector3f(-0.006129f, 0.000064f, 0.064742f)).norm() < 1e-6f && (back.trans * devHead.trans).isIdentity(1e-5f) && headToMri.from == FIFFV_COORD_HEAD && headToMri.to == FIFFV_COORD_MRI,
                 "mne::Transform: device origin maps to (-6.13, 0.06, 64.74) mm in head coordinates");

    //! [position_set_usage]
    PositionSet electrodes(FIFFV_COORD_HEAD); // the EEG electrodes, in head coordinates
    for (const ChannelInfo& ch : info.chs) {
        if (ch.kind == FIFFV_EEG_CH && !electrodes.append(Position(ch.chpos.r0, ch.coord_frame))) {
            ok = false; // an electrode in another frame is refused: [placement/frame-mismatch]
        }
    }
    const Expected<void> onMri = electrodes.expect_frame(FIFFV_COORD_MRI, "EEG electrodes on the MRI"); // an error: transform them first
    const Expected<PositionSet> inMri = headToMri.apply(electrodes);                                    // the electrodes in MRI coordinates
    //! [position_set_usage]
    ok &= expect(electrodes.size() == 60 && !onMri && inMri && inMri->frame() == FIFFV_COORD_MRI && inMri->rr() == headToMri.apply_trans(electrodes.rr()),
                 "PositionSet: the 60 head-frame electrodes reach the MRI only through the head to MRI transform");

    //! [fiff_coord_trans_set_usage]
    // Head -> MRI -> RAS -> MNI Talairach -> Talairach, as mne_analyze reports a picked location
    TransformSet chain;
    read_trans_chain(dir + "/../../subjects/sample/mri/brain-neuromag/sets/COR.fif", chain); // surface RAS -> RAS of the MRI set
    read_trans_chain(dir + "/all-trans.fif", chain);                                         // the coregistration, head -> MRI
    chain.addTalairach(read_mni_transform(MNE_TALAIRACH_XFM));                               // the subject's mri/transforms/talairach.xfm
    const mne::Vec3<float> headPoint{0.03f, -0.02f, 0.12f};                                  // metres
    const auto mni = chain.headToMni(MatrixView<const float>(headPoint.data(), 1, 3));
    const auto talairach = chain.mniToTalairach(mni);
    //! [fiff_coord_trans_set_usage]
    // mne.head_to_mni([0.03, -0.02, 0.12], "sample", mri_head_t): (36.47, -65.50, 57.83) mm
    ok &= expect(mni.extent(0) == 1 && talairach.extent(0) == 1 &&
                     std::hypot(mni[0, 0] - 0.036469229f, mni[0, 1] + 0.065504959f, mni[0, 2] - 0.057827104f) < 1e-6f &&
                     std::hypot(talairach[0, 0] - 0.036104536f, talairach[0, 1] + 0.060801158f, talairach[0, 2] - 0.056314317f) < 1e-6f,
                 "TransformSet: head point at (36.47, -65.50, 57.83) mm MNI like mne.head_to_mni");

    //! [fiff_proj_usage]
    const Projection& pca = info.projs[0]; // "PCA-v1", 1 vector over 102 magnetometers, inactive
    std::vector<Projection> projs = info.projs;
    Projection::activate_projs(projs);
    //! [fiff_proj_usage]
    ok &= expect(pca.desc == "PCA-v1" && !pca.active && pca.data.nrow == 1 && pca.data.ncol == 102 && projs[0].active,
                 "Projection/NamedMatrix: PCA-v1 is 1 x 102 and inactive until activated");

    //! [fiff_cov_usage]
    Covariance cov = read_cov(dir + "/sample_audvis-cov.fif").value();
    const Covariance megCov = cov.pick_channels(StringList(info.ch_names.begin() + 0, info.ch_names.begin() + 0 + 306), cov.bads); // good MEG channels only
    //! [fiff_cov_usage]
    // mne.read_cov: dim 366, nfree 15972, 2 bads, 4 projectors, C[0, 0] = 2.272355891906954e-23
    ok &= expect(cov.dim == 366 && cov.nfree == 15972 && cov.bads.size() == 2 && cov.projs.size() == 4 && near(cov.data(0, 0), 2.272355891906954e-23) && megCov.dim == 305,
                 "Covariance: 366 channels, 15972 degrees of freedom, C[0,0] matches mne.read_cov");

    //! [fiff_events_usage]
    const Events events = Events::find_events(raw, "STI 014").value(); // rising edges, like mne.find_events
    const std::string eventPath = utf8_from_path(tmp.file_path("sample-eve.fif"));
    const bool eventsWritten = write_events(eventPath, events).has_value();
    const Events eventsBack = read_events(eventPath).value(); // mne.read_events reads this file too
    //! [fiff_events_usage]
    // mne.find_events(raw, "STI 014"): 25 events, first [13988, 0, 2], [14172, 0, 3], [14385, 0, 1]
    ok &= expect(events.num_events() == 25 && events.events.row(0) == RowVector3i(13988, 0, 2) && events.events.row(2) == RowVector3i(14385, 0, 1) && eventsWritten && eventsBack.events == events.events,
                 "Events: 25 trigger events match mne.find_events and round-trip through -eve.fif");

    //! [fiff_annotations_usage]
    mne::Matrix<int> firstThree(3, 3);
    for (std::size_t row = 0; row < firstThree.extent(0); ++row) {
        for (std::size_t col = 0; col < firstThree.extent(1); ++col) {
            firstThree[row, col] = events.events(row, col);
        }
    }
    Annotations annotations = annotations_from_events(firstThree, info.sfreq, {{1, "auditory/left"}, {2, "auditory/right"}}, raw.first_samp);
    annotations.append(5.5, 1.0, "BAD_blink"); // onset s from the first sample, duration s, description
    // As raw.annotations.save: onsets from the measurement date, which the CSV stores as dates
    const std::filesystem::path csv = tmp.file_path("annot.csv");
    const bool annotationsWritten = write_annotations(csv, annotations_of_recording(annotations, info, raw.first_samp)).has_value();
    // As raw.set_annotations(mne.read_annotations(csv)): back to seconds from the first sample
    const Annotations annotationsBack = annotations_in_recording(read_annotations(csv).value(), info, raw.first_samp, raw.last_samp - raw.first_samp + 1).value();
    const auto eventsAgain = events_from_annotations(annotationsBack.select("auditory"), info.sfreq, {{"auditory/left", 1}, {"auditory/right", 2}}, raw.first_samp);
    //! [fiff_annotations_usage]
    // Event 13988 (code 2) is (13988 - 12900) / 300.307 s = 3.6230 s after the first sample; code 3 has no description and stays "3"; the CSV keeps onsets to well within half a sample
    ok &= expect(annotationsWritten && annotationsBack.size() == 4 && std::fabs(annotationsBack.select("auditory/right")[0].onset - (13988 - 12900) / info.sfreq) < 0.5 / info.sfreq && eventsAgain.extent(0) == 2 && eventsAgain[0, 0] == 13988 && eventsAgain[1, 0] == 14385 && eventsAgain[1, 2] == 1 && annotationsBack.select("3").size() == 1,
                 "Annotations: events become onsets in seconds and back, with descriptions as codes");

    //! [hed_annotations_usage]
    // The first two annotations described with HED strings, validated against the bundled HED 8.3.0 schema
    Annotations tones;
    tones.push_back(annotationsBack[0]);
    tones.push_back(annotationsBack[1]);
    const Expected<HEDAnnotations> hed = HEDAnnotations::create(tones, std::vector<std::string>{"Sensory-event, Experimental-stimulus, Auditory-presentation, (Tone, Frequency/550 Hz)", "Sensory-event, Experimental-stimulus, Auditory-presentation, (Tone, Frequency/440 Hz)"});
    const Expected<HEDAnnotations> misspelt = HEDAnnotations::create(tones, std::string("Sensory-event, (Tone, Frequency/550 khz)")); // unit case matters
    //! [hed_annotations_usage]
    // mne.HEDAnnotations: valid strings are kept as given and sorted for comparison; "khz" is no unit of frequencyUnits
    ok &= expect(hed && hed->hed_strings()[1].ends_with("440 Hz)") && hed->sorted_hed_string(0).short_form() == "Auditory-presentation,Experimental-stimulus,Sensory-event,(Frequency/550 Hz,Tone)" && !misspelt &&
                     std::string_view(misspelt.error().what()).find("UNITS_INVALID") != std::string_view::npos,
                 "HEDAnnotations: HED strings validated and sorted as mne.HEDAnnotations (hedtools) does, a wrong unit refused");

    //! [fiff_evoked_set_usage]
    EvokedSet evokedSet = read_evokeds(path_from_utf8(dir + "/sample_audvis-ave.fif")).value(); // all conditions of an -ave.fif file
    const Evoked& leftAuditory = evokedSet.evoked[0];
    //! [fiff_evoked_set_usage]
    // mne.read_evokeds: 4 conditions, "Left Auditory" nave 55, 376 x 421 samples starting at -0.1998 s
    ok &= expect(evokedSet.evoked.size() == 4 && leftAuditory.comment == "Left Auditory" && leftAuditory.nave == 55 && leftAuditory.data.cols() == 421 && std::fabs(leftAuditory.times(0) + 0.19979521f) < 1e-6f,
                 "EvokedSet/Evoked: 4 conditions; Left Auditory averages 55 epochs over 421 samples");

    //! [fiff_stream_usage]
    FIFFStream stream(path_from_utf8(dir + "/sample_audvis-ave.fif"));
    const bool opened = stream.open();
    const std::vector<std::shared_ptr<FIFFDirNode>> measNodes = stream.dirtree()->dir_tree_find(FIFFB_MEAS_INFO);
    const std::optional<FIFFTag> nchan = measNodes.front()->find_tag(stream, FIFF_NCHAN); // raw tag access
    const FIFFId fileId = stream.id();
    stream.close();
    //! [fiff_stream_usage]
    ok &= expect(opened && measNodes.size() == 1 && nchan && *nchan->to_int() == 376 && !fileId.empty() && fileId.version > 0,
                 "FIFFStream/FIFFDirNode/FIFFTag/FIFFId: the FIFF_NCHAN tag of the measurement block reads 376");

    //! [fiff_explain_usage]
    // The block tree of a transform file, as MNE-C fiff_dir_tree prints it, with the names of tags and units
    FIFFStream transStream(path_from_utf8(dir + "/all-trans.fif"));
    transStream.open();
    std::ostringstream tree;
    transStream.dirtree()->print(tree);
    transStream.close();
    const std::string transformTag = FIFFExplain::tag(FIFF_COORD_TRANS);                                              // "transform"
    const std::string gradiometerUnit = FIFFExplain::unitMultiplier(FIFF_UNITM_F) + FIFFExplain::unit(FIFF_UNIT_T_M); // "fT/m"
    //! [fiff_explain_usage]
    // mne.io.show_fiff(all-trans.fif): FIFFB_ROOT holding file ID (printed as the block id), dir pointer, free list,
    // 2 transforms and a NOP
    const StringList treeLines = split(tree.str(), '\n', true);
    ok &= expect(treeLines.size() == 6 && treeLines[0].starts_with("999 = root") && treeLines[3] == "  222 = transform       [2]" && treeLines[5] == "}" && transformTag == "transform" && gradiometerUnit == "fT/m",
                 "FIFFExplain/FIFFDirNode::print: the tree of all-trans.fif lists the blocks and tags mne.io.show_fiff shows");

    //! [fiff_digitizer_data_usage]
    DigitizerData digData;
    digData.points = info.dig;
    digData.coord_frame = FIFFV_COORD_HEAD;
    digData.head_mri_t_adj = headToMri;
    digData.pick_cardinal_fiducials(); // LPA, nasion and RPA moved into MRI coordinates
    //! [fiff_digitizer_data_usage]
    // mne: apply_trans(invert_transform(mri_head_t), dig[0]["r"]) = (-0.06925742, 0.01058946, -0.02500086)
    ok &= expect(digData.nfids() == 3 && (Map<Vector3f>(digData.mri_fids[0].r) - Vector3f(-0.06925742f, 0.01058946f, -0.02500086f)).norm() < 1e-6f, "DigitizerData moves the 3 cardinal fiducials into MRI coordinates");

    //! [fiff_sparse_matrix_usage]
    Eigen::SparseMatrix<double> eigen(3, 4);
    eigen.insert(0, 1) = 2.0;
    eigen.insert(2, 3) = -1.5;
    eigen.makeCompressed();
    const FIFFSparseMatrix fiffSparse = FIFFSparseMatrix::fromEigenSparse(eigen); // FIFF storage layout
    const Eigen::SparseMatrix<double> backToEigen = fiffSparse.toEigenSparse();
    //! [fiff_sparse_matrix_usage]
    ok &= expect(backToEigen.coeff(2, 3) == -1.5 && backToEigen.nonZeros() == 2, "FIFFSparseMatrix round-trips an Eigen sparse matrix");

    auto badsStream = FIFFStream::open(path_from_utf8(dir + "/sample_audvis_trunc_raw.fif"));
    const StringList facadeBads = badsStream ? badsStream->read_bad_channels(badsStream->dirtree()) : StringList();
    ok &= expect(facadeBads == info.bads, "FIFFStream::read_bad_channels finds the same 2 bads as Info");

    //! [fiff_io_usage]
    FIFFFile io(path_from_utf8(dir + "/sample_audvis-ave.fif")); // detects what the file holds (raw, evoked, fwd, ...)
    //! [fiff_io_usage]
    ok &= expect(io.evoked.size() == 4 && io.raw.empty(), "FIFFFile finds the 4 evoked sets in an -ave.fif file");

    //! [fiff_api_figure]
    write_sensor_figure(info);
    //! [fiff_api_figure]

    std::println("{}", ok ? "All fiff checks passed." : "fiff checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
