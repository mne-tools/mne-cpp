//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     capture_support.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Replay, manifest writer and plugin drivers of test_scan2x_capture.
 *
 * The capture is split into two translation units because the 2.x headers hpi.h and writetofile.h cannot be included
 * together (both define MAX_DATA_LEN, and hpi_global.h uses the include guard of writetofile_global.h).
 */

#ifndef MNE_TESTS_SCAN2X_CAPTURE_SUPPORT_H
#define MNE_TESTS_SCAN2X_CAPTURE_SUPPORT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/scan2x_reference.h"
#include <scMeas/realtimemultisamplearray.h>
#include <scShared/Management/plugininputconnector.h>
#include <scShared/Management/pluginoutputconnector.h>
#include <scShared/Plugins/abstractplugin.h>
#include <mne/core/info.h>
#include <mne/core/transform.h>
#include <mne/viz/backends/qt/kit/panelwidget.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QInputDialog>
#include <QTimer>
#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace scan2x_capture
{

using mne::Info;
using mne::StringList;
using mne::Transform;
using mne::scan::AbstractPlugin;
using mne::scan::Measurement;
using mne::scan::PluginInputConnector;
using mne::scan::PluginOutputConnector;
using mne::scan::RealTimeMultiSampleArray;

constexpr int kBlockSize = 200;
constexpr const char* kSampleRaw = "MNE-sample-data/MEG/sample/sample_audvis_raw.fif";
constexpr const char* kHpiRaw = "mne-cpp-test-data/MEG/sample/test_hpiFit_raw.fif";

//=============================================================================================================

/** A segment of a raw FIFF file, as the replay sends it. */
struct Replay
{
    std::string file;            /**< The file, relative to resources/data. */
    std::shared_ptr<Info> info;  /**< Its measurement info. */
    Eigen::MatrixXd data;        /**< Calibrated samples, channels x samples, no projectors applied. */
    std::int32_t first = 0;      /**< Sample number (FIFF, with first_samp) of the first column. */
    std::int32_t first_samp = 0; /**< first_samp of the file. */
    std::int32_t last_samp = 0;  /**< last_samp of the file. */

    /** @return Block @p index of @p size samples. */
    Eigen::MatrixXd block(int index, int size = kBlockSize) const
    {
        return data.middleCols(static_cast<Eigen::Index>(index) * size, size);
    }
};

//=============================================================================================================

/** The manifest of one plugin's references, written next to its arrays and FIFF files. */
class ManifestWriter
{
public:
    ManifestWriter(std::filesystem::path directory, const std::string& plugin)
    : m_directory(std::move(directory))
    {
        std::filesystem::create_directories(m_directory);
        m_root.insert("format", 1);
        m_root.insert("plugin", plugin);
    }

    mne::JSONObject& root()
    {
        return m_root;
    }

    const std::filesystem::path& directory() const
    {
        return m_directory;
    }

    void tolerance(const std::string& name, double abs, double rel, const std::string& reason, bool compared = true)
    {
        m_tolerances.insert(name, mne::JSONObject{{"abs", abs}, {"rel", rel}, {"compared", compared}, {"reason", reason}});
    }

    bool array(const std::string& name, const Eigen::MatrixXd& values, const std::string& tolerance, const std::string& description)
    {
        std::string file = name;
        std::ranges::replace(file, '/', '_');
        file += ".f64";
        m_arrays.insert(name, mne::JSONObject{{"file", file},
                                              {"rows", static_cast<int>(values.rows())},
                                              {"cols", static_cast<int>(values.cols())},
                                              {"tolerance", tolerance},
                                              {"description", description}});
        return scan2x::write_array(m_directory / file, values);
    }

    void file(const std::string& name, const std::string& fileName, const std::string& kind, const std::string& tolerance,
              const std::string& description)
    {
        m_files.insert(name, mne::JSONObject{{"file", fileName}, {"kind", kind}, {"tolerance", tolerance}, {"description", description}});
    }

    void capture(mne::JSONObject run)
    {
        m_captures.append(std::move(run));
    }

    void strings(const std::string& key, const std::vector<std::string>& lines)
    {
        m_root.insert(key, mne::JSONArray::from_string_list(lines));
    }

    bool save()
    {
        m_root.insert("captures", m_captures);
        m_root.insert("arrays", m_arrays);
        m_root.insert("files", m_files);
        m_root.insert("tolerances", m_tolerances);
        std::ofstream stream(m_directory / "manifest.json", std::ios::trunc);
        stream << mne::JSONDocument(m_root).to_json();
        return static_cast<bool>(stream);
    }

private:
    std::filesystem::path m_directory;
    mne::JSONObject m_root;
    mne::JSONArray m_captures;
    mne::JSONObject m_arrays;
    mne::JSONObject m_files;
    mne::JSONObject m_tolerances;
};

//=============================================================================================================

inline mne::JSONValue to_json(const QVariant& value)
{
    switch (value.typeId()) {
        case QMetaType::Bool:
            return value.toBool();
        case QMetaType::Int:
        case QMetaType::LongLong:
        case QMetaType::Short:
            return value.toInt();
        case QMetaType::Double:
        case QMetaType::Float:
            return value.toDouble();
        default:
            return value.toString().toStdString();
    }
}

//=============================================================================================================

/** The plugin's own record of its settings; data paths start at the data set, other paths keep their file name. */
inline mne::JSONObject attributes_of(const AbstractPlugin& plugin)
{
    mne::JSONObject attributes;
    const QVariantMap map = plugin.getAttributes();
    for (auto it = map.cbegin(); it != map.cend(); ++it) {
        mne::JSONValue value = to_json(it.value());
        if (value.is_string()) {
            const std::string text = value.to_std_string();
            const auto sample = text.find("MNE-sample-data/");
            const auto test = text.find("mne-cpp-test-data/");
            if (sample != std::string::npos || test != std::string::npos) {
                value = text.substr(std::min(sample, test));
            } else if (text.find('/') != std::string::npos) {
                value = std::string("<temporary>/") + std::filesystem::path(text).filename().string();
            }
        }
        attributes.insert(it.key().toStdString(), value);
    }
    return attributes;
}

//=============================================================================================================

inline mne::JSONArray to_json(const std::vector<int>& values)
{
    mne::JSONArray array;
    array.reserve(values.size());
    for (const int value : values) {
        array.append(value);
    }
    return array;
}

//=============================================================================================================

inline mne::JSONArray to_json(const StringList& values)
{
    return mne::JSONArray::from_string_list(values);
}

//=============================================================================================================

/** @return The first panel of type P among @p widgets and their children. */
template<typename P>
P* find_panel(const QList<QWidget*>& widgets)
{
    for (QWidget* widget : widgets) {
        QList<mne::viz::qt::PanelWidget*> views = widget->findChildren<mne::viz::qt::PanelWidget*>();
        if (auto* view = qobject_cast<mne::viz::qt::PanelWidget*>(widget)) {
            views.prepend(view);
        }
        for (mne::viz::qt::PanelWidget* view : views) {
            if (auto* panel = dynamic_cast<P*>(&view->panel())) {
                return panel;
            }
        }
    }
    return nullptr;
}

//=============================================================================================================

/** Calls @p configure with the control widgets of @p plugin, right when it creates them, before it processes data. */
inline void on_controls(AbstractPlugin& plugin, std::function<void(const QList<QWidget*>&)> configure)
{
    QObject::connect(&plugin, &AbstractPlugin::pluginControlWidgetsChanged, &plugin,
                     [configure = std::move(configure)](QList<QWidget*>& widgets, const QString&) { configure(widgets); }, Qt::DirectConnection);
}

//=============================================================================================================

/** Collects what an output connector emits, in the plugin's thread. */
template<typename M>
void on_output(AbstractPlugin& plugin, int index, std::function<void(M&)> collect)
{
    QObject::connect(
        plugin.getOutputConnectors().at(index).data(), &PluginOutputConnector::notify, &plugin,
        [collect = std::move(collect)](const Measurement::SPtr& measurement) {
            if (auto typed = measurement.dynamicCast<M>()) {
                collect(*typed);
            }
        },
        Qt::DirectConnection);
}

//=============================================================================================================

/**
 * Sends @p blocks blocks of @p replay to @p input: the first from this thread, where the plugin creates its control
 * widgets, the others from a thread of their own while this one runs the event loop (plugins wait for their widgets in
 * blocking queued connections), then waits until @p done.
 */
inline bool feed(const Replay& replay, PluginInputConnector* input, int blocks, const std::function<bool()>& done, int blockSize = kBlockSize)
{
    auto rtmsa = QSharedPointer<RealTimeMultiSampleArray>::create();
    rtmsa->initFromInfo(replay.info);
    rtmsa->setMultiArraySize(1);
    const QWeakPointer<RealTimeMultiSampleArray> weak = rtmsa;
    const QMetaObject::Connection connection = QObject::connect(
        rtmsa.data(), &Measurement::notify, input, [input, weak]() { emit input->notify(weak.toStrongRef()); }, Qt::DirectConnection);
    rtmsa->setValue(replay.block(0, blockSize));
    std::atomic<bool> fed{false};
    std::thread feeder([&]() {
        for (int index = 1; index < blocks; ++index) {
            rtmsa->setValue(replay.block(index, blockSize));
        }
        fed = true;
    });
    const bool finished = QTest::qWaitFor([&]() { return fed.load() && done(); }, 300000);
    if (!fed) {
        feeder.detach(); // a plugin that hangs leaves the thread to the process
        return false;
    }
    feeder.join();
    QObject::disconnect(connection);
    return finished;
}

//=============================================================================================================

/** @return Every @p step th index of 0..count-1. */
inline std::vector<int> every(int count, int step)
{
    std::vector<int> picks;
    picks.reserve(static_cast<std::size_t>(count / step + 1));
    for (int i = 0; i < count; i += step) {
        picks.push_back(i);
    }
    return picks;
}

//=============================================================================================================

inline Eigen::MatrixXd rows_of(const Eigen::MatrixXd& matrix, const std::vector<int>& rows)
{
    return matrix(rows, Eigen::placeholders::all);
}

//=============================================================================================================

/** @return The 4x4 matrix of a transform as doubles. */
inline Eigen::MatrixXd matrix_of(const Transform& transform)
{
    return transform.trans.cast<double>();
}

//=============================================================================================================

/** @return The upper triangle (with the diagonal) of a square matrix, column by column, as one column. */
inline Eigen::MatrixXd upper_triangle(const Eigen::MatrixXd& matrix)
{
    const Eigen::Index n = matrix.rows();
    Eigen::MatrixXd values(n * (n + 1) / 2, 1);
    Eigen::Index k = 0;
    for (Eigen::Index col = 0; col < n; ++col) {
        for (Eigen::Index row = 0; row <= col; ++row) {
            values(k++, 0) = matrix(row, col);
        }
    }
    return values;
}

//=============================================================================================================

/** @return Per row: RMS, minimum and maximum. */
inline Eigen::MatrixXd row_statistics(const Eigen::MatrixXd& matrix)
{
    Eigen::MatrixXd stats(matrix.rows(), 3);
    stats.col(0) = (matrix.rowwise().squaredNorm() / static_cast<double>(std::max<Eigen::Index>(1, matrix.cols()))).cwiseSqrt();
    stats.col(1) = matrix.rowwise().minCoeff();
    stats.col(2) = matrix.rowwise().maxCoeff();
    return stats;
}

//=============================================================================================================

/** Accepts the next modal input dialog with @p text, as a user naming a recording. */
inline void answer_next_input_dialog(const QString& text)
{
    auto* timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, timer, [timer, text]() {
        if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
            dialog->setTextValue(text);
            dialog->accept();
            timer->stop();
            timer->deleteLater();
        }
    });
    timer->start(10);
}

//=============================================================================================================

/** @return The bytes of the FIFF files under @p directory. */
inline qint64 fiff_bytes(const QString& directory)
{
    qint64 bytes = 0;
    QDirIterator files(directory, {"*.fif"}, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        bytes += files.nextFileInfo().size();
    }
    return bytes;
}

//=============================================================================================================

/**
 * Captures the writetofile plugin (capture_recording.cpp): @p blocks blocks of @p input recorded under @p directory.
 */
void capture_recording(const Replay& input, int blocks, const QString& directory, ManifestWriter& manifest);

} // namespace scan2x_capture

#endif // MNE_TESTS_SCAN2X_CAPTURE_SUPPORT_H
