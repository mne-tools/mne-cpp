//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     freesurfer_stub.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Stand-in for the FreeSurfer programs that mne_watershed_bem and mne_flash_bem run.
 *
 * Tests copy this executable under the name of a FreeSurfer program (mri_watershed, mri_convert, mri_ms_fitparms,
 * mri_synthesize, mri_average, fsl_rigid_register, mri_make_bem_surfaces, grad_unwarp, mne_convert_surface) into a
 * fake $FREESURFER_HOME/bin, so the orchestration of those tools runs on every platform without FreeSurfer.
 *
 * Each call appends one line to $FS_STUB_LOG: the program name followed by its arguments, separated by tabs. The
 * outputs the real program would create are copied from the fixtures in $FS_STUB_FIXTURES. A program named in
 * $FS_STUB_FAIL (comma-separated) exits with code 3 without writing anything; output files whose names are listed
 * in $FS_STUB_OMIT are not written.
 */

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================

namespace
{

namespace fs = std::filesystem;

std::string envValue(const char* name)
{
    const char* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe): the stub is single-threaded
    return value ? std::string(value) : std::string();
}

bool listed(const std::string& list, std::string_view item)
{
    std::size_t start = 0;
    while (start <= list.size()) {
        const std::size_t end = std::min(list.find(',', start), list.size());
        if (std::string_view(list).substr(start, end - start) == item)
            return true;
        start = end + 1;
    }
    return false;
}

// The value following option @p name, or an empty string
std::string optionValue(const std::vector<std::string>& args, std::string_view name)
{
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == name)
            return args[i + 1];
    }
    return {};
}

// Copies the fixture @p fixture to @p target unless the target's file name is listed in $FS_STUB_OMIT
bool provide(const std::string& fixture, const fs::path& target)
{
    if (listed(envValue("FS_STUB_OMIT"), target.filename().string()))
        return true;
    std::error_code ec;
    if (target.has_parent_path())
        fs::create_directories(target.parent_path(), ec);
    fs::copy_file(fs::path(envValue("FS_STUB_FIXTURES")) / fixture, target, fs::copy_options::overwrite_existing, ec);
    return !ec;
}

// mri_watershed [options] -surf <prefix> <input> <output dir>
bool mriWatershed(const std::vector<std::string>& args)
{
    const std::string prefix = optionValue(args, "-surf");
    if (prefix.empty() || args.size() < 2)
        return false;
    std::error_code ec;
    fs::create_directories(fs::path(args.back()), ec);
    bool ok = true;
    for (const char* surface : {"brain_surface", "inner_skull_surface", "outer_skull_surface", "outer_skin_surface"})
        ok = provide(std::string("ws_") + surface, fs::path(prefix + "_" + surface)) && ok;
    return ok;
}

// mri_convert <input> <output>: a directory output receives one COR slice, a file output a volume
bool mriConvert(const std::vector<std::string>& args)
{
    if (args.size() < 2)
        return false;
    const fs::path output(args.back());
    std::error_code ec;
    if (fs::is_directory(output, ec))
        return provide("volume.mgz", output / "COR-001");
    return provide("volume.mgz", output);
}

// mri_make_bem_surfaces <subject>: writes the .tri files into $SUBJECTS_DIR/<subject>/bem
bool mriMakeBemSurfaces(const std::vector<std::string>& args)
{
    if (args.empty())
        return false;
    const fs::path bemDir = fs::path(envValue("SUBJECTS_DIR")) / args.front() / "bem";
    bool ok = provide("inner_skull.tri", bemDir / "inner_skull_tmp.tri");
    for (const char* surface : {"inner_skull", "outer_skull", "outer_skin"})
        ok = provide(std::string(surface) + ".tri", bemDir / (std::string(surface) + ".tri")) && ok;
    return ok;
}

bool run(const std::string& program, const std::vector<std::string>& args)
{
    if (program == "mri_watershed")
        return mriWatershed(args);
    if (program == "mri_convert")
        return mriConvert(args);
    if (program == "mri_ms_fitparms") {
        if (args.empty())
            return false;
        const fs::path dir(args.back());
        return provide("volume.mgz", dir / "T1.mgz") && provide("volume.mgz", dir / "PD.mgz");
    }
    if (program == "mri_synthesize" || program == "mri_average")
        return !args.empty() && provide("volume.mgz", fs::path(args.back()));
    if (program == "fsl_rigid_register" || program == "grad_unwarp") {
        const std::string output = optionValue(args, "-o");
        return !output.empty() && provide("volume.mgz", fs::path(output));
    }
    if (program == "mri_make_bem_surfaces")
        return mriMakeBemSurfaces(args);
    if (program == "mne_convert_surface") {
        const fs::path output(optionValue(args, "--surfout"));
        return !output.empty() && provide(output.filename().string(), output);
    }
    return false;
}

} // namespace

//=============================================================================================================

int main(int argc, char* argv[])
{
    const std::vector<std::string> argList(argv, argv + argc); // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic): argv
    std::string program = fs::path(argList.front()).filename().string();
    if (program.ends_with(".exe"))
        program.resize(program.size() - 4);
    const std::vector<std::string> args(argList.begin() + 1, argList.end());

    if (const std::string logFile = envValue("FS_STUB_LOG"); !logFile.empty()) {
        std::ofstream log(logFile, std::ios::app);
        log << program;
        for (const std::string& arg : args)
            log << '\t' << arg;
        log << '\n';
    }

    if (listed(envValue("FS_STUB_FAIL"), program))
        return 3;
    return run(program, args) ? 0 : 2;
}
