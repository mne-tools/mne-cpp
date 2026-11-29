//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     freesurfer_stub.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Installs the mne_freesurfer_stub executable as a fake FreeSurfer and reads back the calls it recorded.
 *
 * The stub (common/freesurfer_stub/freesurfer_stub.cpp) is copied into <home>/bin under the name of every FreeSurfer
 * program a tool runs. The test passes environment() to the tool's QProcess; afterwards calls() lists each program
 * run, in order, as its name followed by its arguments:
 *
 * @code
 * FreeSurferStub stub(m_tempDir.filePath("fs"), DATA_DIR);
 * QVERIFY(stub.install({"mri_watershed"}));
 * proc.setProcessEnvironment(stub.environment());
 * ...
 * QCOMPARE(stub.calls().front().front(), QString("mri_watershed"));
 * @endcode
 */

#ifndef MNE_TESTFRAMES_FREESURFER_STUB_H
#define MNE_TESTFRAMES_FREESURFER_STUB_H

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QDir>
#include <QFile>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

//=============================================================================================================
/**
 * @brief A fake $FREESURFER_HOME whose bin directory holds copies of mne_freesurfer_stub.
 */
class FreeSurferStub
{
public:
    /**
     * @param[in] home       Directory to use as $FREESURFER_HOME (created on install()).
     * @param[in] fixtures   Directory holding the files the stub copies as program outputs.
     */
    FreeSurferStub(const QString& home, const QString& fixtures)
    : m_home(home)
    , m_fixtures(fixtures)
    {
    }

    /** The fake $FREESURFER_HOME. */
    QString home() const
    {
        return m_home;
    }

    /** The fake $FREESURFER_HOME/bin. */
    QString binDir() const
    {
        return m_home + "/bin";
    }

    /** The file the stub appends its calls to. */
    QString logFile() const
    {
        return m_home + "/calls.log";
    }

    /**
     * Copies the stub into binDir() once per program name (also with .exe on Windows, for PATH lookups).
     *
     * @param[in] programs   FreeSurfer program names.
     * @return Whether every copy succeeded.
     */
    bool install(const QStringList& programs) const
    {
        if (!QDir().mkpath(binDir()))
            return false;
        QStringList names;
        for (const QString& program : programs) {
            names << program;
#ifdef Q_OS_WIN
            names << program + ".exe";
#endif
        }
        for (const QString& name : names) {
            const QString target = binDir() + "/" + name;
            QFile::remove(target);
            if (!QFile::copy(QStringLiteral(MNE_FREESURFER_STUB), target))
                return false;
            QFile::setPermissions(target, QFile::permissions(target) | QFileDevice::ExeOwner | QFileDevice::ExeGroup | QFileDevice::ExeOther);
        }
        return true;
    }

    /**
     * The system environment with FREESURFER_HOME, the stub's settings, and binDir() first on PATH.
     *
     * @param[in] fail   Comma-separated program names that exit with code 3.
     * @param[in] omit   Comma-separated output file names the stub does not write.
     */
    QProcessEnvironment environment(const QString& fail = QString(), const QString& omit = QString()) const
    {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("FREESURFER_HOME", m_home);
        env.insert("FS_STUB_LOG", logFile());
        env.insert("FS_STUB_FIXTURES", m_fixtures);
        env.insert("FS_STUB_FAIL", fail);
        env.insert("FS_STUB_OMIT", omit);
        env.insert("PATH", QDir::toNativeSeparators(binDir()) + QDir::listSeparator() + env.value("PATH"));
        env.remove("MNE_BIN_DIR");
        env.remove("MNE_ROOT");
        return env;
    }

    /** Each recorded call as the program name followed by its arguments, in call order. */
    QList<QStringList> calls() const
    {
        QList<QStringList> result;
        QFile file(logFile());
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            return result;
        for (const QString& line : QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts))
            result << line.split('\t');
        return result;
    }

    /** Forgets the recorded calls. */
    void clearCalls() const
    {
        QFile::remove(logFile());
    }

private:
    QString m_home;
    QString m_fixtures;
};

#endif // MNE_TESTFRAMES_FREESURFER_STUB_H
