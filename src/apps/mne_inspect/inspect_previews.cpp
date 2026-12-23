//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_previews.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The previews of MNE Inspect's library: drawing, the cache on disk and the workers.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inspect_previews.h"

#include <analyze_command_line.h>
#include <analyze_file_content.h>
#include <analyze_mri_planes.h>

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/tfr/tfr_io.h>
#include <mne/fs/fs.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/mri/mri.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <format>
#include <span>
#include <system_error>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Image pixels per figure pixel: previews are sharp on high-resolution screens. */
constexpr double kScale = 2.0;

/** At most this many seconds of raw data are drawn. */
constexpr double kExcerptSeconds = 3.0;

/** The channel types drawn, in this order of preference, with MNE-Python's colours (mne.defaults DEFAULTS["color"]). */
constexpr std::array<std::pair<std::string_view, Color>, 10> kTypeColors{{{"grad", Color{0, 0, 255, 255}},
                                                                          {"mag", Color{0, 0, 139, 255}},
                                                                          {"eeg", Color{0, 0, 0, 255}},
                                                                          {"seeg", Color{139, 69, 19, 255}},
                                                                          {"ecog", Color{0, 0, 0, 255}},
                                                                          {"dbs", Color{46, 139, 87, 255}},
                                                                          {"eog", Color{0, 0, 0, 255}},
                                                                          {"ecg", Color{191, 0, 191, 255}},
                                                                          {"emg", Color{0, 0, 0, 255}},
                                                                          {"misc", Color{0, 0, 0, 255}}}};

/** @return The first @p bytes of the SHA-256 of a text, in hex: a name for a file. */
std::string hash_of(std::string_view text, std::size_t bytes)
{
    const SHA256::Digest digest = SHA256::hash(text);
    return to_hex(std::span<const std::byte>(digest.data(), std::min(bytes, digest.size())));
}

/** @return A channel type as a label, upper case. */
std::string label_of(std::string_view type)
{
    std::string label(type);
    std::ranges::transform(label, label.begin(), [](unsigned char c) { return static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c); });
    return label;
}

/** Grey of the labels and axes. */
constexpr Color kInk{90, 90, 90, 255};

/** A channel type's traces, drawn on top of each other in a band. */
struct Band
{
    std::string type;                       /**< The channel type. */
    Color color;                            /**< Its colour. */
    std::vector<Eigen::RowVectorXd> traces; /**< One row of values per channel. */
};

/** The q-th quantile (0 to 1) of values, linearly interpolated as numpy.percentile. */
double quantile(std::vector<double> values, double q)
{
    if (values.empty()) {
        return 0.0;
    }
    std::ranges::sort(values);
    const double position = q * static_cast<double>(values.size() - 1);
    const auto below = static_cast<std::size_t>(std::floor(position));
    const std::size_t above = std::min(below + 1, values.size() - 1);
    return values[below] + (position - static_cast<double>(below)) * (values[above] - values[below]);
}

/** @return The bands of up to three channel types of a recording's rows, the bad channels left out. */
std::vector<Band> bands_of(const Info& info, const Eigen::MatrixXd& data)
{
    std::vector<Band> bands;
    for (const auto& [type, color] : kTypeColors) {
        Band band{std::string(type), color, {}};
        for (std::int32_t row = 0; row < static_cast<std::int32_t>(info.chs.size()) && row < data.rows(); ++row) {
            if (info.channel_type(row) == type && std::ranges::find(info.bads, info.chs[static_cast<std::size_t>(row)].ch_name) == info.bads.end()) {
                const Eigen::RowVectorXd trace = data.row(row);
                band.traces.push_back(trace.array() - trace.mean());
            }
        }
        if (!band.traces.empty()) {
            bands.push_back(std::move(band));
        }
        if (bands.size() == 3) {
            break;
        }
    }
    return bands;
}

/**
 * Draws the bands of traces into an area of a canvas, each type in its own band, scaled so the @p fill quantile of
 * its magnitudes reaches the band's edge; @p zero marks a sample with a line.
 */
void draw_bands(Canvas& canvas, const Rect& area, const std::vector<Band>& bands, std::optional<Eigen::Index> zero, double fill)
{
    const double bandHeight = area.height / static_cast<double>(std::max<std::size_t>(bands.size(), 1));
    Font font;
    font.pixel_size = 9.0;
    canvas.set_font(font);
    for (std::size_t b = 0; b < bands.size(); ++b) {
        const Band& band = bands[b];
        const double top = area.y + bandHeight * static_cast<double>(b);
        const double middle = top + bandHeight / 2.0;
        std::vector<double> magnitudes;
        for (const Eigen::RowVectorXd& trace : band.traces) {
            for (Eigen::Index i = 0; i < trace.size(); ++i) {
                magnitudes.push_back(std::abs(trace[i]));
            }
        }
        const double scale = quantile(std::move(magnitudes), fill);
        const double half = bandHeight * 0.42;
        const Eigen::Index samples = band.traces.front().size();
        // The envelope of each column of pixels (its minimum and maximum), so lines and peaks are drawn as they are
        // however many samples a column holds, not aliased
        const auto columns = static_cast<Eigen::Index>(std::max(1.0, std::min(area.width * 2.0, static_cast<double>(samples))));
        Color ink = band.color;
        ink.a = static_cast<std::uint8_t>(std::clamp(1400.0 / static_cast<double>(band.traces.size() + 10), 14.0, 230.0));
        Pen pen;
        pen.color = ink;
        pen.width = 0.6;
        canvas.set_pen(pen);
        const auto y_of = [&](double value) {
            return middle - (scale > 0.0 ? std::clamp(value / scale, -1.15, 1.15) : 0.0) * half;
        };
        for (const Eigen::RowVectorXd& trace : band.traces) {
            std::vector<Point> points;
            points.reserve(static_cast<std::size_t>(2 * columns));
            for (Eigen::Index column = 0; column < columns; ++column) {
                const Eigen::Index from = column * samples / columns;
                const Eigen::Index to = std::max(from + 1, (column + 1) * samples / columns);
                const double low = trace.segment(from, to - from).minCoeff();
                const double high = trace.segment(from, to - from).maxCoeff();
                const double x = area.x + area.width * (static_cast<double>(column) + 0.5) / static_cast<double>(columns);
                points.push_back(Point{x, y_of(column % 2 == 0 ? low : high)});
                if (high > low) {
                    points.push_back(Point{x, y_of(column % 2 == 0 ? high : low)});
                }
            }
            canvas.draw_polyline(points);
        }
        // The label on a white ground, readable over the traces
        canvas.fill_rect(Rect{area.x + 1.0, top + 1.0, 64.0, 12.0}, Brush::solid(Color{255, 255, 255, 210}));
        canvas.set_pen(kInk);
        canvas.draw_text(Point{area.x + 3.0, top + 10.0}, std::format("{} \xC2\xB7 {}", label_of(band.type), band.traces.size()));
        if (zero) {
            const double x = area.x + area.width * (static_cast<double>(*zero) + 0.5) / static_cast<double>(samples);
            Pen line;
            line.color = Color{120, 120, 120, 160};
            line.style = LineStyle::Dash;
            canvas.set_pen(line);
            canvas.draw_line(Point{x, top + 2.0}, Point{x, top + bandHeight - 2.0});
        }
    }
}

/** @return The image of a canvas, with the bundled fonts. */
RasterImage raster_of(const Canvas& canvas)
{
    const std::shared_ptr<const FontLibrary> fonts = FontLibrary::shared();
    RasterOptions options;
    options.scale = kScale;
    options.fonts = fonts.get();
    return to_raster(canvas.display_list(), options);
}

/** @return A canvas of the preview's size on white, with a caption at the bottom. */
Canvas canvas_of(int width, int height, std::string_view caption)
{
    Canvas canvas(width, height, Color::white());
    Font font;
    font.pixel_size = 9.0;
    canvas.set_font(font);
    canvas.set_pen(kInk);
    canvas.draw_text(Rect{4.0, static_cast<double>(height) - 13.0, static_cast<double>(width) - 8.0, 12.0}, Align::Right | Align::VCenter, caption);
    return canvas;
}

/** A preview of the first seconds of raw data. */
Expected<RasterImage> raw_preview(const InspectLibraryItem& item, int width, int height)
{
    Expected<Raw> raw = read_raw(item.path);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    // The bad channels the library knows, e.g. those of channels.tsv, are left out as those of the file
    if (item.info.source.contains("bads")) {
        raw->info.bads = item.info.bads;
    }
    const double sfreq = static_cast<double>(raw->info.sfreq);
    if (sfreq <= 0.0 || raw->last_samp < raw->first_samp) {
        return fail(ErrorCode::Format, "{} has no samples", utf8_from_path(item.path.filename()));
    }
    const int last = std::min(raw->last_samp, raw->first_samp + static_cast<int>(std::lround(kExcerptSeconds * sfreq)) - 1);
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    if (!raw->read_raw_segment(data, times, raw->first_samp, last)) {
        return fail(ErrorCode::Io, "cannot read the first seconds of {}", utf8_from_path(item.path.filename()));
    }
    const std::vector<Band> bands = bands_of(raw->info, data);
    if (bands.empty()) {
        return fail(ErrorCode::NotFound, "{} has no good channel to draw", utf8_from_path(item.path.filename()));
    }
    Canvas canvas = canvas_of(width, height, std::format("0\xE2\x80\x93{:.1f} s \xC2\xB7 {:g} Hz", static_cast<double>(data.cols()) / sfreq, std::round(sfreq * 10.0) / 10.0));
    // A blink or a jump may leave its band: the 99.9th percentile fills it
    draw_bands(canvas, Rect{2.0, 2.0, static_cast<double>(width) - 4.0, static_cast<double>(height) - 16.0}, bands, std::nullopt, 0.999);
    return raster_of(canvas);
}

/** A preview of the first evoked response. */
Expected<RasterImage> evoked_preview(const InspectLibraryItem& item, int width, int height)
{
    Expected<Evoked> evoked = read_evoked(item.path, 0);
    if (!evoked) {
        return std::unexpected(evoked.error());
    }
    const std::vector<Band> bands = bands_of(evoked->info, evoked->data);
    if (bands.empty() || evoked->times.size() < 2) {
        return fail(ErrorCode::NotFound, "{} has no good channel to draw", utf8_from_path(item.path.filename()));
    }
    std::optional<Eigen::Index> zero;
    for (Eigen::Index i = 0; i + 1 < evoked->times.size(); ++i) {
        if (evoked->times[i] <= 0.0f && evoked->times[i + 1] > 0.0f) {
            zero = i + 1;
        }
    }
    const std::string caption = std::format("{} \xC2\xB7 nave {} \xC2\xB7 {:.0f}\xE2\x80\x93{:.0f} ms", evoked->comment, evoked->nave, evoked->times[0] * 1000.0f,
                                            evoked->times[evoked->times.size() - 1] * 1000.0f);
    Canvas canvas = canvas_of(width, height, caption);
    // The response is all there, its peak at the band's edge
    draw_bands(canvas, Rect{2.0, 2.0, static_cast<double>(width) - 4.0, static_cast<double>(height) - 16.0}, bands, zero, 1.0);
    return raster_of(canvas);
}

/** @return 0 for "<stem>-lh.stc", 1 for "<stem>-rh.stc", -1 otherwise. */
int stc_hemisphere(const std::filesystem::path& file)
{
    const std::string name = to_lower(utf8_from_path(file.filename()));
    return name.ends_with("-lh.stc") ? 0 : (name.ends_with("-rh.stc") ? 1 : -1);
}

/** A preview of a source estimate: its hemisphere on the subject's inflated cortex at its peak, or its course. */
Expected<RasterImage> estimate_preview(const InspectLibraryItem& item, int width, int height)
{
    Expected<SourceEstimate> own = read_analyze_estimate(item.path);
    if (!own) {
        return std::unexpected(own.error());
    }
    int hemi = std::max(stc_hemisphere(item.path), 0);
    Expected<SourceEstimate> partner = fail(ErrorCode::NotFound, "no partner");
    // Every source space in one file (MNE-Python's -stc.h5): a volume, mixed or vector estimate is drawn as its course
    const bool cortical = own->spaceSizes.empty() || analyze_is_cortical_pair(*own);
    if (!own->spaceSizes.empty() && cortical) {
        // Both hemispheres in one file: the one with the peak is shown
        std::array<SourceEstimate, 2> halves = analyze_split_hemispheres(*own);
        const double left = halves[0].data.size() > 0 ? halves[0].data.cwiseAbs().maxCoeff() : 0.0;
        const double right = halves[1].data.size() > 0 ? halves[1].data.cwiseAbs().maxCoeff() : 0.0;
        hemi = right > left ? 1 : 0;
        own = std::move(halves.at(static_cast<std::size_t>(hemi)));
        partner = std::move(halves.at(static_cast<std::size_t>(1 - hemi)));
    }
    // MNE-Python's automatic limits come from both hemispheres, so they colour each the same
    std::vector<const SourceEstimate*> both{&*own};
    if (partner) {
        both.push_back(&*partner);
    } else if (const std::filesystem::path other = analyze_stc_partner(item.path); !other.empty()) {
        std::error_code error;
        if (std::filesystem::exists(other, error)) {
            partner = SourceEstimate::read(other);
            if (partner && partner->data.cols() == own->data.cols()) {
                both.push_back(&*partner);
            }
        }
    }
    std::vector<double> values;
    Eigen::Index peakTime = 0;
    double peak = -1.0;
    for (const SourceEstimate* estimate : both) {
        for (Eigen::Index t = 0; t < estimate->data.cols(); ++t) {
            for (Eigen::Index s = 0; s < estimate->data.rows(); ++s) {
                values.push_back(estimate->data(s, t));
                if (std::abs(values.back()) > peak) {
                    peak = std::abs(values.back());
                    peakTime = t;
                }
            }
        }
    }
    if (values.empty()) {
        return fail(ErrorCode::Format, "{} has no values", utf8_from_path(item.path.filename()));
    }
    // The colours of MNE-Python's stc.plot(): a signed estimate two-sided ("mne"), magnitudes one-sided ("hot")
    const std::string colormap(auto_source_colormap(std::ranges::any_of(values, [](double v) { return v < 0.0; })));
    const SourceColorLimits limits = auto_source_color_limits(values, is_two_sided_colormap(colormap));
    const double peakMs = own->times.size() > peakTime ? static_cast<double>(own->times[peakTime]) * 1000.0 : 0.0;
    const std::string hemisphere = hemi == 0 ? "lh" : "rh";

    const char* subjects = std::getenv("SUBJECTS_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
    std::optional<AnalyzeSubjectFolder> subject = analyze_subject_beside(item.path, subjects != nullptr ? path_from_utf8(subjects) : std::filesystem::path());
    // An estimate morphed to another subject names it first, as MNE-Python's examples do ("fsaverage_audvis-meg-lh.stc")
    if (subject) {
        const std::string name = utf8_from_path(item.path.filename());
        const std::size_t end = name.find_first_of("_-");
        if (end != std::string::npos && name.substr(0, end) != subject->subject) {
            if (std::optional<AnalyzeSubjectFolder> named = analyze_subject_folder(subject->subjects_dir / path_from_utf8(name.substr(0, end)))) {
                subject = std::move(named);
            }
        }
    }
    const FreeSurferSurface surface = subject ? FreeSurferSurface(subject->subject, hemi, "inflated", subject->subjects_dir) : FreeSurferSurface();
    const auto largest = std::ranges::max_element(own->vertices);
    // The estimate's sources must be vertices of the surface it is drawn on, else it is drawn nowhere rather than wrong
    const bool fits = cortical && surface.rr().rows() > 0 && (largest == own->vertices.end() || static_cast<Eigen::Index>(largest->value()) < surface.rr().rows());
    if (!fits) {
        // Without the cortex: the course of the strongest source over time
        // Why the cortex is not drawn, in words: no surface estimate, no subject beside it, or one whose cortex
        // has fewer vertices than the estimate's (an estimate of another subject)
        const std::string why = !cortical ? std::string("no surface estimate") : (!subject ? std::string("no subject beside it") : std::format("vertices beyond {}'s cortex", subject->subject));
        Canvas canvas = canvas_of(width, height, std::format("{} \xC2\xB7 {} \xC2\xB7 peak {:.0f} ms", cortical ? hemisphere : std::string("all sources"), why, peakMs));
        Band band{"max", Color{60, 60, 60, 255}, {}};
        band.traces.push_back(own->data.cwiseAbs().colwise().maxCoeff());
        draw_bands(canvas, Rect{2.0, 2.0, static_cast<double>(width) - 4.0, static_cast<double>(height) - 16.0}, {band}, std::nullopt, 1.0);
        return raster_of(canvas);
    }
    auto brain = std::make_shared<BrainSurface>();
    brain->fromSurface(surface);
    brain->setHemi(hemi);
    brain->setTissueType(BrainSurface::TissueBrain);
    SourceEstimateOverlay overlay;
    overlay.setStcData(*own, hemi);
    overlay.setColormap(colormap);
    overlay.setThresholds(static_cast<float>(limits.lower), static_cast<float>(limits.middle), static_cast<float>(limits.upper));
    overlay.computeInterpolationMatrix(brain.get(), hemi);
    overlay.applyToSurface(brain.get(), static_cast<int>(peakTime));
    BrainSnapshot snapshot;
    snapshot.set_surface(hemisphere + "_inflated", brain);
    snapshot.view().surfaceType = "inflated";
    snapshot.view().overlayMode = ModeSourceEstimate;
    snapshot.view().preset = static_cast<int>(hemi == 0 ? ViewPreset::Left : ViewPreset::Right);
    // Closer than the fitted distance (1.5 extents): the hemisphere fills the preview
    snapshot.view().zoom = 10.0f;
    snapshot.set_background(Color::white());
    const int brainHeight = height - 14;
    auto picture = std::make_shared<Image>(snapshot.render(width, brainHeight, kScale));
    Canvas canvas = canvas_of(width, height, std::format("{} \xC2\xB7 {} \xC2\xB7 peak {:.0f} ms", subject->subject, hemisphere, peakMs));
    canvas.draw_image(Rect{0.0, 0.0, static_cast<double>(width), static_cast<double>(brainHeight)}, std::move(picture), true);
    return raster_of(canvas);
}

/** @return The rows of the good channels of a type, as bands_of() picks them. */
std::vector<Eigen::Index> good_rows(const Info& info, std::string_view type, Eigen::Index rows)
{
    std::vector<Eigen::Index> picked;
    for (std::int32_t row = 0; row < static_cast<std::int32_t>(info.chs.size()) && row < rows; ++row) {
        if (info.channel_type(row) == type && std::ranges::find(info.bads, info.chs[static_cast<std::size_t>(row)].ch_name) == info.bads.end()) {
            picked.push_back(row);
        }
    }
    return picked;
}

/**
 * A preview of a spectrum: the power of each channel in dB over frequency, a band per channel type, as
 * Spectrum.plot draws it (the mean over the epochs of an EpochsSpectrum).
 */
Expected<RasterImage> spectrum_preview(const InspectLibraryItem& item, int width, int height)
{
    Expected<SpectrumOrEpochs> spectrum = read_spectrum(item.path);
    if (!spectrum) {
        return std::unexpected(spectrum.error());
    }
    Eigen::MatrixXd psd;
    Eigen::RowVectorXd freqs;
    std::shared_ptr<const Info> info;
    std::string what;
    if (const auto* single = std::get_if<Spectrum>(&*spectrum)) {
        psd = single->matPsd;
        freqs = single->vecFreqs;
        info = single->info;
        what = std::format("{} of {}", single->method, single->instType);
    } else if (const auto* epochs = std::get_if<EpochsSpectrum>(&*spectrum); epochs != nullptr && !epochs->epochPsd.empty()) {
        psd = Eigen::MatrixXd::Zero(epochs->epochPsd.front().rows(), epochs->epochPsd.front().cols());
        for (const Eigen::MatrixXd& epoch : epochs->epochPsd) {
            psd += epoch;
        }
        psd /= static_cast<double>(epochs->epochPsd.size());
        freqs = epochs->vecFreqs;
        info = epochs->info;
        what = std::format("{} of {} epochs", epochs->method, epochs->epochPsd.size());
    }
    if (!info || psd.cols() < 2 || freqs.size() != psd.cols()) {
        return fail(ErrorCode::Format, "{} has no channels to draw", utf8_from_path(item.path.filename()));
    }
    std::vector<Band> bands;
    for (const auto& [type, color] : kTypeColors) {
        Band band{std::string(type), color, {}};
        for (const Eigen::Index row : good_rows(*info, type, psd.rows())) {
            band.traces.emplace_back((10.0 * psd.row(row).array().max(1e-300).log10()).matrix());
        }
        if (band.traces.empty()) {
            continue;
        }
        // The levels of the channels of a type stay apart: the band's mean is its middle
        double mean = 0.0;
        for (const Eigen::RowVectorXd& trace : band.traces) {
            mean += trace.mean();
        }
        mean /= static_cast<double>(band.traces.size());
        for (Eigen::RowVectorXd& trace : band.traces) {
            trace.array() -= mean;
        }
        bands.push_back(std::move(band));
        if (bands.size() == 3) {
            break;
        }
    }
    if (bands.empty()) {
        return fail(ErrorCode::NotFound, "{} has no good channel to draw", utf8_from_path(item.path.filename()));
    }
    Canvas canvas = canvas_of(width, height, std::format("{} \xC2\xB7 {:.3g}\xE2\x80\x93{:.3g} Hz \xC2\xB7 dB", what, freqs(0), freqs(freqs.size() - 1)));
    draw_bands(canvas, Rect{2.0, 2.0, static_cast<double>(width) - 4.0, static_cast<double>(height) - 16.0}, bands, std::nullopt, 1.0);
    return raster_of(canvas);
}

/**
 * A preview of time-frequency power: the mean power of the good channels of the first type in dB, frequency up and
 * time to the right, in MNE-Python's colours of AverageTFR.plot (RdBu_r); the mean over the epochs of an EpochsTFR.
 */
Expected<RasterImage> tfr_preview(const InspectLibraryItem& item, int width, int height)
{
    Expected<std::vector<TFR>> tfrs = read_tfrs(item.path);
    if (!tfrs) {
        return std::unexpected(tfrs.error());
    }
    if (tfrs->empty()) {
        return fail(ErrorCode::Format, "{} holds no TFR", utf8_from_path(item.path.filename()));
    }
    const AverageTFR tfr = std::holds_alternative<AverageTFR>(tfrs->front()) ? std::get<AverageTFR>(tfrs->front()) : std::get<EpochsTFR>(tfrs->front()).average();
    if (!tfr.info || tfr.tfrData.empty() || tfr.vecFreqs.size() == 0 || tfr.vecTimes.size() == 0) {
        return fail(ErrorCode::Format, "{} has no channels to draw", utf8_from_path(item.path.filename()));
    }
    std::string type;
    std::vector<Eigen::Index> rows;
    for (const auto& [name, color] : kTypeColors) {
        rows = good_rows(*tfr.info, name, std::ssize(tfr.tfrData));
        if (!rows.empty()) {
            type = name;
            break;
        }
    }
    if (rows.empty()) {
        return fail(ErrorCode::NotFound, "{} has no good channel to draw", utf8_from_path(item.path.filename()));
    }
    Eigen::MatrixXd power = Eigen::MatrixXd::Zero(tfr.vecFreqs.size(), tfr.vecTimes.size());
    for (const Eigen::Index row : rows) {
        power += tfr.tfrData[static_cast<std::size_t>(row)];
    }
    const Eigen::MatrixXd decibels = 10.0 * (power / static_cast<double>(rows.size())).array().max(1e-300).log10();
    const std::vector<double> values(decibels.data(), decibels.data() + decibels.size());
    const double low = quantile(values, 0.02);
    const double high = quantile(values, 0.98);
    auto image = std::make_shared<Image>(Image::transparent(static_cast<int>(decibels.cols()), static_cast<int>(decibels.rows())));
    for (Eigen::Index f = 0; f < decibels.rows(); ++f) {
        for (Eigen::Index t = 0; t < decibels.cols(); ++t) {
            const double position = high > low ? std::clamp((decibels(f, t) - low) / (high - low), 0.0, 1.0) : 0.5;
            image->set_pixel(static_cast<int>(t), static_cast<int>(decibels.rows() - 1 - f), map_color(Colormap::RdBuR, position));
        }
    }
    const std::string caption = std::format("{} \xC2\xB7 {}{:.3g}\xE2\x80\x93{:.3g} Hz \xC2\xB7 {:.0f}\xE2\x80\x93{:.0f} ms", label_of(type), tfr.comment.empty() ? std::string() : tfr.comment + " \xC2\xB7 ",
                                            tfr.vecFreqs(0), tfr.vecFreqs(tfr.vecFreqs.size() - 1), tfr.vecTimes(0) * 1000.0, tfr.vecTimes(tfr.vecTimes.size() - 1) * 1000.0);
    Canvas canvas = canvas_of(width, height, caption);
    // A few frequencies or times are drawn as the bins they are, not blended into structure that is not there
    const bool smooth = decibels.rows() > 32 && decibels.cols() > 32;
    canvas.draw_image(Rect{2.0, 2.0, static_cast<double>(width) - 4.0, static_cast<double>(height) - 16.0}, std::move(image), smooth);
    return raster_of(canvas);
}

/** A preview of an MRI volume: its three slices through the centre. */
Expected<RasterImage> mri_preview(const InspectLibraryItem& item, int width, int height)
{
    auto volume = std::make_shared<MRIVolume>();
    if (!volume->read(utf8_from_path(item.path)) || !volume->isValid()) {
        return fail(ErrorCode::Format, "cannot read the MRI volume {}", utf8_from_path(item.path.filename()));
    }
    const AnalyzeMriPlanes planes(volume);
    const int side = std::min(width / 3, height - 14);
    Canvas canvas = canvas_of(width, height, "axial \xC2\xB7 coronal \xC2\xB7 sagittal");
    canvas.fill_rect(Rect{0.0, 0.0, static_cast<double>(width), static_cast<double>(height - 14)}, Brush::solid(Color::black()));
    const std::array<AnalyzeMriPlanes::Plane, 3> order{AnalyzeMriPlanes::Plane::Axial, AnalyzeMriPlanes::Plane::Coronal, AnalyzeMriPlanes::Plane::Sagittal};
    const double gap = (static_cast<double>(width) - 3.0 * side) / 4.0;
    for (std::size_t p = 0; p < order.size(); ++p) {
        const AnalyzeMriPlanes::Slice slice = planes.sample(order[p], Eigen::Vector3d::Zero(), static_cast<int>(side * kScale));
        auto image = std::make_shared<Image>(Image::transparent(slice.size, slice.size));
        for (int y = 0; y < slice.size; ++y) {
            for (int x = 0; x < slice.size; ++x) {
                const std::uint8_t grey = slice.grey[static_cast<std::size_t>(y) * static_cast<std::size_t>(slice.size) + static_cast<std::size_t>(x)];
                image->set_pixel(x, y, Color{grey, grey, grey, 255});
            }
        }
        const double x = gap + static_cast<double>(p) * (side + gap);
        canvas.draw_image(Rect{x, (static_cast<double>(height - 14) - side) / 2.0, static_cast<double>(side), static_cast<double>(side)}, std::move(image), true);
    }
    return raster_of(canvas);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

bool mne::inspect_has_preview(AnalyzeFileKind kind) noexcept
{
    return kind == AnalyzeFileKind::Raw || kind == AnalyzeFileKind::Evoked || kind == AnalyzeFileKind::SourceEstimate || kind == AnalyzeFileKind::MriVolume ||
        kind == AnalyzeFileKind::Spectrum || kind == AnalyzeFileKind::TimeFrequency;
}

//=============================================================================================================

Expected<RasterImage> mne::inspect_render_preview(const InspectLibraryItem& item, int width, int height)
{
    switch (item.kind) {
        case AnalyzeFileKind::Raw:
            return raw_preview(item, width, height);
        case AnalyzeFileKind::Evoked:
            return evoked_preview(item, width, height);
        case AnalyzeFileKind::SourceEstimate:
            return estimate_preview(item, width, height);
        case AnalyzeFileKind::MriVolume:
            return mri_preview(item, width, height);
        case AnalyzeFileKind::Spectrum:
            return spectrum_preview(item, width, height);
        case AnalyzeFileKind::TimeFrequency:
            return tfr_preview(item, width, height);
        default:
            break;
    }
    return fail(ErrorCode::Unsupported, "no preview of {} ({})", utf8_from_path(item.path.filename()), analyze_file_kind_label(item.kind));
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

InspectPreviewCache::InspectPreviewCache(std::filesystem::path folder)
: m_folder(std::move(folder))
{
}

//=============================================================================================================

std::filesystem::path InspectPreviewCache::folder_of(const std::filesystem::path& root)
{
    return user_cache_dir() / "mne_inspect" / "previews" / inspect_key_of(root);
}

//=============================================================================================================

std::filesystem::path InspectPreviewCache::file_of(const InspectLibraryItem& item) const
{
    // The bad channels are left out of the drawing: a change of them (in channels.tsv) draws it again
    const std::string key = std::format("{}|{}|{}|{}|{}", utf8_from_path(item.path), item.size, item.modified, join(item.info.bads, ","), kVersion);
    return m_folder / (hash_of(key, 16) + ".png");
}

//=============================================================================================================

std::size_t InspectPreviewCache::prune(const std::vector<InspectLibraryItem>& items) const
{
    std::set<std::filesystem::path> keep;
    for (const InspectLibraryItem& item : items) {
        keep.insert(file_of(item).filename());
    }
    std::size_t removed = 0;
    std::error_code error;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(m_folder, error)) {
        std::error_code removing;
        if (entry.path().extension() == ".png" && !keep.contains(entry.path().filename()) && std::filesystem::remove(entry.path(), removing)) {
            ++removed;
        }
    }
    return removed;
}

//=============================================================================================================

InspectPreviews::InspectPreviews(std::size_t threads)
{
    for (std::size_t i = 0; i < std::max<std::size_t>(threads, 1); ++i) {
        m_workers.emplace_back([this](const std::stop_token& stop) { work(stop); });
    }
}

//=============================================================================================================

InspectPreviews::~InspectPreviews()
{
    clear();
    for (std::jthread& worker : m_workers) {
        worker.request_stop();
    }
    m_changed.notify_all();
    m_workers.clear();
}

//=============================================================================================================

void InspectPreviews::set_listener(Listener listener)
{
    const std::scoped_lock lock(m_mutex);
    m_listener = std::move(listener);
}

//=============================================================================================================

void InspectPreviews::request(const InspectLibraryItem& item, const InspectPreviewCache& cache)
{
    {
        const std::scoped_lock lock(m_mutex);
        if (!m_busy.emplace(item.id, item.path).second) {
            return;
        }
        m_queue.push_back(Task{item, cache});
    }
    m_changed.notify_one();
}

//=============================================================================================================

void InspectPreviews::clear()
{
    const std::scoped_lock lock(m_mutex);
    for (const Task& task : m_queue) {
        m_busy.erase({task.item.id, task.item.path});
    }
    m_queue.clear();
    m_changed.notify_all();
}

//=============================================================================================================

bool InspectPreviews::wait_idle(std::chrono::milliseconds timeout)
{
    std::unique_lock lock(m_mutex);
    return m_changed.wait_for(lock, timeout, [this]() { return m_busy.empty(); });
}

//=============================================================================================================

std::size_t InspectPreviews::take_back(const std::vector<std::string>& ids)
{
    const std::scoped_lock lock(m_mutex);
    const std::size_t before = m_queue.size();
    std::erase_if(m_queue, [this, &ids](const Task& task) {
        const bool taken = std::ranges::find(ids, task.item.id) != ids.end();
        if (taken) {
            m_busy.erase({task.item.id, task.item.path});
        }
        return taken;
    });
    m_changed.notify_all();
    return before - m_queue.size();
}

//=============================================================================================================

bool InspectPreviews::wait_for(const std::vector<std::string>& ids, std::chrono::milliseconds timeout)
{
    std::unique_lock lock(m_mutex);
    return m_changed.wait_for(lock, timeout, [this, &ids]() {
        return std::ranges::none_of(ids, [this](const std::string& id) {
            const auto first = m_busy.lower_bound({id, {}});
            return first != m_busy.end() && first->first == id;
        });
    });
}

//=============================================================================================================

std::size_t InspectPreviews::pending() const
{
    const std::scoped_lock lock(m_mutex);
    return m_busy.size();
}

//=============================================================================================================

std::vector<std::thread::id> InspectPreviews::worker_ids() const
{
    std::vector<std::thread::id> ids;
    for (const std::jthread& worker : m_workers) {
        ids.push_back(worker.get_id());
    }
    return ids;
}

//=============================================================================================================

InspectPreviewOutcome InspectPreviews::make(const InspectLibraryItem& item, const InspectPreviewCache& cache)
{
    const auto started = std::chrono::steady_clock::now();
    InspectPreview preview;
    preview.id = item.id;
    preview.source = item.path;
    const auto done = [&preview, &started](std::string error = {}) {
        preview.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        preview.error = std::move(error);
        if (!preview.error.empty()) {
            preview.file.clear();
        }
        return preview;
    };
    preview.file = cache.file_of(item);
    std::error_code error;
    if (std::filesystem::exists(preview.file, error)) {
        preview.cached = true;
        return done();
    }
    Expected<RasterImage> image = inspect_render_preview(item);
    if (!image) {
        return done(image.error().what());
    }
    std::filesystem::create_directories(cache.folder(), error);
    // Written beside and renamed, so a reader never sees half a file; each writer its own, as two may draw one file
    static std::atomic<unsigned> written{0};
    const std::filesystem::path partial = preview.file.parent_path() / std::format("{}.{}.partial", utf8_from_path(preview.file.filename()), written.fetch_add(1));
    if (Expected<void> saved = image->save_png(partial, {PNGText{"Description", item.id}}); !saved) {
        return done(saved.error().what());
    }
    std::filesystem::rename(partial, preview.file, error);
    if (error) {
        std::filesystem::remove(partial, error);
        return done(std::format("cannot store the preview of {} in {}", item.id, utf8_from_path(cache.folder())));
    }
    return done();
}

//=============================================================================================================

void InspectPreviews::work(const std::stop_token& stop)
{
    while (true) {
        Task task;
        {
            std::unique_lock lock(m_mutex);
            if (!m_changed.wait(lock, stop, [this]() { return !m_queue.empty(); })) {
                return;
            }
            task = std::move(m_queue.front());
            m_queue.pop_front();
        }
        const InspectPreviewOutcome outcome = make(task.item, task.cache);
        Listener listener;
        {
            const std::scoped_lock lock(m_mutex);
            listener = m_listener;
        }
        if (listener) {
            listener(task.item.id, outcome);
        }
        {
            const std::scoped_lock lock(m_mutex);
            m_busy.erase({task.item.id, task.item.path});
        }
        m_changed.notify_all();
    }
}
