//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ieeg_implantation.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    sEEG / ECoG implantation: contacts grouped into depth leads, strips and grids.
 *
 * An implantation lists every contact with its position and groups the contacts into leads,
 * ordered along the lead (contact 1 first). The lead type decides how the contacts relate:
 * neighbours along a depth lead or strip, or rows and columns on a grid. Re-referencing and
 * display build on these neighbourhoods.
 */

#ifndef CHANNELS_IEEG_IMPLANTATION_H
#define CHANNELS_IEEG_IMPLANTATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/channels/channels_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Kind of lead a contact sits on.
 */
enum class IEEGLeadType
{
    Depth, /**< Stereotactic depth lead (sEEG): contacts in a line inside the brain. */
    Strip, /**< Subdural strip (ECoG): one row of contacts on the cortex. */
    Grid   /**< Subdural grid (ECoG): rows x columns of contacts on the cortex. */
};

//=============================================================================================================
/**
 * @brief One recording contact.
 *
 * @snippet ex_ieeg/main.cpp ieeg_implantation_usage
 */
struct CHANNELSSHARED_EXPORT IEEGContact
{
    std::string name;                                   /**< Contact (channel) name, e.g. "LA3". */
    Eigen::Vector3f position = Eigen::Vector3f::Zero(); /**< Position in metres, in the frame of the implantation. */
    std::string lead;                                   /**< Lead name; empty when building derives it from the contact name. */
};

//=============================================================================================================
/**
 * @brief One lead: a depth shaft, a strip or a grid.
 *
 * @snippet ex_ieeg/main.cpp ieeg_implantation_usage
 */
struct CHANNELSSHARED_EXPORT IEEGLead
{
    std::string name;                        /**< Lead name, e.g. "LA" or "GridA". */
    IEEGLeadType type = IEEGLeadType::Depth; /**< Lead type. */
    std::vector<int> contacts;               /**< Contact indices in order along the lead, contact 1 first. */
    int rows = 0;                            /**< Grid shape when known (rows x cols == contact count), else 0. */
    int cols = 0;                            /**< Grid shape when known, else 0. */
};

//=============================================================================================================
/**
 * @brief Contacts of an sEEG / ECoG implantation and the leads they belong to.
 *
 * @snippet ex_ieeg/main.cpp ieeg_implantation_usage
 */
class CHANNELSSHARED_EXPORT IEEGImplantation
{
public:
    /** Leads whose closest neighbouring contacts are nearer than this are depth leads. */
    static constexpr float kMaxDepthSpacing = 0.006f;

    IEEGImplantation() = default;

    //=========================================================================================================
    /**
     * Group contacts into leads.
     *
     * A contact without a lead name belongs to the lead named like the contact without its
     * trailing number (`LA1`, `LA10` -> `LA`; `A'1` stays apart from `A1`, the prime marking the
     * other hemisphere). Within a lead, contacts are ordered by that number. A lead whose closest
     * neighbouring contacts are less than @ref kMaxDepthSpacing apart is a depth lead, others
     * are strips.
     *
     * @param[in] contacts          Contacts, positions in metres.
     * @param[in] coordinateSystem  Name of the frame of the positions, e.g. "ACPC".
     */
    explicit IEEGImplantation(const std::vector<IEEGContact>& contacts, const std::string& coordinateSystem = {});

    /** @return All contacts. */
    const std::vector<IEEGContact>& contacts() const
    {
        return m_contacts;
    }

    /** @return All leads, in order of their first contact. */
    const std::vector<IEEGLead>& leads() const
    {
        return m_leads;
    }

    /** @return Name of the frame of the positions, e.g. "ACPC"; empty when unknown. */
    const std::string& coordinateSystem() const
    {
        return m_coordinateSystem;
    }

    /** @return True without contacts. */
    bool empty() const
    {
        return m_contacts.empty();
    }

    /**
     * Set a lead's type when it is declared rather than inferred.
     *
     * @param[in] lead  Lead name.
     * @param[in] type  Lead type.
     * @param[in] rows  Grid rows, or 0 when unknown.
     * @param[in] cols  Grid columns, or 0 when unknown.
     * @return False when there is no such lead. A shape that does not match the contact count is dropped.
     */
    bool setLeadType(const std::string& lead, IEEGLeadType type, int rows = 0, int cols = 0);

    /**
     * @param[in] name  Contact name.
     * @return Index of the contact, or -1.
     */
    int index_of(const std::string& name) const;

    /** @return Contact positions, one row per contact, in metres. */
    Eigen::MatrixX3f positions() const;

    /**
     * @return True when the positions are scanner RAS of the subject's T1, which MNE-BIDS reads
     *         the BIDS iEEG systems "ACPC" and "ScanRAS" as. Such positions must be moved into
     *         the surface (tkr) RAS of the FreeSurfer surfaces before they are drawn on them.
     */
    bool isScannerRas() const;

    /**
     * @param[in] trans  Affine, in metres, from the current frame to the new one.
     * @param[in] frame  Name of the new frame.
     * @return A copy with every position transformed; leads are unchanged.
     */
    IEEGImplantation transformed(const Eigen::Matrix4f& trans, const std::string& frame) const;

private:
    std::vector<IEEGContact> m_contacts;
    std::vector<IEEGLead> m_leads;
    std::string m_coordinateSystem;
};

} // namespace mne

#endif // CHANNELS_IEEG_IMPLANTATION_H
