//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     source_space.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     January 2017
 * @brief    Implementation of @ref mne::SourceSpace.
 *
 * Provides FIFF read helpers that walk the @c FIFFB_MNE_SOURCE_SPACE blocks
 * (extracting @c FIFF_MNE_SOURCE_SPACE_POINTS, @c _NORMALS, @c _TRIANGLES,
 * @c _SELECTION and the neighbour tables), plus decimation, patch-info
 * loading and basic geometric utilities (vertex area, nearest neighbour).
 * All routines are designed to behave identically to the @c read_source_spaces
 * function in the MNE-Python source.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_space.h"
#include <mne/base/placement_issue.h>

#include "nearest_source.h"
#include "source_patch.h"
#include <mne/mri/mgh_reader.h>
#include <mne/mri/mri_volume.h>
#include <mne/fwd/surface/mesh_surface.h>
#include "source_space_hemisphere.h"
#include <mne/base/log.h>
#include <mne/core/transform.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_sparse_matrix.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/io/fiff/fiff_byte_swap.h>
#include <mne/io/fiff/fiff_trans_io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cassert>
#include <vector>
#include <utility>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <format>
#include <span>
#include <sstream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <cmath>
#include <numbers>

using mne::Transform;

constexpr int X = 0;
constexpr int Y = 1;
constexpr int Z = 2;

constexpr int FAIL = -1;
constexpr int OK = 0;

constexpr int NNEIGHBORS = 26;

constexpr int CURVATURE_FILE_MAGIC_NUMBER = 16777215;

constexpr int TAG_OLD_MGH_XFORM = 30;
constexpr int TAG_OLD_COLORTABLE = 1;
constexpr int TAG_OLD_USEREALRAS = 2;
constexpr int TAG_USEREALRAS = 4;

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// FreeSurfer I/O helpers (file-scope, used only from mne_source_space.cpp)
//=============================================================================================================

namespace
{

using PointsT = SurfaceOrVolume::PointsT;
using TrianglesT = SurfaceOrVolume::TrianglesT;

//=========================================================================
// Leaf I/O functions
//=========================================================================

bool read_raw(std::istream& in, void* dest, std::streamsize n)
{
    return in.read(static_cast<char*>(dest), n).gcount() == n;
}

bool at_end(std::istream& in)
{
    return in.peek() == std::char_traits<char>::eof();
}

long long remaining(std::istream& in)
{
    const std::streampos here = in.tellg();
    in.seekg(0, std::ios::end);
    const std::streamoff left = in.tellg() - here;
    in.seekg(here);
    return left;
}

// Refuses negative counts and counts whose data would extend past the end of the file.
bool counts_fit(std::istream& in, long long n1, long long size1, long long n2 = 0, long long size2 = 0)
{
    if (n1 < 0 || n2 < 0 || n1 * size1 + n2 * size2 > remaining(in)) {
        mne::Log::critical("Invalid or truncated FreeSurfer file: the item counts do not fit the file.");
        return false;
    }
    return true;
}

int read_int3(std::istream& in, int& ival)
/*
 * Read the strange 3-byte integer
 */
{
    unsigned int s = 0;

    if (!read_raw(in, &s, 3)) {
        mne::Log::critical("read_int3 could not read data");
        return FAIL;
    }
    s = static_cast<unsigned int>(mne::swap_int(s));
    ival = ((s >> 8) & 0xffffff);
    return OK;
}

int read_int(std::istream& in, std::int32_t& ival)
/*
 * Read a 32-bit integer
 */
{
    std::int32_t s = 0;
    if (!read_raw(in, &s, sizeof(s))) {
        mne::Log::critical("read_int could not read data");
        return FAIL;
    }
    ival = mne::swap_int(s);
    return OK;
}

int read_int2(std::istream& in, int& ival)
/*
      * Read int from short
      */
{
    short s = 0;
    if (!read_raw(in, &s, sizeof(s))) {
        mne::Log::critical("read_int2 could not read data");
        return FAIL;
    }
    ival = mne::swap_short(s);
    return OK;
}

int read_float(std::istream& in, float& fval)
/*
      * Read float
      */
{
    float f = 0.0f;
    if (!read_raw(in, &f, sizeof(f))) {
        mne::Log::critical("read_float could not read data");
        return FAIL;
    }
    fval = mne::swap_float(f);
    return OK;
}

int read_long(std::istream& in, long long& lval)
/*
 * Read a 64-bit integer
 */
{
    long long s = 0;
    if (!read_raw(in, &s, sizeof(s))) {
        mne::Log::critical("read_long could not read data");
        return FAIL;
    }
    lval = mne::swap_long(s);
    return OK;
}

//=========================================================================
// Leaf validation / copy
//=========================================================================

int check_vertex(int no, int maxno)
{
    if (no < 0 || no > maxno - 1) {
        mne::Log::critical("{} Illegal vertex number {} (max {}).", mne::placement_issue_tag(mne::PlacementIssue::VertexNotInSourceSpace), no, maxno);
        return FAIL;
    }
    return OK;
}

//=========================================================================
// read_vol_geom
//=========================================================================

std::unique_ptr<MRIVolume> read_vol_geom(std::istream& fp)
/*
 * This the volume geometry reading code from FreeSurfer
 */
{
    int vgRead = 0;
    int counter = 0;
    std::streampos pos = 0;

    auto vg = std::make_unique<MRIVolume>();

    // Every line has the shape "<key> = <value>..."; unparsable numbers keep their defaults.
    const auto readFloats = [](const std::vector<std::string_view>& tok, float* dest, int n) {
        for (int i = 0; i < n; ++i) {
            const std::size_t k = 2 + static_cast<std::size_t>(i);
            if (tok.size() <= k)
                return;
            const std::string_view word = tok[k];
            float v = 0.0f;
            const auto [ptr, ec] = std::from_chars(word.data(), word.data() + word.size(), v);
            if (ec != std::errc{})
                return;
            dest[i] = v;
        }
    };

    std::string lineData;
    while (!at_end(fp) && counter < 8) {
        if (!std::getline(fp, lineData))
            break;

        std::vector<std::string_view> tok;
        std::string_view rest(lineData);
        while (true) {
            const std::size_t begin = rest.find_first_not_of(" \t\r\v\f");
            if (begin == std::string_view::npos)
                break;
            rest.remove_prefix(begin);
            const std::size_t end = rest.find_first_of(" \t\r\v\f");
            tok.push_back(rest.substr(0, end));
            rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end);
        }
        if (tok.empty())
            break;

        const std::string_view param = tok.front();
        if (param == "valid") {
            if (tok.size() > 2)
                vg->rasGood = mne::to_int(tok[2]).value_or(0) != 0;
            vgRead = 1;
            counter++;
        } else if (param == "filename") {
            if (tok.size() > 2)
                vg->fileName = std::string(tok[2]);
            counter++;
        } else if (param == "volume") {
            if (tok.size() > 4) {
                vg->width = mne::to_int(tok[2]).value_or(vg->width);
                vg->height = mne::to_int(tok[3]).value_or(vg->height);
                vg->depth = mne::to_int(tok[4]).value_or(vg->depth);
            }
            counter++;
        } else if (param == "voxelsize") {
            float size[3] = {vg->xsize, vg->ysize, vg->zsize};
            readFloats(tok, size, 3);
            vg->xsize = size[0];
            vg->ysize = size[1];
            vg->zsize = size[2];
            counter++;
        } else if (param == "xras") {
            readFloats(tok, vg->x_ras.data(), 3);
            counter++;
        } else if (param == "yras") {
            readFloats(tok, vg->y_ras.data(), 3);
            counter++;
        } else if (param == "zras") {
            readFloats(tok, vg->z_ras.data(), 3);
            counter++;
        } else if (param == "cras") {
            readFloats(tok, vg->c_ras.data(), 3);
            counter++;
        }
        /* remember the current position */
        pos = fp.tellg();
    };
    if (!at_end(fp) && pos > 0) { /* we read one more line: go back to its start */
        fp.clear();
        fp.seekg(pos);
    }
    if (!vgRead) {
        vg = std::make_unique<MRIVolume>();
    }
    return vg;
}

//=========================================================================
// read_tag_data
//=========================================================================

int read_tag_data(std::istream& fp, int tag, long long nbytes, std::vector<std::byte>& val, long long& nbytesp)
/*
 * Read the data of one tag
 */
{
    val.clear();
    if (nbytes > 0) {
        if (nbytes > remaining(fp)) {
            mne::Log::critical("Failed to read {} bytes of tag data", static_cast<int>(nbytes));
            return FAIL;
        }
        val.resize(static_cast<std::size_t>(nbytes));
        if (!read_raw(fp, val.data(), static_cast<std::streamsize>(nbytes))) {
            mne::Log::critical("Failed to read {} bytes of tag data", static_cast<int>(nbytes));
            return FAIL;
        }
        nbytesp = nbytes;
    } else { /* Need to handle special cases */
        if (tag == TAG_OLD_SURF_GEOM) {
            auto g = read_vol_geom(fp);
            if (!g)
                return FAIL;
            /*
             * Serialize the geometry as POD fields followed by a
             * null-terminated UTF-8 filename.  We must NOT memcpy the
             * entire MRIVolume because it contains std::string members.
             */
            struct VolGeomPOD
            {
                int valid;
                int width, height, depth;
                float xsize, ysize, zsize;
                float x_ras[3], y_ras[3], z_ras[3];
                float c_ras[3];
            };
            VolGeomPOD pod;
            pod.valid = g->rasGood ? 1 : 0;
            pod.width = g->width;
            pod.height = g->height;
            pod.depth = g->depth;
            pod.xsize = g->xsize;
            pod.ysize = g->ysize;
            pod.zsize = g->zsize;
            std::memcpy(pod.x_ras, g->x_ras.data(), 3 * sizeof(float));
            std::memcpy(pod.y_ras, g->y_ras.data(), 3 * sizeof(float));
            std::memcpy(pod.z_ras, g->z_ras.data(), 3 * sizeof(float));
            std::memcpy(pod.c_ras, g->c_ras.data(), 3 * sizeof(float));
            val.resize(sizeof(VolGeomPOD) + g->fileName.size() + 1);
            std::memcpy(val.data(), &pod, sizeof(VolGeomPOD));
            std::memcpy(std::span(val).subspan(sizeof(VolGeomPOD)).data(), g->fileName.data(), g->fileName.size());
            val.back() = std::byte{0};
            nbytesp = static_cast<long long>(val.size());
        } else if (tag == TAG_OLD_USEREALRAS || tag == TAG_USEREALRAS) {
            int useRealRas = 0;
            if (read_int(fp, useRealRas) == FAIL)
                return FAIL;
            val.resize(sizeof(int));
            std::memcpy(val.data(), &useRealRas, sizeof(int));
            nbytesp = sizeof(int);
        } else {
            mne::Log::warning("Encountered an unknown tag with no length specification : {}", tag);
            nbytesp = 0;
        }
    }
    return OK;
}

//=========================================================================
// add_mgh_tag_to_group
//=========================================================================

void add_mgh_tag_to_group(std::vector<MGHReader::Tag>& g, int tag, long long len, std::vector<std::byte> data)
{
    g.push_back(MGHReader::Tag{tag, len, std::move(data)});
}

//=========================================================================
// read_next_tag
//=========================================================================

int read_next_tag(std::istream& fp, int& tagp, long long& lenp, std::vector<std::byte>& datap)
/*
 * Read the next tag in the file
 */
{
    int ilen = 0, tag = 0;
    long long len;

    // Tags are optional; the end of the file ends the list.
    if (at_end(fp) || read_int(fp, tag) == FAIL) {
        tagp = 0;
        return OK;
    }
    if (at_end(fp)) {
        tagp = 0;
        return OK;
    }
    switch (tag) {
        case TAG_OLD_MGH_XFORM: /* This is obviously a burden of the past */
            if (read_int(fp, ilen) == FAIL)
                return FAIL;
            len = ilen - 1;
            break;
        case TAG_OLD_SURF_GEOM:
        case TAG_OLD_USEREALRAS:
        case TAG_OLD_COLORTABLE:
            len = 0;
            break;
        default:
            if (read_long(fp, len) == FAIL)
                return FAIL;
            break;
    }
    lenp = len;
    tagp = tag;
    if (read_tag_data(fp, tag, len, datap, lenp) == FAIL)
        return FAIL;
    return OK;
}

//=========================================================================
// read_mgh_tags
//=========================================================================

int read_mgh_tags(std::istream& fp, std::vector<MGHReader::Tag>& tagsp)
/*
 * Read all the tags from the file
 */
{
    long long len = 0;
    int tag = 0;

    while (1) {
        std::vector<std::byte> tag_data;
        if (read_next_tag(fp, tag, len, tag_data) == FAIL)
            return FAIL;
        if (tag == 0)
            break;
        add_mgh_tag_to_group(tagsp, tag, len, std::move(tag_data));
    }
    return OK;
}

//=========================================================================
// read_curvature_file
//=========================================================================

int read_curvature_file(const std::filesystem::path& fname,
                        Eigen::VectorXf& curv)

{
    std::ifstream fp(fname, std::ios::binary);
    int magic = 0;

    float curvmin, curvmax;
    int ncurv = 0;
    int nface = 0, val_pervert = 0;
    int val = 0, k;
    float fval = 0.0f;

    if (!fp) {
        mne::Log::critical("{}", mne::utf8_from_path(fname));
        curv.resize(0);
        return FAIL;
    }
    if (read_int3(fp, magic) != 0) {
        mne::Log::critical("Bad magic in {}", mne::utf8_from_path(fname));
        curv.resize(0);
        return FAIL;
    }
    if (magic == CURVATURE_FILE_MAGIC_NUMBER) { /* A new-style curvature file */
        /*
 * How many and faces
 */
        if (read_int(fp, ncurv) != 0) {
            curv.resize(0);
            return FAIL;
        }
        if (read_int(fp, nface) != 0) {
            curv.resize(0);
            return FAIL;
        }
#ifdef DEBUG
        mne::Log::info("nvert = {} nface = {}\n", ncurv, nface);
#endif
        if (read_int(fp, val_pervert) != 0) {
            curv.resize(0);
            return FAIL;
        }
        if (val_pervert != 1) {
            mne::Log::critical("Values per vertex not equal to one.");
            curv.resize(0);
            return FAIL;
        }
        if (!counts_fit(fp, ncurv, sizeof(float))) {
            curv.resize(0);
            return FAIL;
        }
        /*
 * Read the curvature values
 */
        curv.resize(ncurv);
        curvmin = curvmax = 0.0;
        for (k = 0; k < ncurv; k++) {
            if (read_float(fp, fval) != 0) {
                curv.resize(0);
                return FAIL;
            }
            curv[k] = fval;
            if (curv[k] > curvmax)
                curvmax = curv[k];
            if (curv[k] < curvmin)
                curvmin = curv[k];
        }
    } else { /* An old-style curvature file */
        ncurv = magic;
        /*
 * How many vertices
 */
        if (read_int3(fp, nface) != 0) {
            curv.resize(0);
            return FAIL;
        }
        if (!counts_fit(fp, ncurv, sizeof(short))) {
            curv.resize(0);
            return FAIL;
        }
#ifdef DEBUG
        mne::Log::info("nvert = {} nface = {}\n", ncurv, nface);
#endif
        /*
 * Read the curvature values
 */
        curv.resize(ncurv);
        curvmin = curvmax = 0.0;
        for (k = 0; k < ncurv; k++) {
            if (read_int2(fp, val) != 0) {
                curv.resize(0);
                return FAIL;
            }
            curv[k] = static_cast<float>(val) / 100.0;
            if (curv[k] > curvmax)
                curvmax = curv[k];
            if (curv[k] < curvmin)
                curvmin = curv[k];
        }
    }
#ifdef DEBUG
    mne::Log::info("Curvature range: {:f}...{:f}\n", curvmin, curvmax);
#endif
    return OK;
}

//=========================================================================
// read_triangle_file
//=========================================================================

int read_triangle_file(const std::filesystem::path& fname,
                       PointsT& vertices,
                       TrianglesT& triangles,
                       std::vector<MGHReader::Tag>* tagsp)
/*
      * Read the FS triangulated surface
      */
{
    std::ifstream fp(fname, std::ios::binary);
    int magic = 0;
    char c = 0;

    std::int32_t nvert = 0, ntri = 0, nquad = 0;
    PointsT vert;
    TrianglesT tri;
    int k, p;
    int quad[4];
    int val = 0;
    int which;

    if (!fp) {
        mne::Log::critical("{}", mne::utf8_from_path(fname));
        return FAIL;
    }
    if (read_int3(fp, magic) != 0) {
        mne::Log::critical("Bad magic in {}", mne::utf8_from_path(fname));
        return FAIL;
    }
    if (magic != TRIANGLE_FILE_MAGIC_NUMBER &&
        magic != QUAD_FILE_MAGIC_NUMBER &&
        magic != NEW_QUAD_FILE_MAGIC_NUMBER) {
        mne::Log::critical("Bad magic in {}", mne::utf8_from_path(fname));
        return FAIL;
    }
    if (magic == TRIANGLE_FILE_MAGIC_NUMBER) {
        /*
     * Get the comment
     */
        std::string comment;
        while (fp.get(c) && c != '\n') {
            if (at_end(fp)) {
                mne::Log::critical("Bad triangle file.");
                return FAIL;
            }
            comment += c;
        }
        if (!fp) {
            mne::Log::critical("Bad triangle file.");
            return FAIL;
        }
        mne::Log::info("Triangle file : {}", comment);
        fp.get(c);
        /*
     * How many vertices and triangles?
     */
        if (read_int(fp, nvert) != 0)
            return FAIL;
        if (read_int(fp, ntri) != 0)
            return FAIL;
        if (!counts_fit(fp, nvert, 3 * sizeof(float), ntri, 3 * sizeof(std::int32_t)))
            return FAIL;
        mne::Log::info(" nvert = {} ntri = {}\n", nvert, ntri);
        vert.resize(nvert, 3);
        tri.resize(ntri, 3);
        /*
     * Read the vertices
     */
        for (k = 0; k < nvert; k++) {
            if (read_float(fp, vert(k, 0)) != 0)
                return FAIL;
            if (read_float(fp, vert(k, 1)) != 0)
                return FAIL;
            if (read_float(fp, vert(k, 2)) != 0)
                return FAIL;
        }
        /*
     * Read the triangles
     */
        for (k = 0; k < ntri; k++) {
            if (read_int(fp, tri(k, 0)) != 0)
                return FAIL;
            if (check_vertex(tri(k, 0), nvert) != OK)
                return FAIL;
            if (read_int(fp, tri(k, 1)) != 0)
                return FAIL;
            if (check_vertex(tri(k, 1), nvert) != OK)
                return FAIL;
            if (read_int(fp, tri(k, 2)) != 0)
                return FAIL;
            if (check_vertex(tri(k, 2), nvert) != OK)
                return FAIL;
        }
    } else if (magic == QUAD_FILE_MAGIC_NUMBER ||
               magic == NEW_QUAD_FILE_MAGIC_NUMBER) {
        if (read_int3(fp, nvert) != 0)
            return FAIL;
        if (read_int3(fp, nquad) != 0)
            return FAIL;
        if (!counts_fit(fp, nvert, magic == QUAD_FILE_MAGIC_NUMBER ? 3 * sizeof(short) : 3 * sizeof(float), nquad, 4 * 3))
            return FAIL;
        mne::Log::info("{} file : nvert = {} nquad = {}\n", magic == QUAD_FILE_MAGIC_NUMBER ? "Quad" : "New quad", nvert, nquad);
        vert.resize(nvert, 3);
        if (magic == QUAD_FILE_MAGIC_NUMBER) {
            for (k = 0; k < nvert; k++) {
                if (read_int2(fp, val) != 0)
                    return FAIL;
                vert(k, 0) = val / 100.0;
                if (read_int2(fp, val) != 0)
                    return FAIL;
                vert(k, 1) = val / 100.0;
                if (read_int2(fp, val) != 0)
                    return FAIL;
                vert(k, 2) = val / 100.0;
            }
        } else { /* NEW_QUAD_FILE_MAGIC_NUMBER */
            for (k = 0; k < nvert; k++) {
                if (read_float(fp, vert(k, 0)) != 0)
                    return FAIL;
                if (read_float(fp, vert(k, 1)) != 0)
                    return FAIL;
                if (read_float(fp, vert(k, 2)) != 0)
                    return FAIL;
            }
        }
        ntri = 2 * nquad;
        tri.resize(ntri, 3);
        for (k = 0, ntri = 0; k < nquad; k++) {
            for (p = 0; p < 4; p++) {
                if (read_int3(fp, quad[p]) != 0)
                    return FAIL;
            }

            /*
     * The randomization is borrowed from FreeSurfer code
     * Strange...
     */
#define EVEN(n) ((((n) / 2) * 2) == n)
#ifdef FOO
#define WHICH_FACE_SPLIT(vno0, vno1) \
    (1 * nearbyint(sqrt(1.9 * vno0) + sqrt(3.5 * vno1)))

            which = WHICH_FACE_SPLIT(quad[0], quad[1]);
#endif
            which = quad[0];

            if (EVEN(which)) {
                tri(ntri, 0) = quad[0];
                tri(ntri, 1) = quad[1];
                tri(ntri, 2) = quad[3];
                ntri++;

                tri(ntri, 0) = quad[2];
                tri(ntri, 1) = quad[3];
                tri(ntri, 2) = quad[1];
                ntri++;
            } else {
                tri(ntri, 0) = quad[0];
                tri(ntri, 1) = quad[1];
                tri(ntri, 2) = quad[2];
                ntri++;

                tri(ntri, 0) = quad[0];
                tri(ntri, 1) = quad[2];
                tri(ntri, 2) = quad[3];
                ntri++;
            }
        }
    }
    /*
     * Optionally read the tags
     */
    if (tagsp) {
        std::vector<MGHReader::Tag> tags;
        if (read_mgh_tags(fp, tags) == FAIL) {
            return FAIL;
        }
        *tagsp = std::move(tags);
    }
    /*
     * Convert mm to m and store as Eigen matrices
     */
    vert /= 1000.0f;
    vertices = std::move(vert);
    triangles = std::move(tri);
    return OK;
}

//=========================================================================
// get_volume_geom_from_tag
//=========================================================================

std::optional<MRIVolume> get_volume_geom_from_tag(const std::vector<MGHReader::Tag>& tags)
{
    struct VolGeomPOD
    {
        int valid;
        int width, height, depth;
        float xsize, ysize, zsize;
        float x_ras[3], y_ras[3], z_ras[3];
        float c_ras[3];
    };

    for (const auto& t : tags) {
        if (t.tag == TAG_OLD_SURF_GEOM) {
            if (t.data.size() < sizeof(VolGeomPOD))
                return std::nullopt;

            const std::byte* d = t.data.data();
            VolGeomPOD pod;
            std::memcpy(&pod, d, sizeof(VolGeomPOD));

            MRIVolume result;
            result.rasGood = pod.valid != 0;
            result.width = pod.width;
            result.height = pod.height;
            result.depth = pod.depth;
            result.xsize = pod.xsize;
            result.ysize = pod.ysize;
            result.zsize = pod.zsize;
            result.x_ras = Eigen::Map<const Eigen::Vector3f>(pod.x_ras);
            result.y_ras = Eigen::Map<const Eigen::Vector3f>(pod.y_ras);
            result.z_ras = Eigen::Map<const Eigen::Vector3f>(pod.z_ras);
            result.c_ras = Eigen::Map<const Eigen::Vector3f>(pod.c_ras);

            if (t.data.size() > sizeof(VolGeomPOD)) {
                const std::span<const std::byte> nameBytes = std::span(t.data).subspan(sizeof(VolGeomPOD));
                const auto* name = reinterpret_cast<const char*>(nameBytes.data());
                result.fileName.assign(name, strnlen(name, nameBytes.size()));
            }

            return result;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

/**
 * Work item of one thread of SourceSpace::filter_source_spaces (MNE-C filterThreadArgRec of filter_source_space.c).
 */
struct FilterThreadArg
{
    SourceSpace* s = nullptr;                   /**< The source space to process. */
    std::unique_ptr<mne::Transform> mri_head_t; /**< MRI-to-head coordinate transformation. */
    std::weak_ptr<MeshSurface> surf;            /**< Non-owning reference to the inner skull BEM surface (owned by the caller). */
    float limit = -1;                           /**< Distance limit for filtering (meters). */
    std::ostream* filtered = nullptr;           /**< Optional stream to log omitted point locations (may be NULL). */
    int stat = FAIL;                            /**< Status code indicating whether filtering succeeded. */
};

//=============================================================================================================

void filter_source_space(FilterThreadArg* a)
{
    int p1, p2;
    double tot_angle;
    int omit, omit_outside;
    Eigen::Vector3f r1;
    float mindist, dist;

    std::shared_ptr<MeshSurface> surf = a->surf.lock();
    if (!surf) {
        a->stat = FAIL;
        return;
    }

    omit = 0;
    omit_outside = 0;

    for (p1 = 0; p1 < a->s->np; p1++) {
        if (a->s->inuse[p1]) {
            r1 = a->s->rr.row(p1).transpose(); /* mne::Transform the point to MRI coordinates */
            if (a->s->coord_frame == FIFFV_COORD_HEAD) {
                assert(a->mri_head_t);
                mne::Transform::apply_inverse_trans(r1.data(), *a->mri_head_t, FIFFV_MOVE);
            }
            /*
           * Check that the source is inside the inner skull surface
           */
            tot_angle = surf->sum_solids(r1) / (4 * std::numbers::pi);
            if (std::fabs(tot_angle - 1.0) > 1e-5) {
                omit_outside++;
                a->s->inuse[p1] = 0;
                a->s->nuse--;
                if (a->filtered)
                    *a->filtered << std::format("{:10.3f} {:10.3f} {:10.3f}\n", 1000 * r1[X], 1000 * r1[Y], 1000 * r1[Z]);
            } else if (a->limit > 0.0) {
                /*
         * Check the distance limit
         */
                mindist = 1.0;
                for (p2 = 0; p2 < surf->np; p2++) {
                    dist = (surf->rr.row(p2).transpose() - r1).norm();
                    if (dist < mindist)
                        mindist = dist;
                }
                if (mindist < a->limit) {
                    omit++;
                    a->s->inuse[p1] = 0;
                    a->s->nuse--;
                    if (a->filtered)
                        *a->filtered << std::format("{:10.3f} {:10.3f} {:10.3f}\n", 1000 * r1[X], 1000 * r1[Y], 1000 * r1[Z]);
                }
            }
        }
    }
    if (omit_outside > 0)
        mne::Log::info("{} source space points omitted because they are outside the inner skull surface.\n", omit_outside);
    if (omit > 0)
        mne::Log::info("{} source space points omitted because of the {:6.1f}-mm distance limit.\n", omit, 1000 * a->limit);
    a->stat = OK;
    return;
}

} // anonymous namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SourceSpace::SourceSpace(int np)
{
    this->np = np;
    if (np > 0) {
        rr = PointsT::Zero(np, 3);
        nn = NormalsT::Zero(np, 3);
        inuse = VectorXi::Zero(np);
        vertno.assign(static_cast<std::size_t>(np), VertexIndex(0));
    }
    nuse = 0;
    ntri = 0;
    tot_area = 0.0;

    nuse_tri = 0;

    // tris, use_tris are std::vector<Triangle> — default-constructed empty

    // neighbor_tri, nneighbor_tri, curv, val,
    // neighbor_vert, nneighbor_vert, vert_dist
    // are Eigen/std::vector types — default-constructed empty

    coord_frame = FIFFV_COORD_MRI;
    id = FIFFV_MNE_SURF_UNKNOWN;
    subject = "";
    type = FIFFV_MNE_SPACE_SURFACE;

    // nearest is std::vector<NearestSource> — default-constructed empty
    // patches is std::vector<optional<SourcePatch>> — default-constructed empty

    dist = mne::FIFFSparseMatrix();
    dist_limit = -1.0;

    voxel_surf_RAS_t.reset();
    vol_dims[0] = vol_dims[1] = vol_dims[2] = 0;

    MRI_volume = "";
    MRI_surf_RAS_RAS_t.reset();
    MRI_voxel_surf_RAS_t.reset();
    MRI_vol_dims[0] = MRI_vol_dims[1] = MRI_vol_dims[2] = 0;
    interpolator.reset();

    vol_geom.reset();
    mgh_tags.clear();

    cm[0] = cm[1] = cm[2] = 0.0;
}

//=============================================================================================================

SourceSpace::~SourceSpace()
{
}

//=============================================================================================================

std::shared_ptr<SourceSpace> SourceSpace::clone() const
{
    // Base class clone — creates a SourceSpace with the same fields.
    // Derived classes (e.g., SourceSpaceHemisphere) override this to preserve their type.
    auto copy = std::make_shared<SourceSpace>(this->np);
    copy->type = this->type;
    copy->id = this->id;
    copy->np = this->np;
    copy->ntri = this->ntri;
    copy->coord_frame = this->coord_frame;
    copy->rr = this->rr;
    copy->nn = this->nn;
    copy->nuse = this->nuse;
    copy->inuse = this->inuse;
    copy->vertno = this->vertno;
    copy->itris = this->itris;
    copy->use_itris = this->use_itris;
    copy->nuse_tri = this->nuse_tri;
    copy->dist_limit = this->dist_limit;
    copy->dist = this->dist;
    copy->nearest = this->nearest;
    copy->neighbor_tri = this->neighbor_tri;
    copy->neighbor_vert = this->neighbor_vert;
    return copy;
}

//=============================================================================================================

void SourceSpace::enable_all_sources()
{
    int k;
    for (k = 0; k < np; k++)
        inuse[k] = 1;
    nuse = np;
    return;
}

//=============================================================================================================

bool SourceSpace::is_left_hemi() const
/*
 * Left or right hemisphere?
 */
{
    int k;
    float xave;

    for (k = 0, xave = 0.0; k < np; k++)
        xave += rr(k, 0);
    if (xave < 0.0)
        return true;
    else
        return false;
}

//=============================================================================================================

int SourceSpace::find_source_space_hemi() const
{
    double xave = rr.col(0).sum();
    if (xave < 0)
        return FIFFV_MNE_SURF_LEFT_HEMI;
    else
        return FIFFV_MNE_SURF_RIGHT_HEMI;
}

//=============================================================================================================

void SourceSpace::update_inuse(Eigen::VectorXi new_inuse)
/*
 * Update the active vertices
 */
{
    int k, nuse_count;

    inuse = std::move(new_inuse);

    for (k = 0, nuse_count = 0; k < np; k++)
        if (inuse[k])
            nuse_count++;

    nuse = nuse_count;
    vertno.clear();
    vertno.reserve(static_cast<std::size_t>(nuse));
    for (k = 0; k < np; k++)
        if (inuse[k])
            vertno.emplace_back(k);
    return;
}

//=============================================================================================================

int SourceSpace::transform_source_space(const mne::Transform& t)
/*
     * Transform source space data into another coordinate frame
     */
{
    int k;
    if (coord_frame == t.to)
        return OK;
    if (coord_frame != t.from) {
        mne::Log::critical("{} Coordinate transformation does not match with the source space coordinate system.", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch));
        return FAIL;
    }
    for (k = 0; k < np; k++) {
        mne::Transform::apply_trans(&rr(k, 0), t, FIFFV_MOVE);
        mne::Transform::apply_trans(&nn(k, 0), t, FIFFV_NO_MOVE);
    }
    if (!tris.empty()) {
        for (k = 0; k < ntri; k++)
            mne::Transform::apply_trans(tris[k].nn.data(), t, FIFFV_NO_MOVE);
    }
    coord_frame = t.to;
    return OK;
}

//=============================================================================================================

int SourceSpace::add_patch_stats()
{
    NearestSource* nearest_data = nearest.data();
    NearestSource* this_patch;
    std::vector<std::optional<SourcePatch>> pinfo(nuse);
    int nave, p, q, k;

    mne::Log::info("Computing patch statistics...\n");
    if (neighbor_tri.empty())
        if (add_geometry_info(false) != OK)
            return FAIL;

    if (nearest.empty()) {
        mne::Log::critical("The patch information is not available.");
        return FAIL;
    }
    if (nuse == 0) {
        patches.clear();
        return OK;
    }
    /*
       * Calculate the average normals and the patch areas
       */
    mne::Log::info("\tareas, average normals, and mean deviations...");
    std::sort(nearest.begin(), nearest.end(),
              [](const NearestSource& a, const NearestSource& b) { return a.nearest < b.nearest; });
    nearest_data = nearest.data(); // refresh after sort
    nave = 1;
    for (p = 1, q = 0; p < np; p++) {
        if (nearest_data[p].nearest != nearest_data[p - 1].nearest) {
            if (nave == 0) {
                mne::Log::critical("{} No vertices belong to the patch of vertex {}", mne::placement_issue_tag(mne::PlacementIssue::EmptyCluster), nearest_data[p - 1].nearest);
                return FAIL;
            }
            if (q < nuse && vertno[q] == VertexIndex(nearest_data[p - 1].nearest)) { /* Some source space points may have been omitted since
                               * the patch information was computed */
                pinfo[q] = SourcePatch();
                pinfo[q]->vert = nearest_data[p - 1].nearest;
                this_patch = nearest_data + p - nave;
                pinfo[q]->memb_vert.resize(nave);
                for (k = 0; k < nave; k++) {
                    pinfo[q]->memb_vert[k] = this_patch[k].vert;
                    this_patch[k].patch = &(*pinfo[q]);
                }
                pinfo[q]->calculate_area(this);
                pinfo[q]->calculate_normal_stats(this);
                q++;
            }
            nave = 0;
        }
        nave++;
    }
    if (nave == 0) {
        mne::Log::critical("{} No vertices belong to the patch of vertex {}", mne::placement_issue_tag(mne::PlacementIssue::EmptyCluster), nearest_data[p - 1].nearest);
        return FAIL;
    }
    if (q < nuse && vertno[q] == VertexIndex(nearest_data[p - 1].nearest)) {
        pinfo[q] = SourcePatch();
        pinfo[q]->vert = nearest_data[p - 1].nearest;
        this_patch = nearest_data + p - nave;
        pinfo[q]->memb_vert.resize(nave);
        for (k = 0; k < nave; k++) {
            pinfo[q]->memb_vert[k] = this_patch[k].vert;
            this_patch[k].patch = &(*pinfo[q]);
        }
        pinfo[q]->calculate_area(this);
        pinfo[q]->calculate_normal_stats(this);
        q++;
    }
    mne::Log::info(" {}/{} [done]\n", q, nuse);

    patches = std::move(pinfo);

    return OK;
}

//=============================================================================================================

void SourceSpace::rearrange_source_space()
{
    int k;

    for (k = 0, nuse = 0; k < np; k++)
        if (inuse[k])
            nuse++;

    vertno.clear();
    vertno.reserve(static_cast<std::size_t>(nuse));
    for (k = 0; k < np; k++)
        if (inuse[k])
            vertno.emplace_back(k);
    if (!nearest.empty())
        add_patch_stats();
    return;
}

//=============================================================================================================

std::unique_ptr<SourceSpace> SourceSpace::create_source_space(int np)
/*
          * Create a new source space and all associated data
          */
{
    auto res = std::make_unique<SourceSpace>();
    res->np = np;
    if (np > 0) {
        res->rr = PointsT::Zero(np, 3);
        res->nn = NormalsT::Zero(np, 3);
        res->inuse = VectorXi::Zero(np);
        res->vertno.assign(static_cast<std::size_t>(np), VertexIndex(0));
    }
    res->nuse = 0;
    res->ntri = 0;
    res->tot_area = 0.0;

    res->nuse_tri = 0;

    res->sigma = -1.0;
    res->coord_frame = FIFFV_COORD_MRI;
    res->id = FIFFV_MNE_SURF_UNKNOWN;
    res->subject.clear();
    res->type = FIFFV_MNE_SPACE_SURFACE;

    res->dist = mne::FIFFSparseMatrix();
    res->dist_limit = -1.0;

    res->voxel_surf_RAS_t.reset();
    res->vol_dims[0] = res->vol_dims[1] = res->vol_dims[2] = 0;

    res->MRI_volume.clear();
    res->MRI_surf_RAS_RAS_t.reset();
    res->MRI_voxel_surf_RAS_t.reset();
    res->MRI_vol_dims[0] = res->MRI_vol_dims[1] = res->MRI_vol_dims[2] = 0;
    res->interpolator.reset();

    res->vol_geom.reset();
    res->mgh_tags.clear();

    res->cm[0] = res->cm[1] = res->cm[2] = 0.0;

    return res;
}

//=============================================================================================================

std::unique_ptr<SourceSpace> SourceSpace::load_surface(const std::filesystem::path& surf_file,
                                                       const std::filesystem::path& curv_file)
{
    return load_surface_geom(surf_file, curv_file, true, true);
}

//=============================================================================================================

std::unique_ptr<SourceSpace> SourceSpace::load_surface_geom(const std::filesystem::path& surf_file,
                                                            const std::filesystem::path& curv_file,
                                                            bool add_geometry,
                                                            bool check_too_many_neighbors)
/*
     * Load the surface and add the geometry information
     */
{
    std::unique_ptr<SourceSpace> s;
    std::vector<MGHReader::Tag> tags;
    Eigen::VectorXf curvs;
    PointsT verts;
    TrianglesT tris;

    if (read_triangle_file(surf_file,
                           verts,
                           tris,
                           &tags) == -1)
        return nullptr;

    if (!curv_file.empty()) {
        if (read_curvature_file(curv_file, curvs) == -1)
            return nullptr;
        if (curvs.size() != verts.rows()) {
            mne::Log::critical("Incorrect number of vertices in the curvature file.");
            return nullptr;
        }
    }

    s = std::make_unique<SourceSpace>(0);
    s->rr = std::move(verts);
    s->itris = std::move(tris);
    s->ntri = s->itris.rows();
    s->np = s->rr.rows();
    if (curvs.size() > 0) {
        s->curv = std::move(curvs);
    }
    s->val = Eigen::VectorXf::Zero(s->np);
    if (add_geometry) {
        if (check_too_many_neighbors) {
            if (s->add_geometry_info(true) != OK)
                return nullptr;
        } else {
            if (s->add_geometry_info2(true) != OK)
                return nullptr;
        }
    } else if (s->nn.rows() == 0) { /* Normals only */
        if (s->add_vertex_normals() != OK)
            return nullptr;
    } else
        s->add_triangle_data();
    s->nuse = s->np;
    s->inuse = Eigen::VectorXi::Ones(s->np);
    s->vertno = index_range<VertexIndex>(s->np);
    s->mgh_tags = std::move(tags);
    s->vol_geom = get_volume_geom_from_tag(s->mgh_tags);

    return s;
}

//=============================================================================================================

static std::optional<mne::Transform> make_voxel_ras_trans(const Eigen::Vector3f& r0,
                                                          const Eigen::Vector3f& x_ras,
                                                          const Eigen::Vector3f& y_ras,
                                                          const Eigen::Vector3f& z_ras,
                                                          const Eigen::Vector3f& voxel_size)
{
    Eigen::Matrix3f rot;
    rot.row(0) = x_ras.transpose() * voxel_size[0];
    rot.row(1) = y_ras.transpose() * voxel_size[1];
    rot.row(2) = z_ras.transpose() * voxel_size[2];

    return mne::Transform(FIFFV_MNE_COORD_MRI_VOXEL, FIFFV_COORD_MRI, rot, r0);
}

std::unique_ptr<SourceSpace> SourceSpace::make_volume_source_space(const MeshSurface& surf, float grid, float exclude, float mindist)
/*
     * Make a source space which covers the volume bounded by surf
     */
{
    Eigen::Vector3f minV, maxV, cm;
    int minn[3], maxn[3];
    float maxdist, dist;
    int k, c;
    std::unique_ptr<SourceSpace> sp;
    int np, nplane, nrow;
    int nneigh;
    int x, y, z;
    if (surf.np <= 0 || surf.rr.rows() != surf.np || !std::isfinite(grid) || grid <= 0.0f) {
        return nullptr;
    }
    /*
        * Figure out the grid size
        */
    cm.setZero();
    minV = maxV = surf.rr.row(0).transpose();

    for (k = 0; k < surf.np; k++) {
        Eigen::Vector3f node = surf.rr.row(k).transpose();
        cm += node;
        minV = minV.cwiseMin(node);
        maxV = maxV.cwiseMax(node);
    }
    cm /= static_cast<float>(surf.np);
    /*
       * Define the sphere which fits the surface
       */
    maxdist = 0.0;
    for (k = 0; k < surf.np; k++) {
        dist = (surf.rr.row(k).transpose() - cm).norm();
        if (dist > maxdist)
            maxdist = dist;
    }
    mne::Log::info("FreeSurferSurface CM = ({:6.1f} {:6.1f} {:6.1f}) mm\n", 1000 * cm[X], 1000 * cm[Y], 1000 * cm[Z]);
    mne::Log::info("FreeSurferSurface fits inside a sphere with radius {:6.1f} mm\n", 1000 * maxdist);
    mne::Log::info("FreeSurferSurface extent:\n\tx = {:6.1f} ... {:6.1f} mm\n\ty = {:6.1f} ... {:6.1f} mm\n\tz = {:6.1f} ... {:6.1f} mm\n", 1000 * minV[X], 1000 * maxV[X], 1000 * minV[Y], 1000 * maxV[Y], 1000 * minV[Z], 1000 * maxV[Z]);
    for (c = 0; c < 3; c++) {
        // Leave room for the bounding voxel and the final loop increment.
        const float extent = std::max(std::abs(minV[c]), std::abs(maxV[c])) / grid;
        if (!(static_cast<double>(extent) <= std::numeric_limits<int>::max() - 2)) {
            mne::Log::critical("Grid spacing is too small for the source-space axes.");
            return nullptr;
        }
        if (maxV[c] > 0)
            maxn[c] = floor(std::fabs(maxV[c]) / grid) + 1;
        else
            maxn[c] = -floor(std::fabs(maxV[c]) / grid) - 1;
        if (minV[c] > 0)
            minn[c] = floor(std::fabs(minV[c]) / grid) + 1;
        else
            minn[c] = -floor(std::fabs(minV[c]) / grid) - 1;
    }
    mne::Log::info("Grid extent:\n\tx = {:6.1f} ... {:6.1f} mm\n\ty = {:6.1f} ... {:6.1f} mm\n\tz = {:6.1f} ... {:6.1f} mm\n", 1000 * (minn[0] * grid), 1000 * (maxn[0] * grid), 1000 * (minn[1] * grid), 1000 * (maxn[1] * grid), 1000 * (minn[2] * grid), 1000 * (maxn[2] * grid));
    /*
       * Now make the initial grid
       */
    np = 1;
    for (c = 0; c < 3; c++) {
        const auto length = static_cast<std::int64_t>(maxn[c]) - minn[c] + 1;
        if (length <= 0 || length > std::numeric_limits<int>::max() / np) {
            mne::Log::critical("Grid dimensions exceed the source-space index range.");
            return nullptr;
        }
        np *= static_cast<int>(length);
    }
    nplane = (maxn[0] - minn[0] + 1) * (maxn[1] - minn[1] + 1);
    nrow = (maxn[0] - minn[0] + 1);
    sp = SourceSpace::create_source_space(np);
    sp->type = MNE_SOURCE_SPACE_VOLUME;
    sp->nneighbor_vert = Eigen::VectorXi::Constant(sp->np, NNEIGHBORS);
    sp->neighbor_vert.resize(sp->np);
    for (k = 0; k < sp->np; k++) {
        sp->inuse[k] = 1;
        sp->vertno[static_cast<std::size_t>(k)] = VertexIndex(k);
        sp->nn(k, 0) = sp->nn(k, 1) = 0.0; /* Source orientation is immaterial */
        sp->nn(k, 2) = 1.0;
        sp->neighbor_vert[k] = Eigen::VectorXi::Constant(NNEIGHBORS, -1);
        sp->nuse++;
    }
    for (k = 0, z = minn[2]; z <= maxn[2]; z++) {
        for (y = minn[1]; y <= maxn[1]; y++) {
            for (x = minn[0]; x <= maxn[0]; x++, k++) {
                sp->rr(k, 0) = x * grid;
                sp->rr(k, 1) = y * grid;
                sp->rr(k, 2) = z * grid;
                /*
             * Figure out the neighborhood:
             * 6-neighborhood first
             */
                Eigen::VectorXi& neigh = sp->neighbor_vert[k];
                if (z > minn[2])
                    neigh[0] = k - nplane;
                if (x < maxn[0])
                    neigh[1] = k + 1;
                if (y < maxn[1])
                    neigh[2] = k + nrow;
                if (x > minn[0])
                    neigh[3] = k - 1;
                if (y > minn[1])
                    neigh[4] = k - nrow;
                if (z < maxn[2])
                    neigh[5] = k + nplane;
                /*
             * Then the rest to complete the 26-neighborhood
             * First the plane below
             */
                if (z > minn[2]) {
                    if (x < maxn[0]) {
                        neigh[6] = k + 1 - nplane;
                        if (y < maxn[1])
                            neigh[7] = k + 1 + nrow - nplane;
                    }
                    if (y < maxn[1])
                        neigh[8] = k + nrow - nplane;
                    if (x > minn[0]) {
                        if (y < maxn[1])
                            neigh[9] = k - 1 + nrow - nplane;
                        neigh[10] = k - 1 - nplane;
                        if (y > minn[1])
                            neigh[11] = k - 1 - nrow - nplane;
                    }
                    if (y > minn[1]) {
                        neigh[12] = k - nrow - nplane;
                        if (x < maxn[0])
                            neigh[13] = k + 1 - nrow - nplane;
                    }
                }
                /*
             * Then the same plane
             */
                if (x < maxn[0] && y < maxn[1])
                    neigh[14] = k + 1 + nrow;
                if (x > minn[0]) {
                    if (y < maxn[1])
                        neigh[15] = k - 1 + nrow;
                    if (y > minn[1])
                        neigh[16] = k - 1 - nrow;
                }
                // MNE-C (and mne-python) repeat neighbour 13 here (k + 1 - nrow - nplane).
                if (y > minn[1] && x < maxn[0])
                    neigh[17] = k + 1 - nrow;
                /*
             * Finally one plane above
             */
                if (z < maxn[2]) {
                    if (x < maxn[0]) {
                        neigh[18] = k + 1 + nplane;
                        if (y < maxn[1])
                            neigh[19] = k + 1 + nrow + nplane;
                    }
                    if (y < maxn[1])
                        neigh[20] = k + nrow + nplane;
                    if (x > minn[0]) {
                        if (y < maxn[1])
                            neigh[21] = k - 1 + nrow + nplane;
                        neigh[22] = k - 1 + nplane;
                        if (y > minn[1])
                            neigh[23] = k - 1 - nrow + nplane;
                    }
                    if (y > minn[1]) {
                        neigh[24] = k - nrow + nplane;
                        if (x < maxn[0])
                            neigh[25] = k + 1 - nrow + nplane;
                    }
                }
            }
        }
    }
    mne::Log::info("{} sources before omitting any.\n", sp->nuse);
    /*
       * Exclude infeasible points
       */
    for (k = 0; k < sp->np; k++) {
        dist = (sp->rr.row(k).transpose() - cm).norm();
        if (dist < exclude || dist > maxdist) {
            sp->inuse[k] = 0;
            sp->nuse--;
        }
    }
    mne::Log::info("{} sources after omitting infeasible sources.\n", sp->nuse);
    {
        std::vector<std::unique_ptr<SourceSpace>> sp_vec;
        sp_vec.push_back(std::move(sp));
        if (filter_source_spaces(surf, mindist, mne::Transform(), sp_vec, nullptr) != OK) {
            return nullptr;
        }
        sp = std::move(sp_vec[0]);
    }
    mne::Log::info("{} sources remaining after excluding the sources outside the surface and less than {:6.1f} mm inside.\n", sp->nuse, 1000 * mindist);
    // vertno must list only the used points (MNE-C leaves it covering the full grid).
    {
        std::vector<VertexIndex> used;
        used.reserve(static_cast<std::size_t>(sp->nuse));
        for (k = 0; k < sp->np; k++)
            if (sp->inuse[k])
                used.emplace_back(k);
        sp->vertno = std::move(used);
    }
    /*
       * Omit unused vertices from the neighborhoods
       */
    mne::Log::info("Adjusting the neighborhood info...");
    for (k = 0; k < sp->np; k++) {
        Eigen::VectorXi& neigh = sp->neighbor_vert[k];
        nneigh = sp->nneighbor_vert[k];
        if (sp->inuse[k]) {
            for (c = 0; c < nneigh; c++)
                if (!sp->inuse[neigh[c]])
                    neigh[c] = -1;
        } else {
            for (c = 0; c < nneigh; c++)
                neigh[c] = -1;
        }
    }
    mne::Log::info("[done]\n");
    /*
     * Set up the volume data (needed for creating the interpolation matrix)
     */
    {
        Eigen::Vector3f r0(minn[0] * grid, minn[1] * grid, minn[2] * grid);
        Eigen::Vector3f voxel_size(grid, grid, grid);
        Eigen::Vector3f x_ras = Eigen::Vector3f::UnitX();
        Eigen::Vector3f y_ras = Eigen::Vector3f::UnitY();
        Eigen::Vector3f z_ras = Eigen::Vector3f::UnitZ();
        int width = (maxn[0] - minn[0] + 1);
        int height = (maxn[1] - minn[1] + 1);
        int depth = (maxn[2] - minn[2] + 1);

        sp->voxel_surf_RAS_t = make_voxel_ras_trans(r0, x_ras, y_ras, z_ras, voxel_size);
        if (!sp->voxel_surf_RAS_t || sp->voxel_surf_RAS_t->empty())
            return nullptr;

        sp->vol_dims[0] = width;
        sp->vol_dims[1] = height;
        sp->vol_dims[2] = depth;
        Eigen::Map<Eigen::Vector3f>(sp->voxel_size) = voxel_size;
    }

    return sp;
}

//=============================================================================================================

int SourceSpace::filter_source_spaces(const MeshSurface& bounding, float limit, const mne::Transform& mri_head_t, std::vector<std::unique_ptr<SourceSpace>>& spaces, std::ostream* filtered)
/*
     * Remove all source space points closer to the surface than a given limit
     */
{
    // The inside test sums the solid angles of the triangles; compute them for a surface that comes without
    std::optional<MeshSurface> completed;
    if (std::ssize(bounding.tris) != bounding.ntri) {
        completed.emplace(bounding);
        completed->type = MNE_SOURCE_SPACE_SURFACE; // a bounding surface, whatever its caller set
        completed->add_triangle_data();
    }
    const MeshSurface& surf = completed ? *completed : bounding;
    SourceSpace* s;
    int k, p1, p2;
    Eigen::Vector3f r1;
    float mindist, dist;
    int omit, omit_outside;
    double tot_angle;
    int nspace = static_cast<int>(spaces.size());

    if (spaces[0]->coord_frame == FIFFV_COORD_HEAD && mri_head_t.empty()) {
        mne::Log::critical("{} Source spaces are in head coordinates and no coordinate transform was provided!", mne::placement_issue_tag(mne::PlacementIssue::MissingTransform));
        return FAIL;
    }
    /*
        * How close are the source points to the surface?
        */
    mne::Log::info("Source spaces are in ");
    if (spaces[0]->coord_frame == FIFFV_COORD_HEAD)
        mne::Log::info("head coordinates.\n");
    else if (spaces[0]->coord_frame == FIFFV_COORD_MRI)
        mne::Log::info("MRI coordinates.\n");
    else
        mne::Log::warning("{} unknown ({}) coordinates.\n", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch), spaces[0]->coord_frame);
    mne::Log::info("Checking that the sources are inside the bounding surface ");
    if (limit > 0.0)
        mne::Log::info("and at least {:6.1f} mm away", 1000 * limit);
    mne::Log::info(" (will take a few...)\n");
    omit = 0;
    omit_outside = 0;
    for (k = 0; k < nspace; k++) {
        s = spaces[k].get();
        for (p1 = 0; p1 < s->np; p1++)
            if (s->inuse[p1]) {
                r1 = s->rr.row(p1).transpose(); /* mne::Transform the point to MRI coordinates */
                if (s->coord_frame == FIFFV_COORD_HEAD)
                    mne::Transform::apply_inverse_trans(r1.data(), mri_head_t, FIFFV_MOVE);
                /*
                * Check that the source is inside the inner skull surface
                */
                tot_angle = surf.sum_solids(r1) / (4 * std::numbers::pi);
                if (std::fabs(tot_angle - 1.0) > 1e-5) {
                    omit_outside++;
                    s->inuse[p1] = 0;
                    s->nuse--;
                    if (filtered)
                        *filtered << std::format("{:10.3f} {:10.3f} {:10.3f}\n", 1000 * r1[X], 1000 * r1[Y], 1000 * r1[Z]);
                } else if (limit > 0.0) {
                    /*
                        * Check the distance limit
                        */
                    mindist = 1.0;
                    for (p2 = 0; p2 < surf.np; p2++) {
                        dist = (surf.rr.row(p2).transpose() - r1).norm();
                        if (dist < mindist)
                            mindist = dist;
                    }
                    if (mindist < limit) {
                        omit++;
                        s->inuse[p1] = 0;
                        s->nuse--;
                        if (filtered)
                            *filtered << std::format("{:10.3f} {:10.3f} {:10.3f}\n", 1000 * r1[X], 1000 * r1[Y], 1000 * r1[Z]);
                    }
                }
            }
    }
    if (omit_outside > 0)
        mne::Log::info("{} source space points omitted because they are outside the inner skull surface.\n", omit_outside);
    if (omit > 0)
        mne::Log::info("{} source space points omitted because of the {:6.1f}-mm distance limit.\n", omit, 1000 * limit);
    mne::Log::info("Thank you for waiting.\n");
    return OK;
}


//=============================================================================================================

int SourceSpace::filter_source_spaces(float limit, const std::filesystem::path& bemfile, const mne::Transform& mri_head_t, std::vector<std::unique_ptr<SourceSpace>>& spaces, std::ostream* filtered, bool use_threads)
/*
          * Remove all source space points closer to the surface than a given limit
          */
{
    std::shared_ptr<MeshSurface> surf;
    int k;
    const unsigned int nproc = std::thread::hardware_concurrency();
    int nspace = static_cast<int>(spaces.size());

    if (bemfile.empty())
        return OK;

    {
        auto rawSurf = MeshSurface::read_bem_surface(bemfile, FIFFV_BEM_SURF_ID_BRAIN, false);
        if (!rawSurf) {
            mne::Log::critical("BEM model does not have the inner skull triangulation!");
            return FAIL;
        }
        surf.reset(rawSurf.release());
    }
    /*
     * How close are the source points to the surface?
     */
    mne::Log::info("Source spaces are in ");
    if (spaces[0]->coord_frame == FIFFV_COORD_HEAD)
        mne::Log::info("head coordinates.\n");
    else if (spaces[0]->coord_frame == FIFFV_COORD_MRI)
        mne::Log::info("MRI coordinates.\n");
    else
        mne::Log::warning("{} unknown ({}) coordinates.\n", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch), spaces[0]->coord_frame);
    mne::Log::info("Checking that the sources are inside the inner skull ");
    if (limit > 0.0)
        mne::Log::info("and at least {:6.1f} mm away", 1000 * limit);
    mne::Log::info(" (will take a few...)\n");
    if (nproc < 2 || nspace == 1 || !use_threads) {
        /*
        * This is the conventional calculation
        */
        for (k = 0; k < nspace; k++) {
            auto a_ptr = std::make_unique<FilterThreadArg>();
            a_ptr->s = spaces[k].get();
            a_ptr->mri_head_t = std::make_unique<mne::Transform>(mri_head_t);
            a_ptr->surf = surf;
            a_ptr->limit = limit;
            a_ptr->filtered = filtered;
            filter_source_space(a_ptr.get());
            spaces[k]->rearrange_source_space();
        }
    } else {
        /*
        * Calculate all (both) source spaces simultaneously
        */
        std::vector<FilterThreadArg*> args;
        // Each thread logs into its own buffer; they are joined in space order like the serial path.
        std::vector<std::ostringstream> logs(spaces.size());

        std::vector<std::unique_ptr<FilterThreadArg>> arg_owners;
        for (k = 0; k < nspace; k++) {
            auto a_ptr = std::make_unique<FilterThreadArg>();
            a_ptr->s = spaces[k].get();
            a_ptr->mri_head_t = std::make_unique<mne::Transform>(mri_head_t);
            a_ptr->surf = surf;
            a_ptr->limit = limit;
            a_ptr->filtered = filtered ? &logs[static_cast<std::size_t>(k)] : nullptr;
            args.push_back(a_ptr.get());
            arg_owners.push_back(std::move(a_ptr));
        }
        /*
        * Ready to start the threads & Wait for them to complete
        */
        {
            std::vector<std::jthread> threads;
            threads.reserve(args.size());
            for (FilterThreadArg* arg : args)
                threads.emplace_back(filter_source_space, arg);
        }
        if (filtered) {
            for (const std::ostringstream& log : logs)
                *filtered << log.view();
        }

        for (k = 0; k < nspace; k++) {
            spaces[k]->rearrange_source_space();
        }
    }
    mne::Log::info("Thank you for waiting.\n\n");

    return OK;
}

//=============================================================================================================

int SourceSpace::read_source_spaces(const std::filesystem::path& name, std::vector<std::unique_ptr<SourceSpace>>& spaces)
/*
 * Read source spaces from a FIFF file
 */
{
    FIFFStream stream(name);

    std::vector<std::unique_ptr<SourceSpace>> local_spaces;
    std::unique_ptr<SourceSpace> new_space;
    std::vector<std::shared_ptr<FIFFDirNode>> sources;
    std::shared_ptr<FIFFDirNode> node;
    std::optional<FIFFTag> t_pTag;
    int j, k, p, q;
    int ntri;

    if (!stream.open()) {
        stream.close();
        return FIFF_FAIL;
    }

    sources = stream.dirtree()->dir_tree_find(FIFFB_MNE_SOURCE_SPACE);
    if (sources.size() == 0) {
        mne::Log::critical("No source spaces available here");
        stream.close();
        return FIFF_FAIL;
    }
    for (j = 0; j < std::ssize(sources); j++) {
        new_space = SourceSpace::create_source_space(0);
        node = sources[j];
        /*
            * Get the mandatory data first
            */
        if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NPOINTS); !t_pTag) {
            stream.close();
            return FIFF_FAIL;
        }
        new_space->np = *t_pTag->to_int();
        if (new_space->np == 0) {
            mne::Log::critical("No points in this source space");
            stream.close();
            return FIFF_FAIL;
        }
        if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_POINTS); !t_pTag) {
            stream.close();
            return FIFF_FAIL;
        }
        MatrixXf tmp_rr = t_pTag->to_float_matrix().transpose();
        new_space->rr = tmp_rr;
        if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NORMALS); !t_pTag) {
            stream.close();
            return FIFF_FAIL;
        }
        MatrixXf tmp_nn = t_pTag->to_float_matrix().transpose();
        new_space->nn = tmp_nn;
        if (t_pTag = node->find_tag(stream, FIFF_MNE_COORD_FRAME); !t_pTag) {
            new_space->coord_frame = FIFFV_COORD_MRI;
        } else {
            new_space->coord_frame = *t_pTag->to_int();
        }
        if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_ID); t_pTag) {
            new_space->id = *t_pTag->to_int();
        }
        if (t_pTag = node->find_tag(stream, FIFF_SUBJ_HIS_ID); t_pTag) {
            new_space->subject = t_pTag->to_string();
        }
        if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_TYPE); t_pTag) {
            new_space->type = *t_pTag->to_int();
        }
        ntri = 0;
        if (t_pTag = node->find_tag(stream, FIFF_BEM_SURF_NTRI); t_pTag) {
            ntri = *t_pTag->to_int();
        } else if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NTRI); t_pTag) {
            ntri = *t_pTag->to_int();
        }
        if (ntri > 0) {
            if (t_pTag = node->find_tag(stream, FIFF_BEM_SURF_TRIANGLES); !t_pTag) {
                if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_TRIANGLES); !t_pTag) {
                    stream.close();
                    return FIFF_FAIL;
                }
            }

            MatrixXi tmp_itris = t_pTag->to_int_matrix().transpose();
            tmp_itris.array() -= 1;
            new_space->itris = tmp_itris;
            new_space->ntri = ntri;
        }
        if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NUSE); !t_pTag) {
            if (new_space->type == FIFFV_MNE_SPACE_VOLUME) {
                /*
                    * Use all
                    */
                new_space->nuse = new_space->np;
                new_space->inuse = Eigen::VectorXi::Ones(new_space->nuse);
                new_space->vertno = index_range<VertexIndex>(new_space->nuse);
            } else {
                /*
                    * None in use
                    * NOTE: The consequences of this change have to be evaluated carefully
                    */
                new_space->nuse = 0;
                new_space->inuse = Eigen::VectorXi::Zero(new_space->np);
                new_space->vertno.clear();
            }
        } else {
            new_space->nuse = *t_pTag->to_int();
            if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_SELECTION); !t_pTag) {
                stream.close();
                return FIFF_FAIL;
            }

            {
                Eigen::Map<const Eigen::VectorXi> inuseMap(t_pTag->to_int(), new_space->np);
                new_space->inuse = inuseMap;
            }
            new_space->vertno.clear();
            new_space->vertno.reserve(static_cast<std::size_t>(std::max(new_space->nuse, 0)));
            for (k = 0; k < new_space->np; k++) {
                if (new_space->inuse[k])
                    new_space->vertno.emplace_back(k);
            }
            /*
                * Selection triangulation
                */
            ntri = 0;
            if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NUSE_TRI); t_pTag) {
                ntri = *t_pTag->to_int();
            }
            if (ntri > 0) {
                if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_USE_TRIANGLES); !t_pTag) {
                    stream.close();
                    return FIFF_FAIL;
                }

                MatrixXi tmp_itris = t_pTag->to_int_matrix().transpose();
                tmp_itris.array() -= 1;
                new_space->use_itris = tmp_itris;
                new_space->nuse_tri = ntri;
            }
            /*
                * The patch information becomes relevant here
                */
            if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NEAREST); t_pTag) {
                Eigen::Map<const Eigen::VectorXi> nearestMap(t_pTag->to_int(), new_space->np);
                new_space->nearest.resize(new_space->np);
                for (k = 0; k < new_space->np; k++) {
                    new_space->nearest[k].vert = k;
                    new_space->nearest[k].nearest = nearestMap[k];
                    new_space->nearest[k].patch = nullptr;
                }

                if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NEAREST_DIST); !t_pTag) {
                    stream.close();
                    return FIFF_FAIL;
                }
                Eigen::Map<const Eigen::VectorXf> nearestDistMap(t_pTag->to_float(), new_space->np);
                for (k = 0; k < new_space->np; k++) {
                    new_space->nearest[k].dist = nearestDistMap[k];
                }
            }
            /*
            * We may have the distance matrix
            */
            if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_DIST_LIMIT); t_pTag) {
                new_space->dist_limit = *t_pTag->to_float();
                if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_DIST); t_pTag) {
                    auto dist_lower = FIFFSparseMatrix::fiff_get_float_sparse_matrix(*t_pTag);
                    if (!dist_lower) {
                        stream.close();
                        return FIFF_FAIL;
                    }
                    auto dist_full = dist_lower->mne_add_upper_triangle_rcs();
                    if (!dist_full) {
                        stream.close();
                        return FIFF_FAIL;
                    }
                    new_space->dist = std::move(*dist_full);
                } else
                    new_space->dist_limit = 0.0;
            }
        }
        /*
            * For volume source spaces we might have the neighborhood information
            */
        if (new_space->type == FIFFV_MNE_SPACE_VOLUME) {
            int ntot, nvert, ntot_count, nneigh;

            Eigen::VectorXi neighborsVec;
            Eigen::VectorXi nneighborsVec;
            ntot = nvert = 0;
            if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NEIGHBORS); t_pTag) {
                ntot = static_cast<int>(t_pTag->size() / sizeof(fiff_int_t));
                neighborsVec = Eigen::Map<const Eigen::VectorXi>(t_pTag->to_int(), ntot);
            }
            if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NNEIGHBORS); t_pTag) {
                nvert = static_cast<int>(t_pTag->size() / sizeof(fiff_int_t));
                nneighborsVec = Eigen::Map<const Eigen::VectorXi>(t_pTag->to_int(), nvert);
            }
            if (neighborsVec.size() > 0 && nneighborsVec.size() > 0) {
                if (nvert != new_space->np) {
                    mne::Log::critical("Inconsistent neighborhood data in file.");
                    stream.close();
                    return FIFF_FAIL;
                }
                for (k = 0, ntot_count = 0; k < nvert; k++)
                    ntot_count += nneighborsVec[k];
                if (ntot_count != ntot) {
                    mne::Log::critical("Inconsistent neighborhood data in file.");
                    stream.close();
                    return FIFF_FAIL;
                }
                new_space->nneighbor_vert = Eigen::VectorXi::Zero(nvert);
                new_space->neighbor_vert.resize(nvert);
                for (k = 0, q = 0; k < nvert; k++) {
                    new_space->nneighbor_vert[k] = nneigh = nneighborsVec[k];
                    new_space->neighbor_vert[k] = Eigen::VectorXi(nneigh);
                    for (p = 0; p < nneigh; p++, q++)
                        new_space->neighbor_vert[k][p] = neighborsVec[q];
                }
            }
            /*
                * There might be a coordinate transformation and dimensions
                */
            new_space->voxel_surf_RAS_t = read_trans(stream, node, FIFFV_MNE_COORD_MRI_VOXEL, FIFFV_MNE_COORD_SURFACE_RAS).value_or(mne::Transform());
            if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_VOXEL_DIMS); t_pTag) {
                Eigen::Map<const Eigen::Vector3i> volDimsMap(t_pTag->to_int());
                Eigen::Map<Eigen::Vector3i>(new_space->vol_dims) = volDimsMap;
            }
            {
                std::vector<std::shared_ptr<FIFFDirNode>> mris = node->dir_tree_find(FIFFB_MNE_PARENT_MRI_FILE);

                if (mris.size() == 0) { /* The old way */
                    new_space->MRI_surf_RAS_RAS_t = read_trans(stream, node, FIFFV_MNE_COORD_SURFACE_RAS, FIFFV_MNE_COORD_RAS).value_or(mne::Transform());
                    if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_MRI_FILE); t_pTag) {
                        new_space->MRI_volume = t_pTag->to_string();
                    }
                    if (t_pTag = node->find_tag(stream, FIFF_MNE_SOURCE_SPACE_INTERPOLATOR); t_pTag) {
                        new_space->interpolator = std::move(*FIFFSparseMatrix::fiff_get_float_sparse_matrix(*t_pTag));
                    }
                } else {
                    if (t_pTag = mris[0]->find_tag(stream, FIFF_MNE_FILE_NAME); t_pTag) {
                        new_space->MRI_volume = t_pTag->to_string();
                    }
                    new_space->MRI_surf_RAS_RAS_t = read_trans(stream, mris[0], FIFFV_MNE_COORD_SURFACE_RAS, FIFFV_MNE_COORD_RAS).value_or(mne::Transform());
                    new_space->MRI_voxel_surf_RAS_t = read_trans(stream, mris[0], FIFFV_MNE_COORD_MRI_VOXEL, FIFFV_MNE_COORD_SURFACE_RAS).value_or(mne::Transform());

                    if (t_pTag = mris[0]->find_tag(stream, FIFF_MNE_SOURCE_SPACE_INTERPOLATOR); t_pTag) {
                        new_space->interpolator = std::move(*FIFFSparseMatrix::fiff_get_float_sparse_matrix(*t_pTag));
                    }
                    if (t_pTag = mris[0]->find_tag(stream, FIFF_MRI_WIDTH); t_pTag) {
                        new_space->MRI_vol_dims[0] = *t_pTag->to_int();
                    }
                    if (t_pTag = mris[0]->find_tag(stream, FIFF_MRI_HEIGHT); t_pTag) {
                        new_space->MRI_vol_dims[1] = *t_pTag->to_int();
                    }
                    if (t_pTag = mris[0]->find_tag(stream, FIFF_MRI_DEPTH); t_pTag) {
                        new_space->MRI_vol_dims[2] = *t_pTag->to_int();
                    }
                }
            }
        }
        new_space->add_triangle_data();
        local_spaces.push_back(std::move(new_space));
    }
    stream.close();

    spaces = std::move(local_spaces);

    return FIFF_OK;
}

//=============================================================================================================

int SourceSpace::transform_source_spaces_to(int coord_frame, const mne::Transform& t, std::vector<std::unique_ptr<SourceSpace>>& spaces)
/*
 * Facilitate the transformation of the source spaces
 */
{
    SourceSpace* s;
    int k;
    int nspace = static_cast<int>(spaces.size());

    for (k = 0; k < nspace; k++) {
        s = spaces[k].get();
        if (s->coord_frame != coord_frame) {
            if (!t.empty()) {
                if (s->coord_frame == t.from && t.to == coord_frame) {
                    if (s->transform_source_space(t) != OK)
                        return FAIL;
                } else if (s->coord_frame == t.to && t.from == coord_frame) {
                    mne::Transform my_t = t.inverted();
                    if (s->transform_source_space(my_t) != OK) {
                        return FAIL;
                    }
                } else {
                    mne::Log::critical("{} Could not transform a source space because of transformation incompatibility.", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch));
                    return FAIL;
                }
            } else {
                mne::Log::critical("{} Could not transform a source space because of missing coordinate transformation.", mne::placement_issue_tag(mne::PlacementIssue::MissingTransform));
                return FAIL;
            }
        }
    }
    return OK;
}

//=============================================================================================================

#define LH_LABEL_TAG "-lh.label"
#define RH_LABEL_TAG "-rh.label"

int SourceSpace::restrict_sources_to_labels(std::vector<std::unique_ptr<SourceSpace>>& spaces, const std::vector<std::filesystem::path>& labels, int nlabel)
/*
 * Pick only sources within a label
 */
{
    SourceSpace* lh = nullptr;
    SourceSpace* rh = nullptr;
    SourceSpace* sp;
    Eigen::VectorXi lh_inuse;
    Eigen::VectorXi rh_inuse;
    Eigen::VectorXi* inuse = nullptr;
    int k;
    int nspace = static_cast<int>(spaces.size());

    if (nlabel == 0)
        return OK;

    for (k = 0; k < nspace; k++) {
        if (spaces[k]->is_left_hemi()) {
            lh = spaces[k].get();
            lh_inuse = Eigen::VectorXi::Zero(lh->np);
        } else {
            rh = spaces[k].get();
            rh_inuse = Eigen::VectorXi::Zero(rh->np);
        }
    }
    /*
       * Go through each label file
       */
    for (k = 0; k < nlabel; k++) {
        /*
         * Which hemi?
         */
        const std::string labelName = mne::utf8_from_path(labels[k]);
        if (labelName.find(LH_LABEL_TAG) != std::string::npos) { //strstr(labels[k],LH_LABEL_TAG) != NULL) {
            sp = lh;
            inuse = &lh_inuse;
        } else if (labelName.find(RH_LABEL_TAG) != std::string::npos) { //strstr(labels[k],RH_LABEL_TAG) != NULL) {
            sp = rh;
            inuse = &rh_inuse;
        } else {
            mne::Log::warning("\tWarning: cannot assign label file {} to a hemisphere.\n", mne::utf8_from_path(labels[k]));
            continue;
        }
        if (sp) {
            const std::optional<Eigen::VectorXi> sel = read_label(labels[k]);
            if (!sel) {
                return FAIL;
            }
            for (const int vertex : *sel) {
                if (vertex >= 0 && vertex < sp->np)
                    (*inuse)[vertex] = sp->inuse[vertex];
                else
                    mne::Log::warning("{} vertex number out of range in {} ({} vs {})\n", mne::placement_issue_tag(mne::PlacementIssue::VertexNotInSourceSpace), mne::utf8_from_path(labels[k]), vertex, sp->np);
            }
            mne::Log::info("Processed label file {}\n", mne::utf8_from_path(labels[k]));
        }
    }
    if (lh)
        lh->update_inuse(std::move(lh_inuse));
    if (rh)
        rh->update_inuse(std::move(rh_inuse));
    return OK;
}

//=============================================================================================================

std::optional<Eigen::VectorXi> SourceSpace::read_label(const std::filesystem::path& label)
{
    std::ifstream in(label);
    if (!in) {
        mne::Log::critical("Cannot open label file {}", mne::utf8_from_path(label));
        return std::nullopt;
    }
    if (in.get() != '#') {
        mne::Log::critical("Label file {} does not start correctly.", mne::utf8_from_path(label));
        return std::nullopt;
    }
    in.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
    int nlabel = 0;
    if (!(in >> nlabel) || nlabel < 0) {
        mne::Log::critical("Could not read the number of labelled points.");
        return std::nullopt;
    }
    Eigen::VectorXi sel(nlabel);
    float coordinate = 0.0f;
    for (int k = 0; k < nlabel; k++) {
        if (!(in >> sel[k] >> coordinate >> coordinate >> coordinate >> coordinate)) {
            mne::Log::critical("Could not read label point # {}", k + 1);
            return std::nullopt;
        }
    }
    return sel;
}

//=============================================================================================================

int SourceSpace::writeVolumeInfo(FIFFStream& stream, bool selected_only) const
{
    int ntot, nvert;
    int nneigh;
    int k, p;

    if (type != FIFFV_MNE_SPACE_VOLUME)
        return OK;
    if (neighbor_vert.empty() || nneighbor_vert.size() == 0)
        return OK;

    Eigen::VectorXi nneighbors;
    Eigen::VectorXi neighbors;

    if (selected_only) {
        Eigen::VectorXi inuse_map = Eigen::VectorXi::Constant(np, -1);
        for (k = 0, p = 0, ntot = 0; k < np; k++) {
            if (inuse[k]) {
                ntot += nneighbor_vert[k];
                inuse_map[k] = p++;
            }
        }
        nneighbors.resize(nuse);
        neighbors.resize(ntot);
        for (k = 0, nvert = 0, ntot = 0; k < np; k++) {
            if (inuse[k]) {
                const Eigen::VectorXi& neigh = neighbor_vert[k];
                nneigh = nneighbor_vert[k];
                nneighbors[nvert++] = nneigh;
                for (p = 0; p < nneigh; p++)
                    neighbors[ntot++] = neigh[p] < 0 ? -1 : inuse_map[neigh[p]];
            }
        }
    } else {
        for (k = 0, ntot = 0; k < np; k++)
            ntot += nneighbor_vert[k];
        nneighbors.resize(np);
        neighbors.resize(ntot);
        nvert = np;
        for (k = 0, ntot = 0; k < np; k++) {
            const Eigen::VectorXi& neigh = neighbor_vert[k];
            nneigh = nneighbor_vert[k];
            nneighbors[k] = nneigh;
            for (p = 0; p < nneigh; p++)
                neighbors[ntot++] = neigh[p];
        }
    }

    stream.write_int(FIFF_MNE_SOURCE_SPACE_NNEIGHBORS, nneighbors.data(), nvert);
    stream.write_int(FIFF_MNE_SOURCE_SPACE_NEIGHBORS, neighbors.data(), ntot);

    if (!selected_only) {
        if (voxel_surf_RAS_t && !voxel_surf_RAS_t->empty()) {
            stream.write_coord_trans(*voxel_surf_RAS_t);
            stream.write_int(FIFF_MNE_SOURCE_SPACE_VOXEL_DIMS, vol_dims, 3);
        }
        // Always a parent-MRI block, as MNE-Python writes and requires it. Without an MRI, the grid is the volume:
        // its voxel transform, its dimensions, an identity surface-RAS to RAS transform and an empty interpolator.
        const bool hasMri = interpolator && !MRI_volume.empty();
        stream.start_block(FIFFB_MNE_PARENT_MRI_FILE);
        if (MRI_surf_RAS_RAS_t && !MRI_surf_RAS_RAS_t->empty())
            stream.write_coord_trans(*MRI_surf_RAS_RAS_t);
        else
            stream.write_coord_trans(mne::Transform(FIFFV_COORD_MRI, FIFFV_MNE_COORD_RAS, Eigen::Matrix3f::Identity(),
                                                    Eigen::Vector3f::Zero()));
        if (hasMri && MRI_voxel_surf_RAS_t && !MRI_voxel_surf_RAS_t->empty())
            stream.write_coord_trans(*MRI_voxel_surf_RAS_t);
        else if (voxel_surf_RAS_t && !voxel_surf_RAS_t->empty())
            stream.write_coord_trans(*voxel_surf_RAS_t);
        if (hasMri)
            stream.write_string(FIFF_MNE_FILE_NAME, MRI_volume);
        const bool mriDims = hasMri && MRI_vol_dims[0] > 0 && MRI_vol_dims[1] > 0 && MRI_vol_dims[2] > 0;
        const int* dims = mriDims ? MRI_vol_dims : vol_dims;
        if (hasMri) {
            stream.write_float_sparse_rcs(FIFF_MNE_SOURCE_SPACE_INTERPOLATOR, interpolator->eigen());
        } else {
            const Eigen::SparseMatrix<float> none(static_cast<Eigen::Index>(dims[0]) * dims[1] * dims[2], np);
            stream.write_float_sparse_rcs(FIFF_MNE_SOURCE_SPACE_INTERPOLATOR, none);
        }
        if (dims[0] > 0 && dims[1] > 0 && dims[2] > 0) {
            stream.write_int(FIFF_MRI_WIDTH, &dims[0]);
            stream.write_int(FIFF_MRI_HEIGHT, &dims[1]);
            stream.write_int(FIFF_MRI_DEPTH, &dims[2]);
        }
        stream.end_block(FIFFB_MNE_PARENT_MRI_FILE);
    } else {
        if (interpolator && !MRI_volume.empty()) {
            stream.write_string(FIFF_MNE_SOURCE_SPACE_MRI_FILE, MRI_volume);
            mne::Log::critical("Cannot write the interpolator for selection yet");
            return FAIL;
        }
    }
    return OK;
}

//=============================================================================================================

int SourceSpace::writeToStream(FIFFStream& stream, bool selected_only) const
{
    int p, pp;

    if (np <= 0) {
        mne::Log::critical("No points in the source space being saved");
        return FIFF_FAIL;
    }

    stream.start_block(FIFFB_MNE_SOURCE_SPACE);

    if (type != FIFFV_MNE_SPACE_UNKNOWN)
        stream.write_int(FIFF_MNE_SOURCE_SPACE_TYPE, &type);
    if (id != FIFFV_MNE_SURF_UNKNOWN)
        stream.write_int(FIFF_MNE_SOURCE_SPACE_ID, &id);
    if (!subject.empty()) {
        stream.write_string(FIFF_SUBJ_HIS_ID, subject);
    }

    stream.write_int(FIFF_MNE_COORD_FRAME, &coord_frame);

    if (selected_only) {
        if (nuse == 0) {
            mne::Log::critical("No vertices in use. Cannot write active-only vertices from this source space");
            return FIFF_FAIL;
        }

        Eigen::MatrixXf sel(nuse, 3);
        stream.write_int(FIFF_MNE_SOURCE_SPACE_NPOINTS, &nuse);

        for (p = 0, pp = 0; p < np; p++) {
            if (inuse[p]) {
                sel.row(pp) = rr.row(p);
                pp++;
            }
        }
        stream.write_float_matrix(FIFF_MNE_SOURCE_SPACE_POINTS, sel);

        for (p = 0, pp = 0; p < np; p++) {
            if (inuse[p]) {
                sel.row(pp) = nn.row(p);
                pp++;
            }
        }
        stream.write_float_matrix(FIFF_MNE_SOURCE_SPACE_NORMALS, sel);
    } else {
        stream.write_int(FIFF_MNE_SOURCE_SPACE_NPOINTS, &np);
        stream.write_float_matrix(FIFF_MNE_SOURCE_SPACE_POINTS, Eigen::MatrixXf(rr));
        stream.write_float_matrix(FIFF_MNE_SOURCE_SPACE_NORMALS, Eigen::MatrixXf(nn));

        if (nuse > 0 && inuse.size() > 0) {
            stream.write_int(FIFF_MNE_SOURCE_SPACE_SELECTION, inuse.data(), np);
            stream.write_int(FIFF_MNE_SOURCE_SPACE_NUSE, &nuse);
        }

        if (ntri > 0) {
            stream.write_int(FIFF_MNE_SOURCE_SPACE_NTRI, &ntri);
            Eigen::MatrixXi file_tris = itris.array() + 1;
            stream.write_int_matrix(FIFF_MNE_SOURCE_SPACE_TRIANGLES, file_tris);
        }

        if (nuse_tri > 0) {
            stream.write_int(FIFF_MNE_SOURCE_SPACE_NUSE_TRI, &nuse_tri);
            Eigen::MatrixXi file_use_tris = use_itris.array() + 1;
            stream.write_int_matrix(FIFF_MNE_SOURCE_SPACE_USE_TRIANGLES, file_use_tris);
        }

        if (!nearest.empty()) {
            Eigen::VectorXi nearest_v(np);
            Eigen::VectorXf nearest_dist_v(np);

            std::sort(const_cast<std::vector<NearestSource>&>(nearest).begin(),
                      const_cast<std::vector<NearestSource>&>(nearest).end(),
                      [](const NearestSource& a, const NearestSource& b) { return a.vert < b.vert; });
            for (p = 0; p < np; p++) {
                nearest_v[p] = nearest[p].nearest;
                nearest_dist_v[p] = nearest[p].dist;
            }

            stream.write_int(FIFF_MNE_SOURCE_SPACE_NEAREST, nearest_v.data(), np);
            stream.write_float(FIFF_MNE_SOURCE_SPACE_NEAREST_DIST, nearest_dist_v.data(), np);
        }

        if (!dist.empty()) {
            auto m = dist.pickLowerTriangleRcs();
            if (!m)
                return FIFF_FAIL;
            stream.write_float_sparse_rcs(FIFF_MNE_SOURCE_SPACE_DIST, m->eigen());
            stream.write_float(FIFF_MNE_SOURCE_SPACE_DIST_LIMIT, &dist_limit);
        }
    }

    if (writeVolumeInfo(stream, selected_only) != OK)
        return FIFF_FAIL;

    stream.end_block(FIFFB_MNE_SOURCE_SPACE);
    return FIFF_OK;
}

//=============================================================================================================

/**
 * Helper: generate vertices of a unit icosahedron subdivided to the given grade.
 * Grade 0 = 12 vertices (icosahedron), grade N = 10 * 4^N + 2 vertices.
 */
static Eigen::MatrixX3f generateIcoVertices(int grade)
{
    // The standard icosahedron of MNE-C's icos.fif (poles on z, a vertex on +x), so that the
    // subdivisions match the ico-N source spaces of MNE-C and mne-python.
    const float z = 1.0f / std::sqrt(5.0f);
    const float r = 2.0f * z;
    std::vector<Eigen::Vector3f> verts = {{0, 0, 1}};
    for (int k = 0; k < 5; ++k)
        verts.emplace_back(r * std::cos(0.4f * EIGEN_PI * k), r * std::sin(0.4f * EIGEN_PI * k), z);
    for (int k = 0; k < 5; ++k)
        verts.emplace_back(r * std::cos(0.4f * EIGEN_PI * k - 0.2f * EIGEN_PI), r * std::sin(0.4f * EIGEN_PI * k - 0.2f * EIGEN_PI), -z);
    verts.emplace_back(0, 0, -1);

    std::vector<std::array<int, 3>> faces = {
        {0, 3, 4}, {0, 4, 5}, {0, 5, 1}, {0, 1, 2}, {0, 2, 3}, {3, 2, 8}, {3, 8, 9}, {3, 9, 4}, {4, 9, 10}, {4, 10, 5}, {5, 10, 6}, {5, 6, 1}, {1, 6, 7}, {1, 7, 2}, {2, 7, 8}, {8, 11, 9}, {9, 11, 10}, {10, 11, 6}, {6, 11, 7}, {7, 11, 8}};

    // Subdivide
    for (int g = 0; g < grade; ++g) {
        std::map<std::pair<int, int>, int> midpointCache;
        std::vector<std::array<int, 3>> newFaces;

        auto getMidpoint = [&](int i1, int i2) -> int {
            auto key = std::make_pair(std::min(i1, i2), std::max(i1, i2));
            auto it = midpointCache.find(key);
            if (it != midpointCache.end())
                return it->second;
            Eigen::Vector3f mid = (verts[i1] + verts[i2]).normalized();
            int idx = static_cast<int>(verts.size());
            verts.push_back(mid);
            midpointCache[key] = idx;
            return idx;
        };

        for (const auto& f : faces) {
            int a = getMidpoint(f[0], f[1]);
            int b = getMidpoint(f[1], f[2]);
            int c = getMidpoint(f[2], f[0]);
            newFaces.push_back({f[0], a, c});
            newFaces.push_back({f[1], b, a});
            newFaces.push_back({f[2], c, b});
            newFaces.push_back({a, b, c});
        }
        faces = newFaces;
    }

    Eigen::MatrixX3f result(static_cast<int>(verts.size()), 3);
    for (int i = 0; i < static_cast<int>(verts.size()); ++i)
        result.row(i) = verts[i];
    return result;
}

//=============================================================================================================

std::vector<std::vector<VertexIndex>> SourceSpace::gradeToVertices(const std::filesystem::path& subjectsDir, const std::string& subject, int grade)
{
    std::vector<std::vector<VertexIndex>> vertices;
    const int nIco = 10 * (1 << (2 * grade)) + 2;
    for (const char* hemi : {"lh", "rh"}) {
        const std::filesystem::path path = subjectsDir / mne::path_from_utf8(subject) / "surf" / (std::string(hemi) + ".sphere.reg");
        const std::unique_ptr<SourceSpace> sphere = load_surface_geom(path, {}, false, false);
        if (!sphere) {
            mne::Log::warning("[SourceSpace::gradeToVertices] Cannot read {}", mne::utf8_from_path(path));
            return {};
        }
        SourceSpaceHemisphere h;
        h.np = sphere->np;
        h.rr = sphere->rr;
        const SourceSpaceHemisphere down = icoDownsample(h, grade);
        if (down.nuse != nIco) {
            mne::Log::warning("[SourceSpace::gradeToVertices] Cannot use icosahedral grade {} with subject {} (repeated vertices); use a lower grade.", grade, subject);
            return {};
        }
        vertices.push_back(down.vertno);
    }
    return vertices;
}

//=============================================================================================================

SourceSpaceHemisphere SourceSpace::icoDownsample(const SourceSpaceHemisphere& hemi, int icoGrade)
{
    SourceSpaceHemisphere result(hemi);

    if (hemi.np <= 0 || hemi.rr.rows() == 0) {
        mne::Log::warning("SourceSpace::icoDownsample - Hemisphere has no vertices.");
        return result;
    }

    // Generate icosahedral surface at the requested grade
    Eigen::MatrixX3f icoVerts = generateIcoVertices(icoGrade);

    // Project hemisphere vertices to unit sphere for matching
    Eigen::MatrixX3f hemiNorm(hemi.np, 3);
    for (int i = 0; i < hemi.np; ++i) {
        Eigen::Vector3f v = hemi.rr.row(i);
        float len = v.norm();
        if (len > 0.0f)
            hemiNorm.row(i) = (v / len).transpose();
        else
            hemiNorm.row(i) = v.transpose();
    }

    // Clear inuse
    result.inuse = Eigen::VectorXi::Zero(result.np);

    // For each icosahedral vertex, find the nearest hemisphere vertex
    for (int i = 0; i < icoVerts.rows(); ++i) {
        Eigen::Vector3f icoV = icoVerts.row(i);
        float bestDist = std::numeric_limits<float>::max();
        int bestIdx = -1;
        for (int j = 0; j < hemi.np; ++j) {
            float d = (hemiNorm.row(j).transpose() - icoV).squaredNorm();
            if (d < bestDist) {
                bestDist = d;
                bestIdx = j;
            }
        }
        if (bestIdx >= 0)
            result.inuse[bestIdx] = 1;
    }

    // Recount nuse and rebuild vertno
    result.nuse = result.inuse.sum();
    result.vertno.clear();
    result.vertno.reserve(static_cast<std::size_t>(result.nuse));
    for (int i = 0; i < result.np; ++i) {
        if (result.inuse[i])
            result.vertno.emplace_back(i);
    }

    return result;
}
