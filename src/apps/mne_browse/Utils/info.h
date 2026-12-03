//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     info.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @date     January, 2014
 * @version  2.1.0
 * @brief    Contains general application information like: application name and version number.
 */

#ifndef INFO_H
#define INFO_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <string>


//*************************************************************************************************************
//=============================================================================================================
// DEFINE NAMESPACE MNEBROWSE
//=============================================================================================================

namespace MNEBROWSE
{

//=============================================================================================================
/**
 * Log level
 */
enum LogLevel
{
    _LogLvMin,    /**< Minimal log information */
    _LogLvNormal, /**< Normal amount of log information */
    _LogLvMax     /**< Accurate logging */
};


//=============================================================================================================
/**
 * Log kind
 */
enum LogKind
{
    _LogKndMessage, /**< Normal log message */
    _LogKndWarning, /**< Warning log message */
    _LogKndError    /**< Error log message */
};


//=============================================================================================================
/**
 * DECLARE CLASS CInfo
 *
 * @brief The CInfo class provides application information.
 */
class CInfo
{
public:
    //=========================================================================================================
    /**
     * Returns the short form of the application name.
     *
     * @return a string containing the short application name.
     */
    static constexpr const char* AppNameShort()
    {
        return "mne_browse";
    }

    //=========================================================================================================
    /**
     * Returns the full name of the application.
     *
     * @return the full application name.
     */
    static constexpr const char* AppName()
    {
        return "Extended raw fiff data browsing and editing.";
    }

    //=========================================================================================================
    /**
     * Returns the organization name.
     *
     * @return the organization name.
     */
    static constexpr const char* OrganizationName()
    {
        return "MNE-CPP";
    }

    //=========================================================================================================
    /**
     * Returns the major version number.
     *
     * @return the major version number.
     */
    static int MajorVersion()
    {
        return 1;
    }

    //=========================================================================================================
    /**
     * Returns the minor version number.
     *
     * @return the minor version number.
     */
    static int MinorVersion()
    {
        return 2;
    }

    //=========================================================================================================
    /**
     * Returns the revision version number.
     *
     * @return the revision version number.
     */
    static int RevisionVersion()
    {
        return 0;
    }

    //=========================================================================================================
    /**
     * Returns the build version number.
     *
     * @return the build version number.
     */
    static int BuildVersion()
    {
        return 224;
    }

    //=========================================================================================================
    /**
     * Returns the version of the application.
     *
     * @return the version, major.minor.revision-build.
     */
    static std::string AppVersion()
    {
        return std::format("{}.{}.{}-{}", MajorVersion(), MinorVersion(), RevisionVersion(), BuildVersion());
    }
};

} //NAMESPACE

#endif // INFO_H
