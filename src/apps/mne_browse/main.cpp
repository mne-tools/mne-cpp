//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @date     January, 2014
 * @version  2.1.0
 * @brief    Implements the mne_browse GUI application.
 */

//*************************************************************************************************************
//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <stdio.h>
#include <mne/base/base.h>
#include "Windows/mainwindow.h"
#include "Utils/info.h"


//*************************************************************************************************************
//=============================================================================================================
// Qt INCLUDES
//=============================================================================================================

#include <QtGui>
#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDateTime>
#include <QDir>
#include <QSplashScreen>
#include <QThread>
#include <QTimer>

#include <memory>


//*************************************************************************************************************
//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEBROWSE;


//*************************************************************************************************************
//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

MainWindow* mainWindow = nullptr;


//*************************************************************************************************************

/** The @ref mne::Log sink of MNE Browse: writes every message to the log window of the main window. */
void writeToLogWindow(mne::Log::Level type, std::string_view message)
{
    if (!mainWindow)
        return;

    const QString msg = QString::fromUtf8(message.data(), static_cast<qsizetype>(message.size()));

    QString dt = QDateTime::currentDateTime().toString("dd/MM/yyyy hh:mm:ss");
    QString txt = QString("[%1] ").arg(dt);

    LogKind kind = _LogKndMessage;
    LogLevel level = _LogLvMax;
    switch (type) {
        case mne::Log::Level::Debug:
            txt += QString("{Debug} \t\t %1").arg(msg);
            kind = _LogKndMessage;
            level = _LogLvMax;
            break;
        case mne::Log::Level::Warning:
            txt += QString("{Warning} \t %1").arg(msg);
            kind = _LogKndWarning;
            level = _LogLvNormal;
            break;
        case mne::Log::Level::Critical:
            txt += QString("{Critical} \t %1").arg(msg);
            kind = _LogKndError;
            level = _LogLvMin;
            break;
        case mne::Log::Level::Info:
            return;
    }

    // writeToLog() modifies a QTextEdit — safe only from the GUI thread.
    // Messages emitted on background threads are queued to the main thread.
    if (QThread::currentThread() == qApp->thread()) {
        mainWindow->writeToLog(txt, kind, level);
    } else {
        QString capturedTxt = txt;
        LogKind capturedKind = kind;
        LogLevel capturedLevel = level;
        QMetaObject::invokeMethod(mainWindow, [capturedTxt, capturedKind, capturedLevel]() { mainWindow->writeToLog(capturedTxt, capturedKind, capturedLevel); }, Qt::QueuedConnection);
    }
}


//=============================================================================================================
// MAIN
int main(int argc, char* argv[])
{
    mne::Log::set_sink(writeToLogWindow);
    QApplication a(argc, argv);

    //set application settings
    QCoreApplication::setOrganizationName(CInfo::OrganizationName());
    QCoreApplication::setApplicationName(CInfo::AppNameShort());
    QCoreApplication::setApplicationVersion(QString::fromStdString(CInfo::AppVersion()));

    // -------------------------------------------------------------------------
    // Command-line argument parsing
    // -------------------------------------------------------------------------
    QCommandLineParser parser;
    parser.setApplicationDescription(
        "MNE Browse — raw FIFF data viewer and processor.\n"
        "Qt equivalent of the MNE C tool mne_browse_raw.");
    parser.addHelpOption();
    parser.addVersionOption();

    // --cd <dir>  Change the initial working directory
    QCommandLineOption cdOption("cd",
                                "Change the initial working directory to <dir>.",
                                "dir");
    parser.addOption(cdOption);

    // --raw <file>  Open a raw FIFF file on startup
    QCommandLineOption rawOption("raw",
                                 "Raw FIFF input file to open on startup.",
                                 "file");
    parser.addOption(rawOption);

    // --events <file>  Load an event/trigger file on startup
    QCommandLineOption eventsOption("events",
                                    "FIFF event file (*-eve.fif) to load alongside the raw data.",
                                    "file");
    parser.addOption(eventsOption);

    // --highpass <Hz>  High-pass corner frequency
    QCommandLineOption highpassOption(QStringList() << "highpass" << "hp",
                                      "High-pass filter corner frequency in Hz.",
                                      "Hz");
    parser.addOption(highpassOption);

    // --lowpass <Hz>  Low-pass corner frequency
    QCommandLineOption lowpassOption(QStringList() << "lowpass" << "lp",
                                     "Low-pass filter corner frequency in Hz.",
                                     "Hz");
    parser.addOption(lowpassOption);

    parser.process(a);

    // Apply --cd before anything else
    if (parser.isSet(cdOption)) {
        const QString dir = parser.value(cdOption);
        if (!QDir::setCurrent(dir)) {
            mne::Log::warning("[mne_browse] --cd: could not change to directory: {}", dir.toStdString());
        }
    }

    // Collect remaining options to hand to the window after it is shown
    const QString rawFile = parser.isSet(rawOption) ? parser.value(rawOption) : QString();
    const QString eventsFile = parser.isSet(eventsOption) ? parser.value(eventsOption) : QString();

    bool hpOk = false, lpOk = false;
    double highpass = parser.isSet(highpassOption) ? parser.value(highpassOption).toDouble(&hpOk) : -1.0;
    double lowpass = parser.isSet(lowpassOption) ? parser.value(lowpassOption).toDouble(&lpOk) : -1.0;
    if (parser.isSet(highpassOption) && !hpOk) {
        mne::Log::warning("[mne_browse] --highpass: invalid value '{}', ignoring.", parser.value(highpassOption).toStdString());
        highpass = -1.0;
    }
    if (parser.isSet(lowpassOption) && !lpOk) {
        mne::Log::warning("[mne_browse] --lowpass: invalid value '{}', ignoring.", parser.value(lowpassOption).toStdString());
        lowpass = -1.0;
    }

    // -------------------------------------------------------------------------
    // Launch main window
    // -------------------------------------------------------------------------
    //show splash screen for 1 second
    QPixmap pixmap(":/Resources/Images/splashscreen_mne_browse.png");
    QSplashScreen splash(pixmap);
    splash.show();
    QThread::sleep(1);

    auto pMainWindow = std::make_unique<MainWindow>();
    mainWindow = pMainWindow.get();
    mainWindow->show();

    splash.finish(mainWindow);

    // Defer CLI option application until after the first event-loop iteration.
    // This ensures the window is fully laid out (widgets have non-zero sizes) before
    // the raw browser lays out its time window, which needs a valid width.
    if (!rawFile.isEmpty() || highpass >= 0.0 || lowpass >= 0.0) {
        MainWindow* win = mainWindow;
        QTimer::singleShot(0, win, [win, rawFile, eventsFile, highpass, lowpass]() {
            win->applyCommandLineOptions(rawFile, eventsFile, highpass, lowpass);
        });
    }

    const int iResult = a.exec();

    // The log handler writes to the main window only while it exists
    mainWindow = nullptr;
    return iResult;
}
