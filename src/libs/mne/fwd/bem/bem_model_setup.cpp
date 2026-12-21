//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bem_model_setup.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of make_bem_model(), make_bem_solution() and make_head_surface().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bem_model_setup.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/base/thread_pool.h>
#include <mne/core/constants.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/fwd/surface/mesh_surface.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <string_view>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

// A FreeSurfer surface in mm
struct Mesh
{
    Eigen::MatrixX3d rr;
    Eigen::MatrixX3i tris;
};

Expected<Mesh> read_mesh(const std::filesystem::path& path)
{
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        return fail(ErrorCode::NotFound, "cannot find the surface {}", utf8_from_path(path));
    }
    const std::unique_ptr<SourceSpace> surface = SourceSpace::load_surface_geom(path, {}, false, false);
    if (!surface || surface->np <= 0) {
        return fail(ErrorCode::Format, "cannot read the surface {}", utf8_from_path(path));
    }
    return Mesh{surface->rr.cast<double>() * 1000.0, surface->itris};
}

Expected<Mesh> read_ico(int grade)
{
    const std::filesystem::path icos = resource_path("general/surf2bem/icos.fif");
    const std::unique_ptr<MeshSurface> surface = MeshSurface::read_bem_surface(icos, 9000 + grade, false);
    if (!surface) {
        return fail(ErrorCode::NotFound, "cannot read the ico-{} surface from {}", grade, utf8_from_path(icos));
    }
    return Mesh{surface->rr.cast<double>(), surface->itris};
}

const char* surface_name(int id)
{
    switch (id) {
        case FIFFV_BEM_SURF_ID_BRAIN:
            return "inner skull";
        case FIFFV_BEM_SURF_ID_SKULL:
            return "outer skull";
        case FIFFV_BEM_SURF_ID_HEAD:
            return "outer skin";
        default:
            break;
    }
    return "unknown";
}

// Reduces a subdivided icosahedron to a lower grade, as mne.bem._ico_downsample
Expected<Mesh> ico_downsample(const Mesh& surface, int grade, int id)
{
    const auto ntri = surface.tris.rows();
    const auto bad = [&]() {
        return fail(ErrorCode::Format,
                    "cannot reduce the {} surface to ico-{}: its {} triangles are no subdivided icosahedron; reduce it to a suitable density "
                    "first and make the model without an ico grade",
                    surface_name(id), grade, ntri);
    };
    if (ntri % 20 != 0) {
        return bad();
    }
    const Eigen::Index quarter = ntri / 20;
    const int found = static_cast<int>(std::lround(std::log(static_cast<double>(quarter)) / std::log(4.0)));
    if (quarter != (Eigen::Index{1} << (2 * found))) {
        return bad();
    }
    if (grade > found) {
        return fail(ErrorCode::Format, "the {} surface is ico-{}; it cannot be made ico-{}", surface_name(id), found, grade);
    }
    auto source = read_ico(found);
    auto dest = read_ico(grade);
    if (!source || !dest) {
        return std::unexpected(!source ? source.error() : dest.error());
    }
    if (source->tris != surface.tris) {
        return fail(ErrorCode::Format, "the {} surface has the triangles of ico-{} in another order", surface_name(id), found);
    }
    Mesh result;
    result.tris = dest->tris;
    result.rr.resize(dest->rr.rows(), 3);
    for (Eigen::Index k = 0; k < dest->rr.rows(); ++k) {
        Eigen::Index nearest = 0;
        const double d = (source->rr.rowwise() - dest->rr.row(k)).rowwise().squaredNorm().minCoeff(&nearest);
        if (std::sqrt(d) > 5e-3) {
            return fail(ErrorCode::Format, "no vertex of ico-{} matches the vertex {} of ico-{}", found, k, grade);
        }
        result.rr.row(k) = surface.rr.row(nearest);
    }
    return result;
}

// The solid angle of a closed surface seen from a point: 4 pi inside, 0 outside
double solid_angle(const Mesh& surface, const Eigen::Vector3d& from)
{
    double total = 0.0;
    for (Eigen::Index t = 0; t < surface.tris.rows(); ++t) {
        const Eigen::Vector3d v1 = surface.rr.row(surface.tris(t, 0)).transpose() - from;
        const Eigen::Vector3d v2 = surface.rr.row(surface.tris(t, 1)).transpose() - from;
        const Eigen::Vector3d v3 = surface.rr.row(surface.tris(t, 2)).transpose() - from;
        const double l1 = v1.norm();
        const double l2 = v2.norm();
        const double l3 = v3.norm();
        const double num = v1.dot(v2.cross(v3));
        const double den = l1 * l2 * l3 + v1.dot(v2) * l3 + v1.dot(v3) * l2 + v2.dot(v3) * l1;
        total += 2.0 * std::atan2(num, den);
    }
    return total;
}

// The checks of mne.bem._surfaces_to_bem on one surface in mm
Expected<void> check_surface(const Mesh& surface, int id)
{
    std::vector<int> triangles(static_cast<std::size_t>(surface.rr.rows()), 0);
    for (Eigen::Index t = 0; t < surface.tris.rows(); ++t) {
        for (int corner = 0; corner < 3; ++corner) {
            ++triangles[static_cast<std::size_t>(surface.tris(t, corner))];
        }
    }
    const auto fewer = std::ranges::count_if(triangles, [](int n) { return n < 3; });
    if (fewer > 0) {
        return fail(ErrorCode::Format, "the {} surface has topological defects: {} / {} vertices have fewer than three neighbouring triangles",
                    surface_name(id), fewer, surface.rr.rows());
    }
    const Eigen::Vector3d cm = surface.rr.colwise().mean().transpose();
    const double proportion = solid_angle(surface, cm) / (4.0 * std::numbers::pi);
    if (std::abs(proportion - 1.0) > 1e-5) {
        return fail(ErrorCode::Format, "the {} surface is not closed (its solid angle seen from its centre is {} of a sphere)", surface_name(id),
                    proportion);
    }
    const Eigen::Vector3d sizes = (surface.rr.colwise().maxCoeff() - surface.rr.colwise().minCoeff()).transpose();
    if (sizes.minCoeff() < 50.0) {
        return fail(ErrorCode::Format, "the {} surface is only {:.1f} mm wide; are its positions in m instead of mm?", surface_name(id),
                    sizes.minCoeff());
    }
    return {};
}

// Whether every vertex of "inner" is inside "outer"
Expected<void> check_inside(const Mesh& inner, int innerId, const Mesh& outer, int outerId)
{
    std::atomic<int> outside{0};
    ThreadPool::global().parallel_for(0, static_cast<std::size_t>(inner.rr.rows()), [&](std::size_t k) {
        const double angle = solid_angle(outer, inner.rr.row(static_cast<Eigen::Index>(k)).transpose());
        if (std::abs(angle / (4.0 * std::numbers::pi) - 1.0) > 1e-5) {
            ++outside;
        }
    });
    if (outside > 0) {
        return fail(ErrorCode::Format, "the {} surface is not completely inside the {} surface ({} vertices outside)", surface_name(innerId),
                    surface_name(outerId), outside.load());
    }
    return {};
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<BEMModel> mne::make_bem_model(const std::filesystem::path& subjects_dir, const std::string& subject, const BEMModelSetup& setup)
{
    if (setup.conductivity.size() != 1 && setup.conductivity.size() != 3) {
        return fail(ErrorCode::InvalidArgument, "a BEM model has one or three conductivities, not {}", setup.conductivity.size());
    }
    const std::filesystem::path bemDir = subjects_dir / path_from_utf8(subject) / "bem";
    // Outermost first, as mne.bem._order_surfaces orders them; the conductivities are given innermost first
    std::vector<std::pair<std::string, int>> layers = {{"inner_skull", FIFFV_BEM_SURF_ID_BRAIN}};
    std::vector<float> sigmas = {setup.conductivity[0]};
    if (setup.conductivity.size() == 3) {
        layers = {{"outer_skin", FIFFV_BEM_SURF_ID_HEAD}, {"outer_skull", FIFFV_BEM_SURF_ID_SKULL}, {"inner_skull", FIFFV_BEM_SURF_ID_BRAIN}};
        sigmas = {setup.conductivity[2], setup.conductivity[1], setup.conductivity[0]};
    }

    std::vector<Mesh> meshes;
    for (const auto& [name, id] : layers) {
        auto mesh = read_mesh(bemDir / (name + ".surf"));
        if (!mesh) {
            return std::unexpected(mesh.error());
        }
        if (setup.ico) {
            mesh = ico_downsample(*mesh, *setup.ico, id);
            if (!mesh) {
                return std::unexpected(mesh.error());
            }
        }
        if (auto checked = check_surface(*mesh, id); !checked) {
            return std::unexpected(checked.error());
        }
        meshes.push_back(std::move(*mesh));
    }
    BEMModel model;
    for (std::size_t i = 0; i + 1 < meshes.size(); ++i) {
        if (auto inside = check_inside(meshes[i + 1], layers[i + 1].second, meshes[i], layers[i].second); !inside) {
            return std::unexpected(inside.error());
        }
        double nearest = std::numeric_limits<double>::infinity();
        for (Eigen::Index k = 0; k < meshes[i + 1].rr.rows(); ++k) {
            nearest = std::min(nearest, (meshes[i].rr.rowwise() - meshes[i + 1].rr.row(k)).rowwise().squaredNorm().minCoeff());
        }
        model.thicknesses.push_back(std::sqrt(nearest) / 1000.0);
        Log::info("Minimum distance between the {} and {} surfaces is approximately {:.1f} mm", surface_name(layers[i].second),
                  surface_name(layers[i + 1].second), std::sqrt(nearest));
    }
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        BEMSurface surface;
        surface.id = layers[i].second;
        surface.sigma = sigmas[i];
        surface.coord_frame = FIFFV_COORD_MRI;
        surface.np = static_cast<int>(meshes[i].rr.rows());
        surface.ntri = static_cast<int>(meshes[i].tris.rows());
        surface.rr = (meshes[i].rr / 1000.0).cast<float>();
        surface.itris = meshes[i].tris;
        surface.add_geometry_info();
        surface.nn = surface_vertex_normals(meshes[i].rr, meshes[i].tris).cast<float>();
        model.surfaces.push_back(std::move(surface));
    }
    return model;
}

//=============================================================================================================

Expected<std::unique_ptr<ConductorModel>> mne::make_bem_solution(const std::filesystem::path& model_file, const SetupProgress& progress)
{
    if (progress && !progress(0.0, "Reading the BEM model")) {
        return fail(ErrorCode::Cancelled, "the BEM solution was cancelled");
    }
    auto surfaces = BEMSurfaceSet::read(model_file, false);
    if (!surfaces) {
        return std::unexpected(surfaces.error());
    }
    std::unique_ptr<ConductorModel> model;
    if (surfaces->size() == 3) {
        model = ConductorModel::fwd_bem_load_three_layer_surfaces(model_file);
    } else if (surfaces->size() == 1) {
        model = ConductorModel::fwd_bem_load_homog_surface(model_file);
    } else {
        return fail(ErrorCode::Format, "{} holds {} BEM surfaces; a model has one or three", utf8_from_path(model_file), surfaces->size());
    }
    if (!model) {
        return fail(ErrorCode::Format, "cannot read the BEM model {}", utf8_from_path(model_file));
    }
    if (progress && !progress(0.1, std::format("Computing the linear collocation solution ({} unknowns)", model->np.sum()))) {
        return fail(ErrorCode::Cancelled, "the BEM solution was cancelled");
    }
    // Told how far it is while it computes, it stops as soon as the job is cancelled
    bool cancelled = false;
    const auto solving = [&progress, &cancelled](double fraction, std::string_view message) {
        cancelled = progress && !progress(0.1 + 0.9 * fraction, message);
        return !cancelled;
    };
    if (model->fwd_bem_compute_solution(FWD_BEM_LINEAR_COLL, solving) != 0) {
        if (cancelled) {
            return fail(ErrorCode::Cancelled, "the BEM solution was cancelled");
        }
        return fail(ErrorCode::Format, "cannot compute the BEM solution of {}", utf8_from_path(model_file));
    }
    if (progress) {
        progress(1.0, "Solution ready");
    }
    return model;
}

//=============================================================================================================

Expected<BEMSurface> mne::make_head_surface(const std::filesystem::path& subjects_dir, const std::string& subject)
{
    const std::filesystem::path surfDir = subjects_dir / path_from_utf8(subject) / "surf";
    std::filesystem::path path;
    std::error_code error;
    for (const char* name : {"lh.seghead", "lh.smseghead"}) {
        if (std::filesystem::exists(surfDir / name, error)) {
            path = surfDir / name;
            break;
        }
    }
    if (path.empty()) {
        return fail(ErrorCode::NotFound, "{} has no scalp surface lh.seghead; mkheadsurf of FreeSurfer makes it", utf8_from_path(surfDir));
    }
    auto mesh = read_mesh(path);
    if (!mesh) {
        return std::unexpected(mesh.error());
    }
    std::vector<int> triangles(static_cast<std::size_t>(mesh->rr.rows()), 0);
    for (Eigen::Index t = 0; t < mesh->tris.rows(); ++t) {
        for (int corner = 0; corner < 3; ++corner) {
            ++triangles[static_cast<std::size_t>(mesh->tris(t, corner))];
        }
    }
    const auto fewer = std::ranges::count_if(triangles, [](int n) { return n < 3; });
    if (fewer > 0) {
        return fail(ErrorCode::Format, "the scalp surface has topological defects: {} / {} vertices have fewer than three neighbouring triangles", fewer,
                    mesh->rr.rows());
    }
    BEMSurface surface;
    surface.id = FIFFV_BEM_SURF_ID_HEAD;
    surface.sigma = 1.0f;
    surface.coord_frame = FIFFV_COORD_MRI;
    surface.np = static_cast<int>(mesh->rr.rows());
    surface.ntri = static_cast<int>(mesh->tris.rows());
    surface.rr = (mesh->rr / 1000.0).cast<float>();
    surface.itris = mesh->tris;
    surface.add_geometry_info();
    surface.nn = surface_vertex_normals(mesh->rr, mesh->tris).cast<float>();
    return surface;
}

//=============================================================================================================

std::string mne::bem_model_file_name(const std::string& subject, const BEMSurfaceSet& model)
{
    std::string name = subject;
    for (const BEMSurface& surface : model) {
        name += std::format("-{}", surface.ntri);
    }
    return name + "-bem.fif";
}
