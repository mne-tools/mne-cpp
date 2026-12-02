//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     mesh_surface.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     August 2013
 * @brief    Implementation of @ref mne::MeshSurface.
 *
 * Provides constructors, per-vertex normal computation from triangle
 * normals and the FIFF helpers shared by @ref SourceSpace and
 * @ref BEMSurface.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mesh_surface.h"

#include <mne/fwd/source_space/source_space.h>
#include "mesh_triangle.h"
#include <mne/base/log.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/transform.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================

constexpr int OK = 0;

// Return code and axis indices (kept for documentation).
[[maybe_unused]] constexpr int FAIL = -1;
[[maybe_unused]] constexpr int X = 0;
[[maybe_unused]] constexpr int Y = 1;
[[maybe_unused]] constexpr int Z = 2;

//=============================================================================================================
// LOCAL DEFINITIONS
//=============================================================================================================

namespace
{

/**
 * Per-triangle dot products of the edge vectors and the active-triangle mask of a restricted closest-point search
 * (MNE-C projDataRec of mne_project_to_surface.c).
 */
struct ProjectionCache
{
    explicit ProjectionCache(const MeshSurface& s)
    {
        a.resize(s.ntri);
        b.resize(s.ntri);
        c.resize(s.ntri);
        act.resize(s.ntri);

        const MeshTriangle* tri = s.tris.data();
        for (int k = 0; k < s.ntri; k++, tri++) {
            a[k] = tri->r12.dot(tri->r12);
            b[k] = tri->r13.dot(tri->r13);
            c[k] = tri->r12.dot(tri->r13);

            act[k] = 1;
        }
        nactive = s.ntri;
    }

    Eigen::VectorXf a;   /**< Triangle-local dot product r12 . r12 for each triangle. */
    Eigen::VectorXf b;   /**< Triangle-local dot product r13 . r13 for each triangle. */
    Eigen::VectorXf c;   /**< Triangle-local dot product r12 . r13 for each triangle. */
    Eigen::VectorXi act; /**< Per-triangle boolean flag: 1 if this triangle is active. */
    int nactive = 0;     /**< Number of currently active triangles. */
};

//=============================================================================================================

int nearest_triangle_point(const MeshSurface& s, const Eigen::Vector3f& r, const ProjectionCache* user, int tri, float& x, float& y, float& z)
{
    double p, q, p0, q0, t0;
    double a, b, c, v1, v2, det;
    double best, distance, dist0;
    const ProjectionCache* pd = user;
    const MeshTriangle* this_tri;

    this_tri = &s.tris[tri];
    Eigen::Vector3d rDiff = (r - this_tri->r1).cast<double>();
    distance = rDiff.dot(this_tri->nn.cast<double>());

    if (pd) {
        if (!pd->act[tri])
            return false;
        a = pd->a[tri];
        b = pd->b[tri];
        c = pd->c[tri];
    } else {
        a = this_tri->r12.cast<double>().squaredNorm();
        b = this_tri->r13.cast<double>().squaredNorm();
        c = this_tri->r12.cast<double>().dot(this_tri->r13.cast<double>());
    }

    v1 = rDiff.dot(this_tri->r12.cast<double>());
    v2 = rDiff.dot(this_tri->r13.cast<double>());

    det = a * b - c * c;

    p = (b * v1 - c * v2) / det;
    q = (a * v2 - c * v1) / det;

    if (p >= 0.0 && p <= 1.0 &&
        q >= 0.0 && q <= 1.0 &&
        q <= 1.0 - p) {
        x = p;
        y = q;
        z = distance;
        return true;
    }
    /*
     * Side 1 -> 2
     */
    p0 = p + 0.5 * (q * c) / a;
    if (p0 < 0.0)
        p0 = 0.0;
    else if (p0 > 1.0)
        p0 = 1.0;
    q0 = 0.0;
    dist0 = sqrt((p - p0) * (p - p0) * a +
                 (q - q0) * (q - q0) * b +
                 (p - p0) * (q - q0) * c +
                 distance * distance);
    best = dist0;
    x = p0;
    y = q0;
    z = dist0;
    /*
     * Side 2 -> 3
     */
    t0 = 0.5 * ((2.0 * a - c) * (1.0 - p) + (2.0 * b - c) * q) / (a + b - c);
    if (t0 < 0.0)
        t0 = 0.0;
    else if (t0 > 1.0)
        t0 = 1.0;
    p0 = 1.0 - t0;
    q0 = t0;
    dist0 = sqrt((p - p0) * (p - p0) * a +
                 (q - q0) * (q - q0) * b +
                 (p - p0) * (q - q0) * c +
                 distance * distance);
    if (dist0 < best) {
        best = dist0;
        x = p0;
        y = q0;
        z = dist0;
    }
    /*
     * Side 1 -> 3
     */
    p0 = 0.0;
    q0 = q + 0.5 * (p * c) / b;
    if (q0 < 0.0)
        q0 = 0.0;
    else if (q0 > 1.0)
        q0 = 1.0;
    dist0 = sqrt((p - p0) * (p - p0) * a +
                 (q - q0) * (q - q0) * b +
                 (p - p0) * (q - q0) * c +
                 distance * distance);
    if (dist0 < best) {
        best = dist0;
        x = p0;
        y = q0;
        z = dist0;
    }
    return true;
}

//=============================================================================================================

int project_to_surface(const MeshSurface& s, const ProjectionCache* proj_data, const Eigen::Vector3f& r, float& distp)
{
    float distance;
    float p, q;
    float dist0;
    int best;
    int k;

    dist0 = 0.0;
    for (best = -1, k = 0; k < s.ntri; k++) {
        if (nearest_triangle_point(s, r, proj_data, k, p, q, distance)) {
            if (best < 0 || std::fabs(distance) < std::fabs(dist0)) {
                dist0 = distance;
                best = k;
            }
        }
    }
    distp = dist0;
    return best;
}

//=============================================================================================================

void decide_search_restriction(const MeshSurface& s, ProjectionCache& p, int approx_best, int nstep, const Eigen::Vector3f& r)
{
    int k;
    Eigen::Vector3f diff_vec;
    float dist_val, mindist;
    int minvert;

    for (k = 0; k < s.ntri; k++)
        p.act[k] = 0;

    if (approx_best < 0) {
        mindist = 1000.0;
        minvert = 0;
        for (k = 0; k < s.np; k++) {
            diff_vec = s.rr.row(k).transpose() - r;
            dist_val = diff_vec.norm();
            if (dist_val < mindist && s.nneighbor_tri[k] > 0) {
                mindist = dist_val;
                minvert = k;
            }
        }
    } else {
        const MeshTriangle* this_tri = &s.tris[approx_best];
        diff_vec = this_tri->r1 - r;
        mindist = diff_vec.norm();
        minvert = this_tri->vert[0];

        diff_vec = this_tri->r2 - r;
        dist_val = diff_vec.norm();
        if (dist_val < mindist) {
            mindist = dist_val;
            minvert = this_tri->vert[1];
        }
        diff_vec = this_tri->r3 - r;
        dist_val = diff_vec.norm();
        if (dist_val < mindist) {
            mindist = dist_val;
            minvert = this_tri->vert[2];
        }
    }

    s.activate_neighbors(minvert, p.act, nstep);

    for (k = 0, p.nactive = 0; k < s.ntri; k++)
        if (p.act[k])
            p.nactive++;
}

} // anonymous namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MeshSurface::MeshSurface()
{
}

//=============================================================================================================

MeshSurface::~MeshSurface()
{
}

//=============================================================================================================
// Const geometry methods
//=============================================================================================================

double MeshSurface::sum_solids(const Eigen::Vector3f& from) const
{
    int k;
    double tot_angle, angle;
    for (k = 0, tot_angle = 0.0; k < ntri; k++) {
        angle = solid_angle(from, tris[k]);
        tot_angle += angle;
    }
    return tot_angle;
}

//=============================================================================================================

void MeshSurface::triangle_coords(const Eigen::Vector3f& r, int tri, float& x, float& y, float& z) const
{
    double a, b, c, v1, v2, det;
    const MeshTriangle* this_tri;

    this_tri = &tris[tri];

    Eigen::Vector3d rDiff = (r - this_tri->r1).cast<double>();
    z = rDiff.dot(this_tri->nn.cast<double>());

    a = this_tri->r12.cast<double>().squaredNorm();
    b = this_tri->r13.cast<double>().squaredNorm();
    c = this_tri->r12.cast<double>().dot(this_tri->r13.cast<double>());

    v1 = rDiff.dot(this_tri->r12.cast<double>());
    v2 = rDiff.dot(this_tri->r13.cast<double>());

    det = a * b - c * c;

    x = (b * v1 - c * v2) / det;
    y = (a * v2 - c * v1) / det;
}


//=============================================================================================================

int MeshSurface::nearest_triangle_point(const Eigen::Vector3f& r, int tri, float& x, float& y, float& z) const
{
    return ::nearest_triangle_point(*this, r, nullptr, tri, x, y, z);
}

//=============================================================================================================

int MeshSurface::project_to_surface(const Eigen::Vector3f& r, float& distp) const
{
    return ::project_to_surface(*this, nullptr, r, distp);
}

//=============================================================================================================

Eigen::Vector3f MeshSurface::project_to_triangle(int tri, float p, float q) const
{
    const MeshTriangle* this_tri = &tris[tri];

    return Eigen::Vector3f(
        this_tri->r1 + p * this_tri->r12 + q * this_tri->r13);
}

//=============================================================================================================

Eigen::Vector3f MeshSurface::project_to_triangle(int best, const Eigen::Vector3f& r) const
{
    float p, q, distance;
    nearest_triangle_point(r, best, p, q, distance);
    return project_to_triangle(best, p, q);
}


//=============================================================================================================

void MeshSurface::find_closest_on_surface_approx(const PointsT& r, int np_points,
                                                 Eigen::VectorXi& nearest_tri,
                                                 Eigen::VectorXf& distances, int nstep) const
{
    auto p = std::make_unique<ProjectionCache>(*this);
    int k;

    mne::Log::info("{} for {} points {} steps...", nearest_tri[0] < 0 ? "Closest" : "Approx closest", np_points, nstep);

    for (k = 0; k < np_points; k++) {
        Eigen::Vector3f pt = Eigen::Map<const Eigen::Vector3f>(r.row(k).data());
        decide_search_restriction(*this, *p, nearest_tri[k], nstep, pt);
        nearest_tri[k] = ::project_to_surface(*this, p.get(), pt, distances[k]);
        if (nearest_tri[k] < 0) {
            decide_search_restriction(*this, *p, -1, nstep, pt);
            nearest_tri[k] = ::project_to_surface(*this, p.get(), pt, distances[k]);
        }
    }

    mne::Log::info("[done]\n");
}


//=============================================================================================================

void MeshSurface::activate_neighbors(int start, Eigen::VectorXi& act, int nstep) const
{
    int k;

    if (nstep == 0)
        return;

    for (k = 0; k < nneighbor_tri[start]; k++)
        act[neighbor_tri[start][k]] = 1;
    for (k = 0; k < nneighbor_vert[start]; k++)
        activate_neighbors(neighbor_vert[start][k], act, nstep - 1);
}

//=============================================================================================================
// Static factory methods
//=============================================================================================================

std::unique_ptr<MeshSurface> MeshSurface::read_bem_surface(const std::filesystem::path& name, int which, bool add_geometry)
{
    float sigma;
    return read_bem_surface(name, which, add_geometry, sigma, true);
}

//=============================================================================================================

std::unique_ptr<MeshSurface> MeshSurface::read_bem_surface(const std::filesystem::path& name, int which, bool add_geometry, float& sigma)
{
    return read_bem_surface(name, which, add_geometry, sigma, true);
}

//=============================================================================================================

std::unique_ptr<MeshSurface> MeshSurface::read_bem_surface2(const std::filesystem::path& name, int which, bool add_geometry)
{
    float sigma;
    return read_bem_surface(name, which, add_geometry, sigma, false);
}

//=============================================================================================================

std::unique_ptr<MeshSurface> MeshSurface::read_bem_surface(const std::filesystem::path& name, int which, bool add_geometry, float& sigma, bool check_too_many_neighbors)
{
    FiffStream stream(name);

    std::vector<std::shared_ptr<FiffDirNode>> surfs;
    std::vector<std::shared_ptr<FiffDirNode>> bems;
    std::shared_ptr<FiffDirNode> node;
    std::optional<FiffTag> t_pTag;

    int id = -1;
    int nnode, ntri_count;
    MeshSurface* s = nullptr;
    std::unique_ptr<MeshSurface> s_ptr;
    int k;
    MatrixXf tmp_node_normals;
    int coord_frame = FIFFV_COORD_MRI;
    float sigmaLocal = -1.0;
    MatrixXf tmp_nodes;
    MatrixXi tmp_triangles;

    if (!stream.open())
        return nullptr;

    bems = stream.dirtree()->dir_tree_find(FIFFB_BEM);
    if (bems.size() > 0) {
        node = bems[0];
        if (t_pTag = node->find_tag(stream, FIFF_BEM_COORD_FRAME); t_pTag) {
            coord_frame = *t_pTag->to_int();
        }
    }
    surfs = stream.dirtree()->dir_tree_find(FIFFB_BEM_SURF);
    if (surfs.size() == 0) {
        mne::Log::critical("No BEM surfaces found in {}", mne::utf8_from_path(name));
        stream.close();
        return nullptr;
    }
    if (which >= 0) {
        for (k = 0; k < std::ssize(surfs); ++k) {
            node = surfs[k];
            if (t_pTag = node->find_tag(stream, FIFF_BEM_SURF_ID); t_pTag) {
                id = *t_pTag->to_int();
                if (id == which)
                    break;
            }
        }
        if (id != which) {
            mne::Log::critical("Desired surface not found in {}", mne::utf8_from_path(name));
            stream.close();
            return nullptr;
        }
    } else
        node = surfs[0];

    if (t_pTag = node->find_tag(stream, FIFF_BEM_SURF_NNODE); !t_pTag) {
        stream.close();
        return nullptr;
    }
    nnode = *t_pTag->to_int();

    if (t_pTag = node->find_tag(stream, FIFF_BEM_SURF_NTRI); !t_pTag) {
        stream.close();
        return nullptr;
    }
    ntri_count = *t_pTag->to_int();

    if (t_pTag = node->find_tag(stream, FIFF_BEM_SURF_NODES); !t_pTag) {
        stream.close();
        return nullptr;
    }
    tmp_nodes = t_pTag->to_float_matrix().transpose();

    if (t_pTag = node->find_tag(stream, FIFF_BEM_SURF_NORMALS); t_pTag) {
        tmp_node_normals = t_pTag->to_float_matrix().transpose();
    }

    if (t_pTag = node->find_tag(stream, FIFF_BEM_SURF_TRIANGLES); !t_pTag) {
        stream.close();
        return nullptr;
    }
    tmp_triangles = t_pTag->to_int_matrix().transpose();

    if (t_pTag = node->find_tag(stream, FIFF_MNE_COORD_FRAME); t_pTag) {
        coord_frame = *t_pTag->to_int();
    } else if (t_pTag = node->find_tag(stream, FIFF_BEM_COORD_FRAME); t_pTag) {
        coord_frame = *t_pTag->to_int();
    }
    if (t_pTag = node->find_tag(stream, FIFF_BEM_SIGMA); t_pTag) {
        sigmaLocal = *t_pTag->to_float();
    }

    stream.close();

    s_ptr = std::make_unique<MeshSurface>();
    s = s_ptr.get();
    tmp_triangles.array() -= 1;
    s->itris = tmp_triangles;
    s->id = which;
    s->sigma = sigmaLocal;
    s->coord_frame = coord_frame;
    s->rr = tmp_nodes;
    if (tmp_node_normals.rows() > 0)
        s->nn = tmp_node_normals;
    s->ntri = ntri_count;
    s->np = nnode;
    s->type = FIFFV_MNE_SPACE_SURFACE;
    s->nuse_tri = 0;
    s->tot_area = 0.0;
    s->dist_limit = -1.0;
    s->vol_dims[0] = s->vol_dims[1] = s->vol_dims[2] = 0;
    s->MRI_vol_dims[0] = s->MRI_vol_dims[1] = s->MRI_vol_dims[2] = 0;
    s->cm[0] = s->cm[1] = s->cm[2] = 0.0;

    if (add_geometry) {
        if (check_too_many_neighbors) {
            if (s->add_geometry_info(s->nn.rows() == 0) != OK) {
                return nullptr;
            }
        } else {
            if (s->add_geometry_info2(s->nn.rows() == 0) != OK) {
                return nullptr;
            }
        }
    } else if (s->nn.rows() == 0) {
        if (s->add_vertex_normals() != OK) {
            return nullptr;
        }
    } else
        s->add_triangle_data();

    s->nuse = s->np;
    s->inuse = Eigen::VectorXi::Ones(s->np);
    s->vertno = Eigen::VectorXi::LinSpaced(s->np, 0, s->np - 1);
    sigma = sigmaLocal;

    return s_ptr;
}

//=============================================================================================================

void MeshSurface::write_to_stream(FiffStream& stream) const
{
    const fiff_int_t surfaceId = this->id > 0 ? this->id : FIFFV_MNE_SURF_UNKNOWN;
    if (this->sigma > 0.0)
        stream.write_float(FIFF_BEM_SIGMA, &this->sigma);
    stream.write_int(FIFF_BEM_SURF_ID, &surfaceId);
    stream.write_int(FIFF_MNE_COORD_FRAME, &this->coord_frame);
    stream.write_int(FIFF_BEM_SURF_NNODE, &this->np);
    stream.write_int(FIFF_BEM_SURF_NTRI, &this->ntri);
    stream.write_float_matrix(FIFF_BEM_SURF_NODES, Eigen::MatrixXf(this->rr));
    if (this->ntri > 0)
        stream.write_int_matrix(FIFF_BEM_SURF_TRIANGLES, Eigen::MatrixXi(this->itris.array() + 1));
    stream.write_float_matrix(FIFF_BEM_SURF_NORMALS, Eigen::MatrixXf(this->nn));
}
