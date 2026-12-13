//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stim_artifact.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of fix_stim_artifact.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stim_artifact.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Expected<void> mne::fix_stim_artifact(MatrixXd& data,
                                      const MatrixXi& events,
                                      double sfreq,
                                      int eventId,
                                      double tmin,
                                      double tmax,
                                      StimArtifactMode mode,
                                      std::optional<std::pair<double, double>> baseline,
                                      int first_samp,
                                      const RowVectorXi& picks)
{
    // Adapted from mne.preprocessing.fix_stim_artifact (MNE-Python, BSD-3-Clause).
    const auto fail = [](const std::string& why) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "fix_stim_artifact: " + why));
    };
    const auto offset = [sfreq](double t) {
        return static_cast<Index>(std::ceil(sfreq * t));
    };
    const Index sStart = offset(tmin);
    const Index sEnd = offset(tmax);
    if (mode == StimArtifactMode::Constant && !baseline) {
        return fail("the constant mode needs a baseline");
    }
    if (mode == StimArtifactMode::Window && sEnd - sStart < 4) {
        return fail("the window is shorter than 4 samples; use a larger interval or the linear mode");
    }
    if (events.rows() == 0 || events.cols() < 3) {
        return fail("no events");
    }
    std::vector<Index> rows;
    if (picks.size() == 0) {
        for (Index r = 0; r < data.rows(); ++r) {
            rows.push_back(r);
        }
    } else {
        for (Index k = 0; k < picks.size(); ++k) {
            if (picks(k) < 0 || picks(k) >= data.rows()) {
                return fail(std::format("the pick {} is no row of the {} rows of data", picks(k), data.rows()));
            }
            rows.push_back(picks(k));
        }
    }
    const Index bStart = baseline ? offset(baseline->first) : 0;
    const Index bEnd = baseline ? offset(baseline->second) : 0;
    const Index nTimes = data.cols();
    const Index length = sEnd - sStart;

    // 1 - hann(4) tapers the two samples at each end of the window
    RowVectorXd taper = RowVectorXd::Zero(std::max<Index>(length, 0));
    if (mode == StimArtifactMode::Window) {
        taper.head(2) << 1.0, 0.25;
        taper.tail(2) << 0.25, 1.0;
    }

    for (Index e = 0; e < events.rows(); ++e) {
        if (eventId >= 0 && events(e, 2) != eventId) {
            continue;
        }
        const Index first = events(e, 0) - first_samp + sStart;
        const Index last = events(e, 0) - first_samp + sEnd;
        // The linear mode reads the sample at last, the others change up to it
        const Index needed = mode == StimArtifactMode::Linear ? last + 1 : last;
        if (first < 0 || needed > nTimes || last <= first) {
            return fail(std::format("the window {} ... {} of the event at sample {} is not inside the data", first, last, events(e, 0)));
        }
        for (const Index r : rows) {
            switch (mode) {
                case StimArtifactMode::Linear: {
                    const double from = data(r, first);
                    const double step = (data(r, last) - from) / static_cast<double>(length);
                    for (Index s = 0; s < length; ++s) {
                        data(r, first + s) = from + step * static_cast<double>(s);
                    }
                    break;
                }
                case StimArtifactMode::Window:
                    data.row(r).segment(first, length).array() *= taper.array();
                    break;
                case StimArtifactMode::Constant: {
                    const Index b1 = events(e, 0) - first_samp + bStart;
                    const Index b2 = events(e, 0) - first_samp + bEnd;
                    if (b1 < 0 || b2 > nTimes || b2 <= b1) {
                        return fail(std::format("the baseline {} ... {} of the event at sample {} is not inside the data", b1, b2, events(e, 0)));
                    }
                    data.row(r).segment(first, length).setConstant(data.row(r).segment(b1, b2 - b1).mean());
                    break;
                }
            }
        }
    }
    return {};
}
