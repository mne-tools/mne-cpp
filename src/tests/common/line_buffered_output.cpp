//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     line_buffered_output.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Compiled into every test executable that mne_add_test() registers: what the test writes to stdout
 *           (printf, std::cout) reaches CTest line by line, so the output of a test ended at its timeout shows how
 *           far it got. Into a pipe stdout is fully buffered otherwise, and a killed test loses the buffer.
 */

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdio>

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Sets the buffering of stdout before main() writes to it. */
struct LineBufferedOutput
{
    LineBufferedOutput() noexcept
    {
#ifdef _WIN32
        // The C runtime of Windows buffers a line-buffered stream fully, so stdout goes unbuffered there
        std::setvbuf(stdout, nullptr, _IONBF, 0);
#else
        std::setvbuf(stdout, nullptr, _IOLBF, BUFSIZ);
#endif
    }
};

const LineBufferedOutput g_lineBufferedOutput;

} // namespace
