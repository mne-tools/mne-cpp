//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fwd_anatomy_setup.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The anatomy step of the cookbook on the subject sample against MNE-Python (data/anatomy_oracle.json):
 *           setup_source_space() (oct6, ico4 with patches), make_bem_model() and make_bem_solution() (ico4, one and
 *           three layers), make_head_surface(); the octahedron tessellation and the surface Dijkstra in closed form.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/fwd/bem/bem_model_setup.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/fwd/source_space/source_space_setup.h>
#include <mne/fwd/source_space/source_spaces.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

std::filesystem::path subjects_dir()
{
    return resource_path("data") / "MNE-sample-data" / "subjects";
}

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

bool near(double a, double b, double relative)
{
    return std::abs(a - b) <= relative * std::max(1.0, std::abs(b));
}

bool near_abs(double a, double b, double tolerance)
{
    return std::abs(a - b) <= tolerance;
}

/** @return The SHA-256 of integers as little-endian int32, in hex, as the oracle computes it. */
std::string sha(const std::vector<std::int32_t>& values)
{
    SHA256 hash;
    for (const std::int32_t value : values) {
        const auto bits = static_cast<std::uint32_t>(value);
        const std::array<std::byte, 4> bytes = {std::byte(bits & 0xFFU), std::byte((bits >> 8U) & 0xFFU), std::byte((bits >> 16U) & 0xFFU),
                                                std::byte((bits >> 24U) & 0xFFU)};
        hash.update(bytes);
    }
    std::string hex;
    for (const std::byte b : hash.digest()) {
        hex += std::format("{:02x}", std::to_integer<unsigned>(b));
    }
    return hex;
}

std::vector<std::int32_t> rows(const Eigen::MatrixX3i& matrix)
{
    std::vector<std::int32_t> values;
    for (Eigen::Index r = 0; r < matrix.rows(); ++r) {
        for (int c = 0; c < 3; ++c) {
            values.push_back(matrix(r, c));
        }
    }
    return values;
}

/** Compares sums and extremes of float values with the oracle's. */
template<typename Matrix>
bool stats_match(const Matrix& values, const JSONObject& want, double relative, double absolute)
{
    const Eigen::MatrixXd v = values.template cast<double>();
    return near_abs(v.sum(), want["sum"].to_double(), absolute + relative * std::abs(want["sum"].to_double())) &&
        near_abs(v.cwiseAbs().sum(), want["abs_sum"].to_double(), absolute + relative * std::abs(want["abs_sum"].to_double())) &&
        near_abs(v.maxCoeff(), want["max"].to_double(), absolute) && near_abs(v.minCoeff(), want["min"].to_double(), absolute);
}

double seconds_since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

//=============================================================================================================

void test_closed_forms()
{
    // The octahedron and its subdivisions: 4^grade + 2 unit vertices, 8 * 4^(grade - 1) triangles, Euler V - E + F = 2
    for (int grade = 1; grade <= 4; ++grade) {
        Eigen::MatrixX3d rr;
        Eigen::MatrixX3i tris;
        tessellate_octahedron(grade, rr, tris);
        CHECK(rr.rows() == (1 << (2 * grade)) + 2);
        CHECK(tris.rows() == 8 * (1 << (2 * (grade - 1))));
        CHECK((rr.rowwise().norm().array() - 1.0).abs().maxCoeff() < 1e-12);
        CHECK(rr.rows() - 3 * tris.rows() / 2 + tris.rows() == 2);
        // Every triangle counter-clockwise from outside
        bool outward = true;
        for (Eigen::Index t = 0; t < tris.rows(); ++t) {
            const Eigen::Vector3d a = rr.row(tris(t, 0));
            const Eigen::Vector3d b = rr.row(tris(t, 1));
            const Eigen::Vector3d c = rr.row(tris(t, 2));
            outward = outward && (b - a).cross(c - a).dot(a + b + c) > 0.0;
        }
        CHECK(outward);
    }
    Eigen::MatrixX3d rr;
    Eigen::MatrixX3i tris;
    tessellate_octahedron(1, rr, tris);
    // Numbered in the order of the corners of the reversed first triangle (y+, z+, x+), as MNE-Python numbers them
    CHECK(rr.row(0) == Eigen::RowVector3d(0, 1, 0) && rr.row(1) == Eigen::RowVector3d(0, 0, 1) && rr.row(2) == Eigen::RowVector3d(1, 0, 0));
    CHECK(tris.row(0) == Eigen::RowVector3i(0, 1, 2));

    // Dijkstra on a strip of two triangles: 0 - 1 - 2 in a row 1 apart, 3 above 1
    Eigen::MatrixX3d strip(4, 3);
    strip << 0, 0, 0, 1, 0, 0, 2, 0, 0, 1, 1, 0;
    Eigen::MatrixX3i stripTris(2, 3);
    stripTris << 0, 1, 3, 1, 2, 3;
    Eigen::VectorXi nearest;
    Eigen::VectorXd dist;
    nearest_sources_on_surface(strip, stripTris, {0, 2}, nearest, dist);
    CHECK(nearest[0] == 0 && nearest[2] == 2 && near_abs(dist[1], 1.0, 1e-12) && near_abs(dist[3], std::sqrt(2.0), 1e-12));
    nearest_sources_on_surface(strip, stripTris, {3}, nearest, dist);
    CHECK((nearest.array() == 3).all() && near_abs(dist[0], std::sqrt(2.0), 1e-12) && near_abs(dist[1], 1.0, 1e-12));

    // The normals of a closed tetrahedron point outwards
    Eigen::MatrixX3d tet(4, 3);
    tet << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
    Eigen::MatrixX3i tetTris(4, 3);
    tetTris << 0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3;
    const Eigen::MatrixX3d nn = surface_vertex_normals(tet, tetTris);
    CHECK((nn.rowwise().norm().array() - 1.0).abs().maxCoeff() < 1e-12);
    CHECK(nn.row(0).sum() < 0.0 && nn(1, 0) > 0.0 && nn(2, 1) > 0.0 && nn(3, 2) > 0.0);

    // Spacings
    CHECK(SourceSpacing::parse("oct6") && SourceSpacing::parse("oct6")->sources_per_hemisphere() == 4098);
    CHECK(SourceSpacing::parse("ico4") && SourceSpacing::parse("ico4")->sources_per_hemisphere() == 2562 && SourceSpacing::parse("ico4")->name() == "ico4");
    CHECK(SourceSpacing::parse("all") && SourceSpacing::parse("all")->name() == "all");
    CHECK(!SourceSpacing::parse("oct0") && !SourceSpacing::parse("ico8") && !SourceSpacing::parse("oct") && !SourceSpacing::parse("cube5"));
    CHECK(SourceSpacing::parse("tri3").error().code == ErrorCode::InvalidArgument);
}

//=============================================================================================================

void test_source_spaces(const JSONObject& oracle)
{
    const JSONArray spaces = oracle["source_spaces"].to_array();
    for (std::size_t s = 0; s < spaces.size(); ++s) {
        const JSONObject want = spaces.at(s).to_object(JSONObject());
        SourceSpaceSetup setup;
        setup.spacing = *SourceSpacing::parse(want["spacing"].to_std_string());
        double reported = -1.0;
        setup.progress = [&reported](double fraction, std::string_view) {
            reported = fraction;
            return true;
        };
        const auto start = std::chrono::steady_clock::now();
        const Expected<SourceSpaces> src = setup_source_space(subjects_dir(), "sample", setup);
        std::printf("setup_source_space(%s): %.1f s\n", setup.spacing.name().c_str(), seconds_since(start));
        CHECK(src.has_value() && src->size() == 2 && reported == 1.0);
        if (!src || src->size() != 2) {
            continue;
        }
        const JSONArray hemis = want["hemispheres"].to_array();
        for (std::int32_t h = 0; h < 2; ++h) {
            const JSONObject expect = hemis.at(static_cast<std::size_t>(h)).to_object(JSONObject());
            const SourceSpaceHemisphere* hemi = src->hemisphereAt(h);
            CHECK(hemi != nullptr);
            if (!hemi) {
                continue;
            }
            CHECK(hemi->id == expect["id"].to_integer() && hemi->np == expect["np"].to_integer() && hemi->ntri == expect["ntri"].to_integer());
            CHECK(hemi->nuse == expect["nuse"].to_integer() && hemi->nuse_tri == expect["nuse_tri"].to_integer());
            const JSONArray vertno = expect["vertno"].to_array();
            std::size_t sameVertno = 0;
            for (std::size_t i = 0; i < vertno.size() && i < hemi->vertno.size(); ++i) {
                sameVertno += hemi->vertno[i].value() == vertno.at(i).to_integer() ? 1U : 0U;
            }
            std::printf("  %s %s: %zu / %zu sources equal\n", setup.spacing.name().c_str(), h == 0 ? "lh" : "rh", sameVertno, vertno.size());
            CHECK(sameVertno == vertno.size() && hemi->vertno.size() == vertno.size());
            CHECK(sha(rows(hemi->use_itris)) == expect["use_tris_sha256"].to_std_string());
            CHECK(stats_match(hemi->rr, expect["rr"].to_object(JSONObject()), 1e-6, 1e-7));
            CHECK(stats_match(hemi->nn, expect["nn"].to_object(JSONObject()), 1e-5, 1e-6));

            const Eigen::VectorXi nearest = hemi->nearestVertIdx();
            const std::vector<std::int32_t> nearestValues(nearest.data(), nearest.data() + nearest.size());
            const JSONObject wantNearest = expect["nearest_dist"].to_object(JSONObject());
            std::printf("  nearest sha %s, dist sum %.9g (MNE-Python %.9g)\n", sha(nearestValues) == expect["nearest_sha256"].to_std_string() ? "equal" : "DIFFERS",
                        hemi->nearestDistVec().sum(), wantNearest["sum"].to_double());
            CHECK(sha(nearestValues) == expect["nearest_sha256"].to_std_string());
            CHECK(stats_match(hemi->nearestDistVec(), wantNearest, 1e-6, 1e-8));

            std::vector<std::int32_t> sizes;
            int largest = 0;
            for (const Eigen::VectorXi& patch : hemi->pinfo) {
                sizes.push_back(static_cast<std::int32_t>(patch.size()));
                largest = std::max(largest, static_cast<int>(patch.size()));
            }
            CHECK(std::ssize(hemi->pinfo) == expect["pinfo_count"].to_integer() && largest == expect["pinfo_largest"].to_integer());
            CHECK(sha(sizes) == expect["pinfo_sizes_sha256"].to_std_string());
            const std::vector<std::int32_t> patchInds(hemi->patch_inds.data(), hemi->patch_inds.data() + hemi->patch_inds.size());
            CHECK(sha(patchInds) == expect["patch_inds_sha256"].to_std_string());
        }

        // Written and read again, as mne.read_source_spaces reads it
        TemporaryDirectory dir("anatomy-src");
        const std::filesystem::path file = dir.path() / ("sample-" + setup.spacing.name() + "-src.fif");
        CHECK(src->write(file).has_value());
        const Expected<SourceSpaces> again = SourceSpaces::read(file, false);
        CHECK(again && again->size() == 2 && again->get_vertno() == src->get_vertno());
    }

    // Cancelled at the first report
    SourceSpaceSetup cancelled;
    cancelled.progress = [](double, std::string_view) {
        return false;
    };
    const Expected<SourceSpaces> none = setup_source_space(subjects_dir(), "sample", cancelled);
    CHECK(!none && none.error().code == ErrorCode::Cancelled);
    CHECK(!setup_source_space(subjects_dir(), "no-such-subject") && setup_source_space(subjects_dir(), "no-such-subject").error().code == ErrorCode::NotFound);
}

//=============================================================================================================

void test_bem(const JSONObject& oracle)
{
    const JSONArray models = oracle["bem"].to_array();
    for (std::size_t m = 0; m < models.size(); ++m) {
        const JSONObject want = models.at(m).to_object(JSONObject());
        BEMModelSetup setup;
        setup.ico = static_cast<int>(want["ico"].to_integer());
        setup.conductivity.clear();
        const JSONArray conductivity = want["conductivity"].to_array();
        for (std::size_t i = 0; i < conductivity.size(); ++i) {
            setup.conductivity.push_back(static_cast<float>(conductivity.at(i).to_double()));
        }
        const Expected<BEMModel> model = make_bem_model(subjects_dir(), "sample", setup);
        CHECK(model.has_value());
        if (!model) {
            std::fprintf(stderr, "make_bem_model: %s\n", model.error().what());
            continue;
        }
        const JSONArray surfaces = want["surfaces"].to_array();
        CHECK(model->surfaces.size() == surfaces.size() && model->thicknesses.size() + 1 == surfaces.size());
        for (std::size_t i = 0; i < surfaces.size() && i < model->surfaces.size(); ++i) {
            const JSONObject expect = surfaces.at(i).to_object(JSONObject());
            const BEMSurface& surface = model->surfaces[i];
            CHECK(surface.id == expect["id"].to_integer() && near(surface.sigma, expect["sigma"].to_double(), 1e-6));
            CHECK(surface.np == expect["np"].to_integer() && surface.ntri == expect["ntri"].to_integer() && surface.coord_frame == expect["coord_frame"].to_integer());
            CHECK(sha(rows(surface.itris)) == expect["tris_sha256"].to_std_string());
            CHECK(stats_match(surface.rr, expect["rr"].to_object(JSONObject()), 1e-6, 1e-7));
            CHECK(stats_match(surface.nn, expect["nn"].to_object(JSONObject()), 1e-5, 1e-6));
        }
        for (const double thickness : model->thicknesses) {
            CHECK(thickness > 0.001 && thickness < 0.02);
        }

        TemporaryDirectory dir("anatomy-bem");
        const std::filesystem::path file = dir.path() / bem_model_file_name("sample", model->surfaces);
        CHECK(file.filename().string() == (surfaces.size() == 3 ? "sample-5120-5120-5120-bem.fif" : "sample-5120-bem.fif"));
        CHECK(model->surfaces.write(file).has_value());
        // Told how far it is while it computes the coefficients and inverts their matrix, in order
        std::vector<double> told;
        const auto start = std::chrono::steady_clock::now();
        const Expected<std::unique_ptr<ConductorModel>> solved = make_bem_solution(file, [&told](double fraction, std::string_view) {
            told.push_back(fraction);
            return true;
        });
        std::printf("make_bem_solution(%zu layers): %.1f s, %zu progress reports\n", surfaces.size(), seconds_since(start), told.size());
        CHECK(solved.has_value() && *solved);
        if (!solved || !*solved) {
            continue;
        }
        CHECK(told.size() > 10 && std::ranges::is_sorted(told) && told.back() == 1.0);
        CHECK(std::ranges::count_if(told, [](double fraction) { return fraction > 0.1 && fraction < 0.7; }) > 5);
        // Cancelled while it computes the coefficients, it stops there (a cancelled job of MNE Analyze)
        double stoppedAt = 0.0;
        const Expected<std::unique_ptr<ConductorModel>> stopped = make_bem_solution(file, [&stoppedAt](double fraction, std::string_view) {
            stoppedAt = fraction;
            return fraction < 0.2;
        });
        CHECK(!stopped && stopped.error().code == ErrorCode::Cancelled && stoppedAt >= 0.2 && stoppedAt < 0.3);
        const Eigen::MatrixXd sol = (*solved)->solution.cast<double>();
        const JSONObject expect = want["solution"].to_object(JSONObject());
        CHECK(sol.rows() == expect["nsol"].to_integer() && sol.cols() == expect["nsol"].to_integer());
        if (sol.rows() != expect["nsol"].to_integer()) {
            continue;
        }
        const double frobenius = sol.norm();
        std::printf("  Frobenius norm %.9g (MNE-Python %.9g)\n", frobenius, expect["frobenius"].to_double());
        CHECK(near(frobenius, expect["frobenius"].to_double(), 1e-4));
        double worstEntry = 0.0;
        const JSONArray entries = expect["entries"].to_array();
        for (std::size_t e = 0; e < entries.size(); ++e) {
            const JSONArray entry = entries.at(e).to_array();
            const double value = sol(entry.at(0).to_integer(), entry.at(1).to_integer());
            worstEntry = std::max(worstEntry, std::abs(value - entry.at(2).to_double()));
        }
        const double scale = sol.cwiseAbs().maxCoeff();
        std::printf("  largest entry difference %.3g of the largest entry %.3g\n", worstEntry, scale);
        CHECK(worstEntry <= 1e-4 * scale);
        Eigen::VectorXd x(sol.cols());
        for (Eigen::Index i = 0; i < x.size(); ++i) {
            x[i] = std::cos(0.37 * static_cast<double>(i));
        }
        const Eigen::VectorXd y = sol * x;
        const JSONArray product = expect["product"].to_array();
        const auto step = static_cast<Eigen::Index>(expect["product_step"].to_integer());
        double worstProduct = 0.0;
        double largestProduct = 0.0;
        for (std::size_t i = 0; i < product.size(); ++i) {
            worstProduct = std::max(worstProduct, std::abs(y[static_cast<Eigen::Index>(i) * step] - product.at(i).to_double()));
            largestProduct = std::max(largestProduct, std::abs(product.at(i).to_double()));
        }
        std::printf("  largest difference of solution @ x %.3g of %.3g\n", worstProduct, largestProduct);
        CHECK(worstProduct <= 1e-4 * largestProduct);
    }

    BEMModelSetup bad;
    bad.conductivity = {0.3f, 0.006f};
    CHECK(!make_bem_model(subjects_dir(), "sample", bad) && make_bem_model(subjects_dir(), "sample", bad).error().code == ErrorCode::InvalidArgument);
    BEMModelSetup tooFine;
    tooFine.ico = 5;
    CHECK(!make_bem_model(subjects_dir(), "sample", tooFine));
}

//=============================================================================================================

void test_head(const JSONObject& oracle)
{
    const JSONObject want = oracle["head"].to_object(JSONObject());
    const Expected<BEMSurface> head = make_head_surface(subjects_dir(), "sample");
    CHECK(head.has_value());
    if (!head) {
        return;
    }
    CHECK(head->id == want["id"].to_integer() && near(head->sigma, want["sigma"].to_double(), 1e-6));
    CHECK(head->np == want["np"].to_integer() && head->ntri == want["ntri"].to_integer());
    CHECK(sha(rows(head->itris)) == want["tris_sha256"].to_std_string());
    CHECK(stats_match(head->rr, want["rr"].to_object(JSONObject()), 1e-6, 1e-7));
    CHECK(make_head_surface(subjects_dir(), "no-such-subject").error().code == ErrorCode::NotFound);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    test_closed_forms();
    const std::filesystem::path oracleFile = std::filesystem::path(DATA_DIR) / "anatomy_oracle.json";
    const JSONDocument oracle = read_json(oracleFile);
    CHECK(oracle.is_object());
    if (oracle.is_object()) {
        test_source_spaces(oracle.object());
        test_bem(oracle.object());
        test_head(oracle.object());
    }
    if (g_failures > 0) {
        std::fprintf(stderr, "%d anatomy setup check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All anatomy setup tests passed\n");
    return 0;
}
