// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

// Conversions between the std::array positions and quaternions of the digitiser and the Qt types the 3D view draws with.
#ifndef MNE_ALIGN_QT_CONVERSIONS_H
#define MNE_ALIGN_QT_CONVERSIONS_H

#include <QQuaternion>
#include <QVector3D>

#include <array>

namespace MNEALIGN
{
inline QQuaternion toQt(const std::array<float, 4>& q)
{
    return QQuaternion(q[0], q[1], q[2], q[3]);
}

inline QVector3D toQt(const std::array<float, 3>& v)
{
    return QVector3D(v[0], v[1], v[2]);
}

inline std::array<float, 3> toArray(const QVector3D& v)
{
    return {v.x(), v.y(), v.z()};
}
} // namespace MNEALIGN

#endif // MNE_ALIGN_QT_CONVERSIONS_H
