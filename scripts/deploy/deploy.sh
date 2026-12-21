#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2010-2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# Collects the Qt and library dependencies of a macOS or Linux build and, with
# "pack", archives them for release. Windows uses deploy.bat.

if [ "$(uname)" == "Darwin" ]; then
    
    # ######################################################
    # ############## MAC SECTION ###########################

argc=$#
argv=("$@")

function cleanAbsPath()
{
    local  cleanAbsPathStr="$( #spawns a new bash interpreter
        cd "$1" >/dev/null 2>&1 #change directory to that folder
        pwd -P
    )"
    echo "$cleanAbsPathStr"
}

EXIT_SUCCESS=0
EXIT_FAIL=1
ScriptPath="$(cleanAbsPath "$(dirname "$0")")"
BasePath="$(cleanAbsPath "$ScriptPath/../..")"
OutDirName=""
LinkOption="dynamic"
PackOption=""
BuildName="Release"
MockDeploy="false"
MockText=""

doPrintConfiguration() {
  echo " "
  echo ========================================================================
  echo ======================== MNE-CPP BUILD CONFIG ==========================
  echo " "
  echo " ScriptPath = $ScriptPath"
  echo " BasePath   = $BasePath"
  echo " OutDirName = $OutDirName"
  echo " "
  echo " LinkOption = $LinkOption"
  echo " PackOption = $PackOption"
  echo " BuildName  = $BuildName"
  echo " MockDeploy = $MockDeploy"
  echo " MockText   = $MockText"
  echo " "
  echo ========================================================================
  echo ========================================================================
  echo " "
}

doPrintHelp() {
  echo " "
  echo "Usage: ./deploy.sh [Options]"
  echo " "
  echo "All options can be used in undefined order."
  echo " "
  echo "[help] - Print this help."
  echo "[mock] - Show commands do not execute them."
  echo "[dynamic/static] - Set the link type as dynamic (default) or static."
  echo "[pack] - Enable packaging of applications into a compressed file."
  echo "[build-name=] - Specify the name of the build to deploy."
  echo " "
}

for (( j=0; j<argc; j++ )); do
    if [ "${argv[j]}" == "dynamic" ]; then
        LinkOption="dynamic"
    elif [ "${argv[j]}" == "static" ]; then
        LinkOption="static"
    elif [ "${argv[j]}" == "pack" ]; then
        PackOption="true"
    elif [ "${argv[j]}" == "help" ]; then
        PrintHelp="true"
    elif [ "${argv[j]}" == "mock" ]; then
        MockBuild="true"
    fi
    IFS='=' read -r -a inkarg <<< "${argv[j]}"
    if [[ "${inkarg[0]}" == "build-name" ]]; then
        echo "ink"
        BuildName="${inkarg[1]}"
    fi
done

OutFolder=${BasePath}/out/${BuildName}

if [ "${MockBuild}" == "true" ]; then
  MockText="echo "
  echo " "
  echo "Mock mode ON. Commands to be executed: "
  echo " "
else
  MockText=""
fi

if [ "${PrintHelp}" == "true" ]; then
    doPrintHelp
    exit ${EXIT_SUCCESS} 
fi

doPrintConfiguration

# The build links out/<build>/resources to the source tree; ship a real copy.
if [ -L "${OutFolder}/resources" ]; then
    ResourcesSource="$(cleanAbsPath "${OutFolder}/resources")"
    ${MockText}rm "${OutFolder}/resources"
    ${MockText}cp -R "${ResourcesSource}" "${OutFolder}/resources"
fi

if [[ ${LinkOption} == "dynamic" ]]; then

    # ---------------------------------------------------------------
    # Locate macdeployqt — works with both Qt 5 ($Qt5_DIR) and Qt 6
    # ($QT_ROOT_DIR / Qt6_DIR / PATH exported by CI toolchain helpers or local setup).
    # ---------------------------------------------------------------
    MACDEPLOYQT=""
    if command -v macdeployqt &> /dev/null; then
        MACDEPLOYQT="macdeployqt"
    elif [ -n "${QT_ROOT_DIR}" ] && [ -x "${QT_ROOT_DIR}/bin/macdeployqt" ]; then
        MACDEPLOYQT="${QT_ROOT_DIR}/bin/macdeployqt"
    elif [ -n "${Qt6_DIR}" ] && [ -x "${Qt6_DIR}/bin/macdeployqt" ]; then
        MACDEPLOYQT="${Qt6_DIR}/bin/macdeployqt"
    elif [ -n "${Qt6_DIR}" ] && [ -x "${Qt6_DIR}/../../../bin/macdeployqt" ]; then
        MACDEPLOYQT="${Qt6_DIR}/../../../bin/macdeployqt"
    elif [ -n "${Qt5_DIR}" ] && [ -x "${Qt5_DIR}/bin/macdeployqt" ]; then
        MACDEPLOYQT="${Qt5_DIR}/bin/macdeployqt"
    fi

    if [ -z "${MACDEPLOYQT}" ]; then
        echo "ERROR: macdeployqt not found. Ensure Qt bin/ is on PATH or set QT_ROOT_DIR."
        exit 1
    fi
    echo "Using macdeployqt: ${MACDEPLOYQT}"

    # Call macdeployqt on all .app bundles in the bin folder.
    # macdeployqt copies Qt frameworks for the main binary's direct dependencies
    # into Contents/Frameworks/. It does NOT resolve MNE-CPP dylib dependencies.
    for f in ${BasePath}/out/${BuildName}/bin/*.app; do
        echo "Running macdeployqt on $(basename $f) ..."
        ${MockText}${MACDEPLOYQT} "$f"
    done

    # No Qt Svg: MNE-CPP writes SVG with its own writer and uses no SVG icons. macdeployqt still adds the svg
    # image format and icon engine plugins, and QtSvg.framework with them.
    for f in ${BasePath}/out/${BuildName}/bin/*.app; do
        ${MockText}rm -rf "$f/Contents/PlugIns/iconengines" "$f/Contents/PlugIns/imageformats/libqsvg.dylib" \
            "$f/Contents/Frameworks/QtSvg.framework"
    done

    # ---------------------------------------------------------------
    # Locate Qt lib directory for framework copying
    # ---------------------------------------------------------------
    QT_LIB_DIR=""
    if [ -n "${QT_ROOT_DIR}" ] && [ -d "${QT_ROOT_DIR}/lib" ]; then
        QT_LIB_DIR="${QT_ROOT_DIR}/lib"
    elif [ -n "${Qt6_DIR}" ]; then
        if [ -d "${Qt6_DIR}/lib" ]; then
            # Qt6_DIR is already the prefix directory
            QT_LIB_DIR="${Qt6_DIR}/lib"
        else
            # Qt6_DIR is the CMake config dir; go up 3 levels
            QT_LIB_DIR="$(cd "${Qt6_DIR}/../../.." 2>/dev/null && pwd)/lib"
        fi
    elif [ -n "${Qt5_DIR}" ] && [ -d "${Qt5_DIR}/lib" ]; then
        QT_LIB_DIR="${Qt5_DIR}/lib"
    fi

    # ---------------------------------------------------------------
    # Collect ALL required Qt frameworks (from CLI tools, MNE-CPP dylibs,
    # and transitive Qt dependencies). macdeployqt only handles the main
    # .app binary's direct Qt deps; MNE-CPP dylibs pull in additional
    # Qt frameworks (Qt3D*, QtCharts, QtOpenGL, etc.) that we must add.
    # ---------------------------------------------------------------
    echo "Resolving all required Qt frameworks..."
    QT_FRAMEWORKS=""
    for exe in ${BasePath}/out/${BuildName}/bin/mne_*; do
        [ -f "$exe" ] && [ -x "$exe" ] || continue
        DEPS=$(otool -L "$exe" 2>/dev/null | grep -o '@rpath/Qt[^/]*\.framework' | sed 's|@rpath/||' | sort -u)
        QT_FRAMEWORKS="${QT_FRAMEWORKS} ${DEPS}"
    done
    for dylib in ${BasePath}/out/${BuildName}/lib/*.dylib; do
        DEPS=$(otool -L "$dylib" 2>/dev/null | grep -o '@rpath/Qt[^/]*\.framework' | sed 's|@rpath/||' | sort -u)
        QT_FRAMEWORKS="${QT_FRAMEWORKS} ${DEPS}"
    done
    # Resolve transitive Qt framework dependencies
    if [ -n "${QT_LIB_DIR}" ] && [ -d "${QT_LIB_DIR}" ]; then
        for fw in $(echo "${QT_FRAMEWORKS}" | tr ' ' '\n' | sort -u | grep -v '^$'); do
            FW_NAME=$(echo "$fw" | sed 's/\.framework//')
            if [ -f "${QT_LIB_DIR}/${fw}/Versions/A/${FW_NAME}" ]; then
                TRANS_DEPS=$(otool -L "${QT_LIB_DIR}/${fw}/Versions/A/${FW_NAME}" 2>/dev/null | grep -o '@rpath/Qt[^/]*\.framework' | sed 's|@rpath/||' | sort -u)
                QT_FRAMEWORKS="${QT_FRAMEWORKS} ${TRANS_DEPS}"
            fi
        done
    fi
    QT_FRAMEWORKS=$(echo "${QT_FRAMEWORKS}" | tr ' ' '\n' | sort -u | grep -v '^$')
    echo "  Required Qt frameworks: $(echo ${QT_FRAMEWORKS} | tr '\n' ' ')"

    # The pinned SDL3 (SDL_VERSION, D65) goes wherever mne_viz_sdl goes: mne_viz_sdl copied it into lib/ when it was
    # built, and the bundles get it with the other dylibs below
    if [ -z "${MockText}" ] && [ -f "${BasePath}/out/${BuildName}/lib/libmne_viz_sdl.dylib" ] && \
       [ ! -f "${BasePath}/out/${BuildName}/lib/libSDL3.0.dylib" ]; then
        echo "ERROR: lib/libmne_viz_sdl.dylib is deployed without the SDL3 it needs (lib/libSDL3.0.dylib)."
        exit ${EXIT_FAIL}
    fi

    # ---------------------------------------------------------------
    # Complete .app bundles: copy MNE-CPP dylibs + missing Qt frameworks
    # into each .app bundle's Contents/Frameworks/.
    # ---------------------------------------------------------------
    for f in ${BasePath}/out/${BuildName}/bin/*.app; do
        FWDIR="$f/Contents/Frameworks"
        [ -d "$FWDIR" ] || continue
        echo "Completing $(basename $f) bundle..."

        # Copy MNE-CPP shared libraries into Frameworks/
        for dylib in ${BasePath}/out/${BuildName}/lib/*.dylib; do
            LIBNAME=$(basename "$dylib")
            [ -f "${FWDIR}/${LIBNAME}" ] || ${MockText}cp -a "$dylib" "${FWDIR}/"
        done

        # Copy any missing Qt frameworks (needed by MNE-CPP dylibs)
        if [ -n "${QT_LIB_DIR}" ]; then
            for fw in ${QT_FRAMEWORKS}; do
                if [ ! -d "${FWDIR}/${fw}" ] && [ -d "${QT_LIB_DIR}/${fw}" ]; then
                    ${MockText}cp -a "${QT_LIB_DIR}/${fw}" "${FWDIR}/"
                fi
            done
        fi
    done

    # Copy plugins and resources into the relevant .app bundles.
    # Data goes to Contents/Resources, which the apps reach as Contents/MacOS/../resources on the
    # default case-insensitive volume; data in Contents/MacOS would carry its code signature in
    # extended attributes that the installer archive does not keep.

    # mne_analyze.app — resources
    if [ -d "${BasePath}/out/${BuildName}/bin/mne_analyze.app" ]; then
        ${MockText}mkdir -p ${BasePath}/out/${BuildName}/bin/mne_analyze.app/Contents/Resources
        ${MockText}cp -a ${BasePath}/out/${BuildName}/resources/. ${BasePath}/out/${BuildName}/bin/mne_analyze.app/Contents/Resources/
    fi

    # mne_inspect.app — resources, as MNE Analyze, whose core and views it runs
    if [ -d "${BasePath}/out/${BuildName}/bin/mne_inspect.app" ]; then
        ${MockText}mkdir -p ${BasePath}/out/${BuildName}/bin/mne_inspect.app/Contents/Resources
        ${MockText}cp -a ${BasePath}/out/${BuildName}/resources/. ${BasePath}/out/${BuildName}/bin/mne_inspect.app/Contents/Resources/
    fi

    # mne_rt_server.app — resources (if it exists as a .app bundle)
    if [ -d "${BasePath}/out/${BuildName}/bin/mne_rt_server.app" ]; then
        ${MockText}mkdir -p ${BasePath}/out/${BuildName}/bin/mne_rt_server.app/Contents/Resources
        ${MockText}cp -a ${BasePath}/out/${BuildName}/resources/. ${BasePath}/out/${BuildName}/bin/mne_rt_server.app/Contents/Resources/
    fi

    # ---------------------------------------------------------------
    # Copy Qt frameworks into lib/ for standalone CLI executables.
    # CLI tools use @rpath=@executable_path/../lib to find dependencies.
    # ---------------------------------------------------------------
    echo "Copying Qt frameworks into lib/ for CLI tools..."
    if [ -n "${QT_LIB_DIR}" ] && [ -d "${QT_LIB_DIR}" ]; then
        for fw in ${QT_FRAMEWORKS}; do
            if [ -d "${QT_LIB_DIR}/${fw}" ]; then
                echo "  Copying ${fw} to lib/ ..."
                ${MockText}cp -a "${QT_LIB_DIR}/${fw}" "${BasePath}/out/${BuildName}/lib/"
            else
                echo "  WARNING: ${fw} not found in ${QT_LIB_DIR}"
            fi
        done
    else
        echo "  WARNING: Could not find Qt lib directory. CLI tools may not find Qt at runtime."
    fi

    # ---------------------------------------------------------------
    # Copy Qt plugins into lib/plugins/ for CLI tools.
    # CLI tools are not .app bundles and need QT_PLUGIN_PATH set to
    # find the platform plugin (cocoa) and others.
    # ---------------------------------------------------------------
    echo "Copying Qt plugins into lib/plugins/ for CLI tools..."
    QT_PLUGINS_DIR=""
    if [ -n "${QT_LIB_DIR}" ]; then
        QT_PLUGINS_DIR="$(dirname "${QT_LIB_DIR}")/plugins"
    fi
    if [ -n "${QT_PLUGINS_DIR}" ] && [ -d "${QT_PLUGINS_DIR}" ]; then
        mkdir -p "${BasePath}/out/${BuildName}/lib/plugins"
        for plugdir in platforms imageformats multimedia networkinformation tls styles; do
            if [ -d "${QT_PLUGINS_DIR}/${plugdir}" ]; then
                echo "  Copying ${plugdir}/ ..."
                ${MockText}cp -a "${QT_PLUGINS_DIR}/${plugdir}" "${BasePath}/out/${BuildName}/lib/plugins/"
            fi
        done
        ${MockText}rm -f "${BasePath}/out/${BuildName}/lib/plugins/imageformats/libqsvg.dylib"
    else
        echo "  WARNING: Could not find Qt plugins directory. CLI tools may fail to find platform plugins."
    fi

    if [[ ${PackOption} == "true" ]]; then

        # Delete folders which we do not want to ship
        ${MockText}rm -rf ${BasePath}/out/${BuildName}/resources/data

        # ---------------------------------------------------------------
        # Strip developer-machine LC_RPATH entries.
        # macdeployqt does not remove absolute Qt rpaths baked in by CMake
        # at link time (e.g. /Users/<dev>/Qt/.../lib, /opt/homebrew/lib).
        # On a clean target these paths obviously do not exist; even worse,
        # if the target machine happens to have a different Qt at the same
        # path it can shadow the bundled frameworks. Strip every absolute
        # rpath that is NOT @executable_path / @loader_path / @rpath.
        # ---------------------------------------------------------------
        echo ""
        echo "=== Stripping developer-machine rpaths ==="
        strip_dev_rpaths() {
            local bin="$1"
            [ -f "$bin" ] || return 0
            otool -l "$bin" 2>/dev/null \
                | awk '/cmd LC_RPATH/{f=1; next} f && /path /{print $2; f=0}' \
                | grep -E '^/' \
                | while read -r rp; do
                    echo "  strip $(basename "$bin"): $rp"
                    ${MockText}install_name_tool -delete_rpath "$rp" "$bin" 2>/dev/null || true
                done
        }
        # All .app bundle main executables
        for app in ${BasePath}/out/${BuildName}/bin/*.app; do
            [ -d "$app" ] || continue
            strip_dev_rpaths "$app/Contents/MacOS/$(basename "$app" .app)"
        done
        # CLI tools in bin/
        for bin in ${BasePath}/out/${BuildName}/bin/*; do
            [ -f "$bin" ] && [ -x "$bin" ] && strip_dev_rpaths "$bin"
        done
        # MNE-CPP and Qt dylibs in lib/
        for dl in ${BasePath}/out/${BuildName}/lib/*.dylib; do
            strip_dev_rpaths "$dl"
        done

        # Verify Qt frameworks before packing
        echo ""
        echo "=== Pre-pack verification ==="
        QT_FW_IN_BUNDLES=$(find ${BasePath}/out/${BuildName}/bin -name "Qt*.framework" -type d 2>/dev/null | wc -l)
        QT_FW_IN_LIB=$(find ${BasePath}/out/${BuildName}/lib -name "Qt*.framework" -type d -maxdepth 1 2>/dev/null | wc -l)
        echo "Qt frameworks in .app bundles: ${QT_FW_IN_BUNDLES}"
        echo "Qt frameworks in lib/: ${QT_FW_IN_LIB}"
        if [ "${QT_FW_IN_BUNDLES}" -lt 5 ]; then
            echo "WARNING: Very few Qt frameworks in .app bundles. macdeployqt may have failed."
        fi
        if [ "${QT_FW_IN_LIB}" -lt 5 ]; then
            echo "WARNING: Very few Qt frameworks in lib/. CLI tools may not work."
        fi

        # Hard-fail if any developer-machine absolute rpath survived the strip step.
        echo "Verifying no developer-machine rpaths leak into the package..."
        LEAKED=$(
            { for f in ${BasePath}/out/${BuildName}/bin/*.app/Contents/MacOS/*; do
                  [ -f "$f" ] && otool -l "$f" 2>/dev/null
              done
              for f in ${BasePath}/out/${BuildName}/bin/*; do
                  [ -f "$f" ] && [ -x "$f" ] && otool -l "$f" 2>/dev/null
              done
              for f in ${BasePath}/out/${BuildName}/lib/*.dylib; do
                  [ -f "$f" ] && otool -l "$f" 2>/dev/null
              done
            } | awk '/cmd LC_RPATH/{f=1; next} f && /path /{print $2; f=0}' \
              | grep -E '^/(Users|opt/homebrew|usr/local)/' | sort -u || true
        )
        if [ -n "${LEAKED}" ]; then
            echo "ERROR: developer-machine rpaths still present in shipped binaries:"
            printf '  %s\n' ${LEAKED}
            [[ ${MockText} == "" ]] && exit 1
        else
            echo "  OK: no absolute developer rpaths remain."
        fi
        echo "Total output size:"
        du -sh ${BasePath}/out/${BuildName}/bin/ ${BasePath}/out/${BuildName}/lib/ 2>/dev/null

        # macdeployqt and install_name_tool invalidate the linker's ad-hoc signatures, and Apple
        # silicon kills a binary whose signature is invalid; release builds sign again below
        echo ""
        echo "=== Ad-hoc signing deployed binaries ==="
        for app in ${BasePath}/out/${BuildName}/bin/*.app; do
            [ -d "$app" ] || continue
            ${MockText}codesign --force --deep --sign - "$app" || exit 1
            ${MockText}codesign --verify --deep --strict "$app" || exit 1
        done
        for bin in ${BasePath}/out/${BuildName}/bin/* ${BasePath}/out/${BuildName}/lib/*.dylib; do
            [ -f "$bin" ] && file "$bin" | grep -q Mach-O || continue
            ${MockText}codesign --force --sign - "$bin" || exit 1
        done

        # Install SDK components (headers + CMake config) into the output tree
        echo ""
        echo "=== Installing SDK components (headers + CMake config) ==="
        ${MockText}cmake -DBUILD_DIR=${BasePath}/build/${BuildName} -DPREFIX=${BasePath}/out/${BuildName} -DPROFILE=full -DDEVELOPMENT_ONLY=ON -P ${BasePath}/scripts/packaging/install_sdk_profile.cmake
        # Install Eigen headers and CMake config (used by MNE-CPP public headers)
        ${MockText}cmake --install ${BasePath}/build/${BuildName} --prefix ${BasePath}/out/${BuildName} --component Devel
        echo "SDK headers:"
        find ${BasePath}/out/${BuildName}/include -name "*.h" 2>/dev/null | wc -l
        echo "CMake config files:"
        ls ${BasePath}/out/${BuildName}/lib/cmake/MNE-CPP/ 2>/dev/null

        # Determine macOS architecture label
        if [[ "$(uname -m)" == "arm64" ]]; then
            MACOS_ARCH="arm64"
        else
            MACOS_ARCH="x86_64"
        fi

        # Developer ID signing for MACOS_SIGNING_MODE=production (release tags) or mock (pipeline
        # test); without it the ad-hoc signatures above stay. bin/ and lib/ are signed inside-out
        # with the hardened runtime, notarized as one submission, and the apps get their ticket
        # stapled, so the tarball, the .dmg and the installer payload carry the same signed code.
        if [ -n "${MACOS_SIGNING_MODE:-}" ]; then
            echo ""
            echo "=== Developer ID signing (${MACOS_SIGNING_MODE}) ==="
            export MACOS_NOTARY_EVIDENCE="${MACOS_NOTARY_EVIDENCE:-${BasePath}/macos-notarization-dynamic.json}"
            ${MockText}"${BasePath}/scripts/deploy/macos_release_signing.sh" tree "${BasePath}/out/${BuildName}" || exit 1
        fi

        # Creating archive of all macos deployed applications.
        # Include bin/ (with Qt frameworks inside .app bundles), lib/
        # (MNE-CPP shared libraries + Qt frameworks for CLI tools),
        # include/ (public headers for SDK users), share/ (Eigen cmake config),
        # and resources/ (config files needed by CLI tools like mne_rt_server).
        # COPYFILE_DISABLE: no AppleDouble files (._name) for extended attributes in the archive
        ${MockText}env COPYFILE_DISABLE=1 tar cfvz mne-cpp-macos-dynamic-${MACOS_ARCH}.tar.gz -C ${BasePath}/out/${BuildName} bin lib include share resources

        # Build a drag-install .dmg alongside the tarball when create-dmg is
        # available. Development builds skip it without the helper; a signing run
        # requires it, because the .dmg is a release artifact (`brew install create-dmg`).
        if ! command -v create-dmg >/dev/null 2>&1 && [ -n "${MACOS_SIGNING_MODE:-}" ]; then
            echo "ERROR: create-dmg is required to build the signed .dmg"
            exit 1
        fi
        if command -v create-dmg >/dev/null 2>&1; then
            DMG_NAME="mne-cpp-macos-dynamic-${MACOS_ARCH}.dmg"
            DMG_STAGE="${BasePath}/out/${BuildName}/dmg_stage"
            ${MockText}rm -rf "${DMG_STAGE}" "${DMG_NAME}"
            ${MockText}mkdir -p "${DMG_STAGE}"
            # Stage the .app bundles so the .dmg presents the GUI apps directly
            # for drag-install into /Applications.
            for app in ${BasePath}/out/${BuildName}/bin/*.app; do
                [ -d "${app}" ] || continue
                ${MockText}ditto "${app}" "${DMG_STAGE}/$(basename "${app}")"
            done
            if [ -n "${MACOS_SIGNING_MODE:-}" ]; then
                ${MockText}create-dmg \
                    --volname "MNE-CPP ${MACOS_ARCH}" \
                    --window-pos 200 120 \
                    --window-size 720 420 \
                    --icon-size 96 \
                    --app-drop-link 540 200 \
                    --no-internet-enable \
                    "${DMG_NAME}" \
                    "${DMG_STAGE}" || exit 1
                ${MockText}"${BasePath}/scripts/deploy/macos_release_signing.sh" dmg "${DMG_NAME}" || exit 1
            else
                ${MockText}create-dmg \
                    --volname "MNE-CPP ${MACOS_ARCH}" \
                    --window-pos 200 120 \
                    --window-size 720 420 \
                    --icon-size 96 \
                    --app-drop-link 540 200 \
                    --no-internet-enable \
                    "${DMG_NAME}" \
                    "${DMG_STAGE}" || echo "[deploy] create-dmg failed; tarball remains the primary artefact."
            fi
            ${MockText}rm -rf "${DMG_STAGE}"
        else
            echo "[deploy] create-dmg not found on PATH; skipping .dmg generation (tarball is the only artefact)."
        fi
    fi

elif [[ ${LinkOption} == "static" ]]; then

    # This script needs to be run from the top level mne-cpp repo folder
    # Solve for dependencies for mne_analyze.app bundle
    ${MockText}cp -a ${BasePath}/out/${BuildName}/resources ${BasePath}/out/${BuildName}/bin/mne_analyze.app/Contents/MacOS/resources

    # Solve for dependencies for mne_inspect.app bundle
    ${MockText}cp -a ${BasePath}/out/${BuildName}/resources ${BasePath}/out/${BuildName}/bin/mne_inspect.app/Contents/MacOS/resources

    # Solve for dependencies for mne_rt_server.app bundle
    ${MockText}cp -a ${BasePath}/out/${BuildName}/resources ${BasePath}/out/${BuildName}/bin/mne_rt_server.app/Contents/MacOS/resources

    # Solve for dependencies for mne_forward_solution.app bundle
    ${MockText}cp -a ${BasePath}/out/${BuildName}/resources ${BasePath}/out/${BuildName}/bin/mne_forward_solution.app/Contents/MacOS/resources

    # Solve for dependencies for mne_anonymize_gui.app bundle
    ${MockText}cp -a ${BasePath}/out/${BuildName}/resources ${BasePath}/out/${BuildName}/bin/mne_anonymize_gui.app/Contents/MacOS/resources

    # Solve for dependencies for mne_digitize.app bundle
    ${MockText}cp -a ${BasePath}/out/${BuildName}/resources ${BasePath}/out/${BuildName}/bin/mne_digitize.app/Contents/MacOS/resources

    if [[ ${PackOption} == "true" ]]; then
        # Delete folders which we do not want to ship
        ${MockText}cp -r ${BasePath}/out/${BuildName}/ mne-cpp
        ${MockText}rm -r mne-cpp/resources/data

        # Determine macOS architecture label
        if [[ "$(uname -m)" == "arm64" ]]; then
            MACOS_ARCH="arm64"
        else
            MACOS_ARCH="x86_64"
        fi

        # Creating archive of all macos deployed applications
        ${MockText}env COPYFILE_DISABLE=1 tar cfvz mne-cpp-macos-static-${MACOS_ARCH}.tar.gz mne-cpp
    fi

else 
    echo "Input argument link_option is invalid."
    doPrintConfiguration
    doPrintHelp
    exit ${EXIT_FAIL}
fi

    # ############## MAC SECTION ENDS ######################
    # ######################################################

elif [ "$(expr substr $(uname -s) 1 5)" == "Linux" ]; then
    
    # ######################################################
    # ############## LINUX SECTION #########################


argc=$#
argv=("$@")

function cleanAbsPath()
{
    local  cleanAbsPathStr="$( #spawns a new bash interpreter
        cd "$1" >/dev/null 2>&1 #change directory to that folder
        pwd -P
    )"
    echo "$cleanAbsPathStr"
}


EXIT_FAIL=1
EXIT_SUCCESS=0
ScriptPath="$(cleanAbsPath "$(dirname "$0")")"
BasePath="$(cleanAbsPath "$ScriptPath/../..")"
OutDirName=""
LinkOption="dynamic"
PackOption=""
BuildName="Release"
MockDeploy="false"
MockText=""
MartinosOption="false"

doPrintConfiguration() {
  echo " "
  echo ========================================================================
  echo ======================== MNE-CPP BUILD CONFIG ==========================
  echo " "
  echo " ScriptPath = $ScriptPath"
  echo " BasePath   = $BasePath"
  echo " OutDirName = $OutDirName"
  echo " "
  echo " LinkOption = $LinkOption"
  echo " PackOption = $PackOption"
  echo " BuildName  = $BuildName"
  echo " MockDeploy = $MockDeploy"
  echo " MockText   = $MockText"
  echo " Martinos   = $MartinosOption"
  echo " "
  echo ========================================================================
  echo ========================================================================
  echo " "
}

doPrintHelp() {
  echo " "
  echo "Usage: ./deploy.sh [Options]"
  echo " "
  echo "All options can be used in undefined order."
  echo " "
  echo "[help] - Print this help."
  echo "[mock] - Show commands do not execute them."
  echo "[dynamic/static] - Set the link type as dynamic (default) or static."
  echo "[pack] - Enable packaging of applications into a compressed file."
  echo "[build-name=] - Specify the name of the build to deploy."
  echo "[martinos] - Specify if the installation of for Martinos Center Centos."
  echo " "
}

for (( j=0; j<argc; j++ )); do
    if [ "${argv[j]}" == "dynamic" ]; then
        LinkOption="dynamic"
    elif [ "${argv[j]}" == "static" ]; then
        LinkOption="static"
    elif [ "${argv[j]}" == "pack" ]; then
        PackOption="true"
    elif [ "${argv[j]}" == "help" ]; then
        PrintHelp="true"
    elif [ "${argv[j]}" == "mock" ]; then
        MockBuild="true"
    elif [ "${argv[j]}" == "martinos" ]; then
        MartinosOption="true"
    fi
    IFS='=' read -r -a inkarg <<< "${argv[j]}"
    if [ "${inkarg[0]}" == "build-name" ]; then
        BuildName="${inkarg[1]}"
    fi
done

OutFolder=${BasePath}/out/${BuildName}

if [ "${MockBuild}" == "true" ]; then
  MockText="echo "
  echo " "
  echo "Mock mode ON. Commands to be executed: "
  echo " "
else
  MockText=""
fi
    
if [ "${PrintHelp}" == "true" ]; then
    doPrintHelp
    exit ${EXIT_SUCCESS} 
fi

doPrintConfiguration

# The build links out/<build>/resources to the source tree; ship a real copy.
if [ -L "${OutFolder}/resources" ]; then
    ResourcesSource="$(cleanAbsPath "${OutFolder}/resources")"
    ${MockText}rm "${OutFolder}/resources"
    ${MockText}cp -R "${ResourcesSource}" "${OutFolder}/resources"
fi

if [[ ${LinkOption} == "dynamic" ]]; then

    # The pinned SDL3 (SDL_VERSION, D65) goes wherever mne_viz_sdl goes: mne_viz_sdl copied it into lib/ when it was
    # built, under its soname
    if [ -z "${MockText}" ] && [ -f "${BasePath}/out/${BuildName}/lib/libmne_viz_sdl.so" ] && \
       [ ! -f "${BasePath}/out/${BuildName}/lib/libSDL3.so.0" ]; then
        echo "ERROR: lib/libmne_viz_sdl.so is deployed without the SDL3 it needs (lib/libSDL3.so.0)."
        exit ${EXIT_FAIL}
    fi

    if [[ ${MartinosOption} == "true"  ]]; then
        if [[ -z "${Qt_ROOT_FOLDER}" ]]; then
            echo "You need to define the variable: Qt_ROOT_FOLDER. And make it"
            echo "point to your Qt installation."
        else
            cp -r ${Qt_ROOT_FOLDER}/plugins/platforms ${BASE_PATH}/out/${BUILD_NAME}/bin
            cp -r ${Qt_ROOT_FOLDER}/plugins/xcbglintegrations ${BASE_PATH}/out/${BUILD_NAME}/bin
            cp -r ${Qt_ROOT_FOLDER}/lib/*.so ${BASE_PATH}/out/${BUILD_NAME}/lib
        fi
    else
        # Install some additional packages for xcb platform plugin
        sudo apt-get update
        sudo apt-get install -y libxkbcommon-x11-0 libxcb-icccm4 libxcb-image0 \
            libxcb-keysyms1 libxcb-render-util0 libbluetooth3 libxcb-xinerama0 \
            libxcb-cursor0
        ${MockText}export LD_LIBRARY_PATH=${LD_LIBRARY_PATH}:${BasePath}/out/${BuildName}/lib

        # ---------------------------------------------------------------
        # Locate the Qt installation directory.
        # CI helper scripts may set Qt6_DIR to either:
        #   - the Qt prefix     (e.g. <root>/Qt/6.x.y/gcc_64)      → has lib/
        #   - the CMake cfg dir (e.g. <prefix>/lib/cmake/Qt6)       → go up 3
        # QT_ROOT_DIR always takes precedence if set explicitly.
        # ---------------------------------------------------------------
        QT_DIR=""
        if [ -n "${QT_ROOT_DIR}" ]; then
            QT_DIR="${QT_ROOT_DIR}"
        elif [ -n "${Qt6_DIR}" ]; then
            if [ -d "${Qt6_DIR}/lib" ]; then
                # Qt6_DIR is already the prefix directory
                QT_DIR="${Qt6_DIR}"
            else
                # Qt6_DIR is the CMake config dir; go up 3 levels
                QT_DIR="$(cd "${Qt6_DIR}/../../.." && pwd)"
            fi
        elif [ -n "${Qt5_DIR}" ]; then
            QT_DIR="${Qt5_DIR}"
        fi

        if [ -z "${QT_DIR}" ] || [ ! -d "${QT_DIR}/lib" ]; then
            echo "ERROR: Cannot locate Qt installation. Set QT_ROOT_DIR."
            echo "  QT_ROOT_DIR=${QT_ROOT_DIR:-<not set>}"
            echo "  Qt6_DIR=${Qt6_DIR:-<not set>}"
            echo "  Qt5_DIR=${Qt5_DIR:-<not set>}"
            exit 1
        fi
        echo "Using Qt from: ${QT_DIR}"

        # Copy Qt shared libraries into lib/
        echo "Copying Qt shared libraries..."
        # Without Qt Svg: MNE-CPP writes SVG with its own writer and uses no SVG icons
        ${MockText}find "${QT_DIR}/lib" -maxdepth 1 -name "libQt6*.so*" ! -name "libQt6Svg*" -exec cp -a {} ${BasePath}/out/${BuildName}/lib/ \;
        ${MockText}find "${QT_DIR}/lib" -maxdepth 1 -name "libicu*.so*" -exec cp -a {} ${BasePath}/out/${BuildName}/lib/ \;

        # Verify Qt libraries were copied
        QT_SO_COUNT=$(find ${BasePath}/out/${BuildName}/lib -maxdepth 1 -name "libQt6*.so*" 2>/dev/null | wc -l)
        echo "  Qt .so files copied to lib/: ${QT_SO_COUNT}"
        if [ "${QT_SO_COUNT}" -lt 5 ]; then
            echo "  WARNING: Very few Qt libraries copied. Expected 15+."
            echo "  Qt lib directory contents:"
            ls -la "${QT_DIR}/lib"/libQt6*.so* 2>/dev/null | head -10 || echo "    No libQt6*.so* found in ${QT_DIR}/lib"
        fi

        # Copy Qt plugins (platforms, imageformats, etc.)
        echo "Copying Qt plugins..."
        ${MockText}mkdir -p ${BasePath}/out/${BuildName}/plugins
        for plugdir in platforms imageformats xcbglintegrations wayland-shell-integration; do
            if [ -d "${QT_DIR}/plugins/${plugdir}" ]; then
                ${MockText}cp -a "${QT_DIR}/plugins/${plugdir}" ${BasePath}/out/${BuildName}/plugins/
            fi
        done
        ${MockText}rm -f ${BasePath}/out/${BuildName}/plugins/imageformats/libqsvg.so

        # Manually copy in the libxcb-xinerama library which is needed by plugins/platforms/libqxcb.so
        XCBXINERAMA="/usr/lib/x86_64-linux-gnu/libxcb-xinerama.so.0"
        if [ -f "${XCBXINERAMA}" ]; then
            ${MockText}cp "${XCBXINERAMA}" ${BasePath}/out/${BuildName}/lib/
        fi

        if [[ ${PackOption} == "true" ]]; then
            echo
            echo ldd ${BasePath}/out/${BuildName}/bin/mne_scan
            ${MockText}ldd ${BasePath}/out/${BuildName}/bin/mne_scan

            # Install SDK components (headers + CMake config) into the output tree
            echo ""
            echo "=== Installing SDK components (headers + CMake config) ==="
            ${MockText}cmake -DBUILD_DIR=${BasePath}/build/${BuildName} -DPREFIX=${BasePath}/out/${BuildName} -DPROFILE=full -DDEVELOPMENT_ONLY=ON -P ${BasePath}/scripts/packaging/install_sdk_profile.cmake
            # Install Eigen headers and CMake config (used by MNE-CPP public headers)
            ${MockText}cmake --install ${BasePath}/build/${BuildName} --prefix ${BasePath}/out/${BuildName} --component Devel

            # Delete folders which we do not want to ship
            ${MockText}cp -r ${BasePath}/out/${BuildName}/ mne-cpp
            ${MockText}rm -rf mne-cpp/resources/data

            # Verify Qt libraries are in the staging directory
            echo ""
            echo "=== Deployment verification ==="
            echo "Qt .so files in lib/:"
            find mne-cpp/lib -maxdepth 1 -name "libQt6*.so*" 2>/dev/null | wc -l
            echo "Qt plugins:"
            find mne-cpp/plugins -type f -name "*.so" 2>/dev/null | wc -l
            echo "Applications:"
            find mne-cpp/bin -maxdepth 1 -type f -executable 2>/dev/null | wc -l
            echo "Total staging size:"
            du -sh mne-cpp/ 2>/dev/null

            # Creating archive of everything in current directory
            ${MockText}tar cfvz ${BasePath}/mne-cpp-linux-dynamic-x86_64.tar.gz mne-cpp

            # Verify archive size
            ARCHIVE_SIZE=$(stat -c%s ${BasePath}/mne-cpp-linux-dynamic-x86_64.tar.gz 2>/dev/null || echo 0)
            echo ""
            echo "Archive size: $((ARCHIVE_SIZE / 1048576)) MB"
            if [ "${ARCHIVE_SIZE}" -lt 30000000 ]; then
                echo "ERROR: Archive is too small ($((ARCHIVE_SIZE / 1048576)) MB). Expected 50+ MB with Qt."
                echo "Archive contents:"
                tar tzf ${BasePath}/mne-cpp-linux-dynamic-x86_64.tar.gz | head -40
                exit 1
            fi
        fi
    fi

elif [[ ${LinkOption} == "static" ]]; then
    if [[ ${MartinosOption} == "true"  ]]; then
        echo "OoOps!"
        echo "Martinos Option not supported in static mode."
        echo " "
        exit 0
    fi
    sudo apt-get update
    sudo apt-get install -y libxkbcommon-x11-0 libxcb-icccm4 libxcb-image0 \
        libxcb-keysyms1 libxcb-render-util0 libbluetooth3 libxcb-xinerama0 \
        libxcb-cursor0
    ${MockText}export LD_LIBRARY_PATH=${LD_LIBRARY_PATH}:${BasePath}/out/${BuildName}/lib

    # Static builds don't need Qt deploy tools — Qt is linked in.
    # Just package the output.

    # Delete folders which we do not want to ship
    ${MockText}cp -r ${BasePath}/out/${BuildName}/ mne-cpp
    ${MockText}rm -rf mne-cpp/resources/data

    if [[ ${PackOption} == "true" ]]; then
        # Creating archive of everything in the bin directory
        ${MockText}tar cfvz ${BasePath}/mne-cpp-linux-static-x86_64.tar.gz mne-cpp
    fi

else 
    echo "Error. Link option can only be dynamic or static."
    doPrintHelp
    exit ${EXIT_FAIL}
fi

    # ############## LINUX SECTION ENDS ####################
    # ######################################################

fi

exit 0
