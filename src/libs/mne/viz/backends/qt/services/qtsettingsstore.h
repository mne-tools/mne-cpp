//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qtsettingsstore.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    QtSettingsStore stores the view state of mne_viz in a QSettings.
 */

#ifndef VIZ_QT_QTSETTINGSSTORE_H
#define VIZ_QT_QTSETTINGSSTORE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/viz_qt_global.h>

#include <mne/viz/host/settings_store.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class QSettings;

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

//=============================================================================================================
/**
 * @brief viz::SettingsStore on a QSettings: the application's own, or one it is given and does not own.
 *
 * Booleans, integers and numbers are written as such, so settings written before keep their types.
 *
 * @since 3.0.0
 */
class VIZQTSHARED_EXPORT QtSettingsStore : public viz::SettingsStore
{
public:
    /**
     * Stores in the application's settings (a default-constructed QSettings: organisation and application name).
     *
     * @since 3.0.0
     */
    QtSettingsStore();

    /**
     * @param[in] settings   Settings to read and write; must outlive the store.
     */
    explicit QtSettingsStore(QSettings& settings);

    ~QtSettingsStore() override;

    QtSettingsStore(const QtSettingsStore&) = delete;
    QtSettingsStore& operator=(const QtSettingsStore&) = delete;

    std::optional<viz::SettingValue> value(const std::string& key) const override;
    void set_value(const std::string& key, const viz::SettingValue& value) override;
    std::vector<std::string> child_keys(const std::string& group) const override;

private:
    std::unique_ptr<QSettings> m_owned; /**< The application's settings, if no others were given. */
    QSettings& m_settings;              /**< The wrapped settings. */
};

} // namespace mne::viz::qt

#endif // VIZ_QT_QTSETTINGSSTORE_H
