//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qt_host.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Qt host of the MNE Scan window: one surface in a QMainWindow, native menus and file dialogs, and the
 *           operating system's accessibility layer (D37 as amended); session, service and drawing stay Qt-free.
 */

#ifndef MNE_SCAN_QT_HOST_H
#define MNE_SCAN_QT_HOST_H

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Runs the MNE Scan window in Qt until it closes.
 *
 * @param[in] argc   Argument count.
 * @param[in] argv   Arguments (parse_scan_window_arguments()).
 *
 * @return 0, or 2 for a wrong command line.
 *
 * @since 3.0.0
 */
int run_qt_window(int argc, char* argv[]);

} // namespace mne

#endif // MNE_SCAN_QT_HOST_H
