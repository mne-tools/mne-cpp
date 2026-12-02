//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     coregistration.cpp
 * @author   Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.6
 * @date     August, 2020
 * @brief    Definition of the CoRegistration class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include "coregistration.h"

#include <anShared/Management/analyzedata.h>
#include <anShared/Management/communicator.h>
#include <anShared/Model/bemdatamodel.h>
#include <mne/viz/backends/qt/kit/panelwidget.h>
#include <mne/viz/panels/coregistration_panel.h>
#include <mne/core/dig_point_set.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/surface/surface_projector.h>
#include <mne/fwd/surface/coregistration.h>
#include <mne/base/string_utils.h>
#include <mne/base/thread_pool.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/fiff/fiff_dig_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QListWidgetItem>
#include <QVector>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace COREGISTRATIONPLUGIN;
using namespace mne::analyze;
using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

CoRegistration::CoRegistration()
: m_fRMSE(0.0f)
, m_iNDiscarded(0)
, m_pCoregPanel(std::make_shared<CoregistrationPanel>())
{
    m_vecBemDataModels = QVector<QSharedPointer<mne::analyze::AbstractModel>>();

    // init fiducial dig point set with three DigPoints
    m_digFidMri = DigPointSet();
    DigPoint digLPA = DigPoint();
    DigPoint digNAS = DigPoint();
    DigPoint digRPA = DigPoint();

    digLPA.kind = FIFFV_POINT_CARDINAL;
    digNAS.kind = FIFFV_POINT_CARDINAL;
    digRPA.kind = FIFFV_POINT_CARDINAL;
    digLPA.ident = FIFFV_POINT_LPA;
    digNAS.ident = FIFFV_POINT_NASION;
    digRPA.ident = FIFFV_POINT_RPA;
    digLPA.coord_frame = FIFFV_COORD_MRI;
    digNAS.coord_frame = FIFFV_COORD_MRI;
    digRPA.coord_frame = FIFFV_COORD_MRI;

    m_digFidMri = DigPointSet({digLPA, digNAS, digRPA});
    m_iFiducial = 0;
}

//=============================================================================================================

CoRegistration::~CoRegistration()
{
    if (m_Future.valid()) {
        m_Future.wait();
    }
}

//=============================================================================================================

QSharedPointer<AbstractPlugin> CoRegistration::clone() const
{
    QSharedPointer<CoRegistration> pCoRegistrationClone = QSharedPointer<CoRegistration>::create();
    return pCoRegistrationClone;
}

//=============================================================================================================

void CoRegistration::init()
{
    m_pCommu = new Communicator(this);
}

//=============================================================================================================

void CoRegistration::unload()
{
}

//=============================================================================================================

QString CoRegistration::getName() const
{
    return "Co-Registration";
}

//=============================================================================================================

QMenu* CoRegistration::getMenu()
{
    return nullptr;
}

//=============================================================================================================

QDockWidget* CoRegistration::getControl()
{
    // Coregistration Settings
    auto pControlDock = std::make_unique<QDockWidget>(getName());
    CoregistrationPanel::Callbacks callbacks;
    callbacks.bem_changed = [this](const std::string& name) {
        onChangeSelectedBem(QString::fromStdString(name));
    };
    callbacks.digitizers_loaded = [this](const std::filesystem::path& file) {
        onDigitizersChanged(file);
    };
    callbacks.fiducials_loaded = [this](const std::filesystem::path& file) {
        onFiducialsChanged(file);
    };
    callbacks.fiducials_stored = [this](const std::filesystem::path& file) {
        onStoreFiducials(file);
    };
    callbacks.transformation_loaded = [this](const std::filesystem::path& file) {
        onLoadTrans(file);
    };
    callbacks.transformation_stored = [this](const std::filesystem::path& file) {
        onStoreTrans(file);
    };
    callbacks.fit_fiducials = [this]() {
        onFitFiducials();
    };
    callbacks.fit_icp = [this]() {
        onFitICP();
    };
    callbacks.transformation_changed = [this]() {
        onUpdateTrans();
    };
    callbacks.picking_changed = [this](bool on) {
        onPickFiducials(on);
    };
    callbacks.fiducial_changed = [this](int fiducial) {
        onPickedFiducialChanged(fiducial);
    };
    m_pCoregPanel->set_callbacks(std::move(callbacks));
    auto* pPanelWidget = new PanelWidget(m_pCoregPanel, QString("MNEANALYZE/%1").arg(this->getName()), pControlDock.get());

    pControlDock->setAllowedAreas(Qt::RightDockWidgetArea | Qt::LeftDockWidgetArea);
    pControlDock->setWidget(pPanelWidget);
    pControlDock->setObjectName(getName());

    // automaticly load Bem if available
    onChangeSelectedBem(QString::fromStdString(m_pCoregPanel->bem()));

    return pControlDock.release();
}

//=============================================================================================================

QWidget* CoRegistration::getView()
{
    return nullptr;
}

//=============================================================================================================

void CoRegistration::handleEvent(QSharedPointer<Event> e)
{
    switch (e->getType()) {
        case EVENT_TYPE::NEW_FIDUCIAL_PICKED:
            onSetFiducial(e->getData().value<QVector3D>());
            break;
        case EVENT_TYPE::SELECTED_MODEL_CHANGED:
            onModelChanged(e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>());
            break;
        case EVENT_TYPE::MODEL_REMOVED:
            onModelRemoved(e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>());
            break;
        default:
            Log::warning("[CoRegistration::handleEvent] received an Event that is not handled by switch-cases");
            break;
    }
}

//=============================================================================================================

QVector<EVENT_TYPE> CoRegistration::getEventSubscriptions(void) const
{
    QVector<EVENT_TYPE> temp;
    temp.push_back(NEW_FIDUCIAL_PICKED);
    temp.push_back(SELECTED_MODEL_CHANGED);
    temp.push_back(MODEL_REMOVED);
    return temp;
}

//=============================================================================================================

void CoRegistration::updateBemList(QSharedPointer<mne::analyze::AbstractModel> pNewModel)
{
    // check first if model was already added and if the passed model is actually a BemDataModel
    if (!m_vecBemDataModels.contains(pNewModel) && pNewModel->getType() == ANSHAREDLIB_BEMDATA_MODEL) {
        m_vecBemDataModels.append(pNewModel);
        showBemList();
    }
}

//=============================================================================================================

void CoRegistration::showBemList()
{
    std::vector<std::string> names;
    names.reserve(static_cast<std::size_t>(m_vecBemDataModels.size()));
    for (const auto& pBemDataModel : m_vecBemDataModels) {
        names.push_back(pBemDataModel->getModelName().toStdString());
    }
    m_pCoregPanel->set_bems(names);
    // The panel keeps the chosen BEM if it is still there, else it chooses the first one
    onChangeSelectedBem(QString::fromStdString(m_pCoregPanel->bem()));
}

//=============================================================================================================

void CoRegistration::onChangeSelectedBem(const QString& sText)
{
    QSharedPointer<mne::analyze::BemDataModel> pBemDataModel;

    for (auto& bemDataModel : m_vecBemDataModels) {
        if (bemDataModel->getModelName() == sText && sText != m_sCurrentSelectedBem) {
            // update current selected Bem
            pBemDataModel = qSharedPointerCast<BemDataModel>(bemDataModel);
            m_pBem = std::shared_ptr<BEMSurfaceSet>(pBemDataModel->getBem());
            m_sCurrentSelectedBem = sText;

            // send event to 3DView etc.
            QVariant data = QVariant::fromValue(pBemDataModel);
            m_pCommu->publishEvent(EVENT_TYPE::SELECTED_BEM_CHANGED, data);
            return;
        }
    }
}

//=============================================================================================================

void CoRegistration::onPickFiducials(const bool bActivatePicking)
{
    // rotate camera to recently selected fiducial in 3DView
    if (bActivatePicking) {
        onPickedFiducialChanged(m_pCoregPanel->fiducial());
    }

    QVariant data = QVariant::fromValue(bActivatePicking);
    m_pCommu->publishEvent(EVENT_TYPE::FID_PICKING_STATUS, data);
}

//=============================================================================================================

void CoRegistration::onSetFiducial(const QVector3D vecResult)
{
    // Connect to 3DView and activate ObjectPicking
    fiff_float_t r[3]; /**< Point location. */
    for (int i = 0; i < 3; i++) {
        r[i] = vecResult[i];
    }
    fiff_int_t iFiducial = m_pCoregPanel->fiducial();
    switch (iFiducial) {
        case FIFFV_POINT_LPA:
            m_digFidMri[0].r[0] = r[0];
            m_digFidMri[0].r[1] = r[1];
            m_digFidMri[0].r[2] = r[2];
            break;
        case FIFFV_POINT_NASION:
            m_digFidMri[1].r[0] = r[0];
            m_digFidMri[1].r[1] = r[1];
            m_digFidMri[1].r[2] = r[2];
            break;
        case FIFFV_POINT_RPA:
            m_digFidMri[2].r[0] = r[0];
            m_digFidMri[2].r[1] = r[1];
            m_digFidMri[2].r[2] = r[2];
            break;
    }
    if (iFiducial == FIFFV_POINT_LPA || iFiducial == FIFFV_POINT_NASION || iFiducial == FIFFV_POINT_RPA) {
        // The panel steps to the next fiducial, which the 3D view turns to
        m_pCoregPanel->set_fiducial(Eigen::Vector3f(vecResult.x(), vecResult.y(), vecResult.z()));
        onPickedFiducialChanged(m_pCoregPanel->fiducial());
    }

    QVariant data = QVariant::fromValue(m_digFidMri);
    m_pCommu->publishEvent(EVENT_TYPE::NEW_FIDUCIALS_ADDED, data);

    return;
}

//=============================================================================================================

void CoRegistration::onPickedFiducialChanged(const int iFiducial)
{
    m_iFiducial = iFiducial;
    QVariant data = QVariant::fromValue(iFiducial);
    m_pCommu->publishEvent(EVENT_TYPE::FIDUCIAL_CHANGED, data);
}

//=============================================================================================================

void CoRegistration::onDigitizersChanged(const std::filesystem::path& sFilePath)
{
    auto digSet = read_dig_fif(sFilePath);
    if (!digSet) {
        Log::warning("[CoRegistration::onDigitizersChanged] {}", digSet.error().what());
        return;
    }
    m_digSetHead = std::move(*digSet);

    // send digitizer to 3DView
    QVariant data = QVariant::fromValue(m_digSetHead);
    m_pCommu->publishEvent(EVENT_TYPE::NEW_DIGITIZER_ADDED, data);

    // set transformation if not empty
    if (!m_transHeadMri.empty()) {
        QVariant transData = QVariant::fromValue(m_transHeadMri);
        m_pCommu->publishEvent(EVENT_TYPE::NEW_TRANS_AVAILABE, transData);
    }

    return;
}

//=============================================================================================================

void CoRegistration::onFiducialsChanged(const std::filesystem::path& sFilePath)
{
    auto fiducials = read_dig_fif(sFilePath);
    if (!fiducials) {
        Log::warning("[CoRegistration::onFiducialsChanged] {}", fiducials.error().what());
        return;
    }
    m_digFidMri = std::move(*fiducials);

    QVariant data = QVariant::fromValue(m_digFidMri);
    m_pCommu->publishEvent(EVENT_TYPE::NEW_FIDUCIALS_ADDED, data);
    return;
}

//=============================================================================================================

void CoRegistration::onStoreFiducials(const std::filesystem::path& sFilePath)
{
    if (auto written = write_dig(sFilePath, m_digFidMri); !written) {
        Log::warning("[CoRegistration::onStoreFiducials] {}", written.error().what());
    }
}

//=============================================================================================================

void CoRegistration::onLoadTrans(const std::filesystem::path& sFilePath)
{
    const auto read = mne::read_trans(sFilePath);
    if (!read) {
        Log::warning("[CoRegistration::onLoadTrans] {}", read.error().what());
        return;
    }
    mne::Transform transTemp = *read;

    // Transformation parameters
    Vector3f vecRot;
    Vector3f vecScale;
    Vector3f vecTrans;

    // check for type of transformation
    if (transTemp.from == FIFFV_COORD_HEAD && transTemp.to == FIFFV_COORD_MRI) {
        m_transHeadMri.clear();
        m_transHeadMri = mne::Transform(transTemp);

        // Update Widget
        getParamFromTrans(m_transHeadMri.trans, vecRot, vecTrans, vecScale);
        m_pCoregPanel->set_transformation(vecTrans, vecRot, vecScale);

        // Send event
        QVariant data = QVariant::fromValue(m_transHeadMri);
        m_pCommu->publishEvent(EVENT_TYPE::NEW_TRANS_AVAILABE, data);

    } else if (transTemp.from == FIFFV_COORD_MRI && transTemp.to == FIFFV_COORD_HEAD) {
        transTemp.invert_transform();
        m_transHeadMri = mne::Transform(transTemp);

        // Update Widget
        getParamFromTrans(m_transHeadMri.trans, vecRot, vecTrans, vecScale);
        m_pCoregPanel->set_transformation(vecTrans, vecRot, vecScale);

        // send event
        QVariant data = QVariant::fromValue(m_transHeadMri);
        m_pCommu->publishEvent(EVENT_TYPE::NEW_TRANS_AVAILABE, data);
    } else {
        Log::debug("[CoRegistration::onLoadTrans] Loaded Transformation from: {} to: {} is not suitable for co-registration.", mne::Transform::frame_name(transTemp.from), mne::Transform::frame_name(transTemp.to));
    }
    return;
}

//=============================================================================================================

void CoRegistration::onStoreTrans(const std::filesystem::path& sFilePath)
{
    if (!m_transHeadMri.empty()) {
        if (const auto written = write_trans(sFilePath, m_transHeadMri); !written) {
            Log::warning("[CoRegistration::onStoreTrans] {}", written.error().what());
        }
    }
    return;
}

//=============================================================================================================

void CoRegistration::onFitFiducials()
{
    if (m_digSetHead.empty() || m_digFidMri.empty() || m_pBem->empty()) {
        Log::warning("[CoRegistration::onFitFiducials] Make sure to load all the necessary data.");
        return;
    }

    // get values from view
    bool bScale = m_pCoregPanel->auto_scale();
    float fWeightLPA = m_pCoregPanel->weight_lpa();
    float fWeightNAS = m_pCoregPanel->weight_nasion();
    float fWeightRPA = m_pCoregPanel->weight_rpa();

    // Pair the head and MRI fiducials by identity; the two files need not list them in the same order
    Matrix3f matHead;
    Matrix3f matMri;
    Matrix4f matTrans;
    Vector3f vecWeights; // LPA, Nasion, RPA
    float fScale = 0.0;

    const int fiducials[3] = {FIFFV_POINT_LPA, FIFFV_POINT_NASION, FIFFV_POINT_RPA};
    const float weights[3] = {fWeightLPA, fWeightNAS, fWeightRPA};
    for (int i = 0; i < 3; ++i) {
        const DigPoint* pHead = nullptr;
        const DigPoint* pMri = nullptr;
        for (int k = 0; k < std::ssize(m_digSetHead); ++k) {
            if (m_digSetHead[k].kind == FIFFV_POINT_CARDINAL && m_digSetHead[k].ident == fiducials[i])
                pHead = &m_digSetHead[k];
        }
        for (int k = 0; k < std::ssize(m_digFidMri); ++k) {
            if (m_digFidMri[k].kind == FIFFV_POINT_CARDINAL && m_digFidMri[k].ident == fiducials[i])
                pMri = &m_digFidMri[k];
        }
        if (!pHead || !pMri) {
            Log::warning("[CoRegistration::onFitFiducials] LPA, nasion and RPA are needed in both the digitizer and the MRI fiducials.");
            return;
        }
        matHead.row(i) << pHead->r[0], pHead->r[1], pHead->r[2];
        matMri.row(i) << pMri->r[0], pMri->r[1], pMri->r[2];
        vecWeights(i) = weights[i];
    }

    // align fiducials
    if (!mne::Coregistration::fitMatchedPoints(matHead, matMri, matTrans, fScale, bScale, vecWeights)) {
        Log::warning("Point cloud registration not succesfull.");
    }

    // make transform
    fiff_int_t iFrom = FIFFV_COORD_HEAD;
    fiff_int_t iTo = FIFFV_COORD_MRI;
    m_transHeadMri = mne::Transform(iFrom, iTo, matTrans);

    // update GUI
    Vector3f vecRot;
    Vector3f vecScale;
    Vector3f vecTrans;
    getParamFromTrans(m_transHeadMri.trans, vecRot, vecTrans, vecScale);
    m_pCoregPanel->set_transformation(vecTrans, vecRot, vecScale);

    // send event
    QVariant data = QVariant::fromValue(m_transHeadMri);
    m_pCommu->publishEvent(EVENT_TYPE::NEW_TRANS_AVAILABE, data);

    return;
}

//=============================================================================================================

void CoRegistration::triggerLoadingStart(QString sMessage)
{
    m_pCommu->publishEvent(LOADING_START, QVariant::fromValue(sMessage));
}

//=============================================================================================================

void CoRegistration::triggerLoadingEnd(QString sMessage)
{
    m_pCommu->publishEvent(LOADING_END, QVariant::fromValue(sMessage));
}

//=============================================================================================================

void CoRegistration::onFitICP()
{
    if (m_digSetHead.empty() || m_digFidMri.empty() || m_pBem->empty()) {
        Log::warning("[CoRegistration::onFitICP] Make sure to load all the necessary data.");
        return;
    }

    if (m_Future.valid()) {
        Log::warning("ICP computation already taking place.");
        return;
    }

    // get icp settings from view
    setIcpProperties();

    triggerLoadingStart("Performing ICP ...");

    // start icp
    m_Future = mne::ThreadPool::global().submit([this, pThis = QPointer<CoRegistration>(this)] {
        mne::Transform transResult = this->computeICP(m_transHeadMri,
                                                      m_digSetHead,
                                                      *m_pBem);
        if (pThis) {
            QMetaObject::invokeMethod(pThis, &CoRegistration::createNewTrans, Qt::QueuedConnection);
        }
        return transResult;
    });

    return;
}

//=============================================================================================================

void CoRegistration::setIcpProperties()
{
    // get values from view
    m_bScale = m_pCoregPanel->auto_scale();
    m_fWeightLPA = m_pCoregPanel->weight_lpa();
    m_fWeightNAS = m_pCoregPanel->weight_nasion();
    m_fWeightRPA = m_pCoregPanel->weight_rpa();
    m_fWeightHPI = m_pCoregPanel->weight_hpi();
    m_fWeightHSP = m_pCoregPanel->weight_hsp();
    m_fWeightEEG = m_pCoregPanel->weight_eeg();
    m_fMaxDist = m_pCoregPanel->omit_distance();
    m_fTol = m_pCoregPanel->convergence();
    m_iMaxIter = m_pCoregPanel->max_iterations();
    m_lPickHSP = m_pCoregPanel->digitizer_kinds();
}

//=============================================================================================================

mne::Transform CoRegistration::computeICP(mne::Transform transInit,
                                          DigPointSet digSetHead,
                                          BEMSurfaceSet bemHead)
{
    // get values from members
    m_ParameterMutex.lock();
    bool bScale = m_bScale;
    float fWeightLPA = m_fWeightLPA;
    float fWeightNAS = m_fWeightNAS;
    float fWeightRPA = m_fWeightRPA;
    float fWeightHPI = m_fWeightHPI;
    float fWeightHSP = m_fWeightHSP;
    float fWeightEEG = m_fWeightEEG;
    float fMaxDist = m_fMaxDist;
    float fTol = m_fTol;
    int iMaxIter = m_iMaxIter;
    const std::vector<int> lPickHSP = m_lPickHSP;
    m_ParameterMutex.unlock();

    float fRMSE = 0.0;

    // init surface points
    std::shared_ptr<BEMSurface> bemSurface = std::make_shared<BEMSurface>(bemHead[0]);
    std::shared_ptr<SurfaceProjector> mneSurfacePoints = std::make_shared<SurfaceProjector>(*bemSurface);

    // get selected digitizers
    DigPointSet digSetHSP = digSetHead.pick_types(lPickHSP);

    VectorXf vecWeightsICP(digSetHSP.size()); // Weigths vector
    MatrixXf matHsp(digSetHSP.size(), 3);

    for (int i = 0; i < std::ssize(digSetHSP); ++i) {
        matHsp(i, 0) = digSetHSP[i].r[0];
        matHsp(i, 1) = digSetHSP[i].r[1];
        matHsp(i, 2) = digSetHSP[i].r[2];
        // set weights
        switch (digSetHSP[i].kind) {
            case FIFFV_POINT_CARDINAL:
                switch (digSetHSP[i].ident) {
                    case FIFFV_POINT_NASION:
                        vecWeightsICP(i) = fWeightNAS;
                        break;
                    case FIFFV_POINT_LPA:
                        vecWeightsICP(i) = fWeightLPA;
                        break;
                    case FIFFV_POINT_RPA:
                        vecWeightsICP(i) = fWeightRPA;
                        break;
                }
                break;
            case FIFFV_POINT_EEG:
                vecWeightsICP(i) = fWeightEEG;
                break;
            case FIFFV_POINT_HPI:
                vecWeightsICP(i) = fWeightHPI;
                break;
            case FIFFV_POINT_EXTRA:
                vecWeightsICP(i) = fWeightHSP;
                break;
        }
    }

    // discard outliers
    MatrixXf matHspClean;
    VectorXi vecTake;

    if (!mne::Coregistration::discard3DPointOutliers(mneSurfacePoints,
                                                     matHsp,
                                                     transInit,
                                                     vecTake,
                                                     matHspClean,
                                                     fMaxDist)) {
        Log::warning("Discard outliers was not succesfull.");
    }
    const int iNDiscarded = static_cast<int>(vecWeightsICP.size() - vecTake.size());

    VectorXf vecWeightsICPClean(vecTake.size());
    for (int i = 0; i < vecTake.size(); ++i) {
        vecWeightsICPClean(i) = vecWeightsICP(vecTake(i));
    }

    // icp
    mne::Coregistration::performIcp(mneSurfacePoints,
                                    matHspClean,
                                    transInit,
                                    fRMSE,
                                    bScale,
                                    iMaxIter,
                                    fTol,
                                    vecWeightsICPClean);

    // The panel is updated on the GUI thread, in createNewTrans
    m_ParameterMutex.lock();
    m_fRMSE = fRMSE;
    m_iNDiscarded = iNDiscarded;
    m_ParameterMutex.unlock();

    return transInit;
}

//=============================================================================================================

void CoRegistration::createNewTrans()
{
    m_transHeadMri = m_Future.get();

    // update GUI
    Vector3f vecRot;
    Vector3f vecScale;
    Vector3f vecTrans;
    getParamFromTrans(m_transHeadMri.trans, vecRot, vecTrans, vecScale);
    m_pCoregPanel->set_transformation(vecTrans, vecRot, vecScale);
    {
        QMutexLocker locker(&m_ParameterMutex);
        m_pCoregPanel->set_omitted_points(m_iNDiscarded);
        m_pCoregPanel->set_rmse(m_fRMSE);
    }

    // send event
    QVariant data = QVariant::fromValue(m_transHeadMri);
    m_pCommu->publishEvent(EVENT_TYPE::NEW_TRANS_AVAILABE, data);

    triggerLoadingEnd("Performing ICP ...");
}

//=============================================================================================================

void CoRegistration::onUpdateTrans()
{
    Vector3f vecRot;
    Vector3f vecScale;
    Vector3f vecTrans;
    Matrix4f matTrans;

    // update transformation
    m_pCoregPanel->transformation(vecRot, vecTrans, vecScale);
    getTransFromParam(matTrans, vecRot, vecTrans, vecScale);

    // send event
    m_transHeadMri.trans = matTrans;
    QVariant data = QVariant::fromValue(m_transHeadMri);
    m_pCommu->publishEvent(EVENT_TYPE::NEW_TRANS_AVAILABE, data);

    return;
}

//=============================================================================================================

void CoRegistration::getParamFromTrans(const Matrix4f& matTrans,
                                       Vector3f& vecRot,
                                       Vector3f& vecTrans,
                                       Vector3f& vecScale)
{
    Matrix3f matRot = matTrans.block(0, 0, 3, 3);

    // get scaling factor and normalize rotation
    for (int i = 0; i < 3; i++) {
        vecScale(i) = matRot.col(i).norm();
        matRot.col(i) = matRot.col(i) / vecScale(i);
    }
    // get rotation in rad - z,y,x
    vecRot = matRot.canonicalEulerAngles(2, 1, 0);

    // get translation vector
    vecTrans = m_transHeadMri.trans.block(0, 3, 3, 1);
}

//=============================================================================================================

void CoRegistration::getTransFromParam(Matrix4f& matTrans,
                                       const Vector3f& vecRot,
                                       const Vector3f& vecTrans,
                                       const Vector3f& vecScale)
{
    // init trans
    matTrans.fill(0);

    // get rotation matrix
    // ZYX euler angle rotation is equivalent to XYZ fixed axis rotation
    Eigen::AngleAxisf zAngle(vecRot(0), Eigen::Vector3f::UnitZ());
    Eigen::AngleAxisf yAngle(vecRot(1), Eigen::Vector3f::UnitY());
    Eigen::AngleAxisf xAngle(vecRot(2), Eigen::Vector3f::UnitX());

    Eigen::Quaternion<float> quat = zAngle * yAngle * xAngle;
    quat.normalize();
    matTrans.block(0, 0, 3, 3) = quat.matrix();

    // apply translation part
    matTrans.block(0, 3, 3, 1) = vecTrans;

    // apply scaling
    Matrix4f matScale = Matrix4f::Identity();
    matScale(0, 0) = vecScale(0);
    matScale(1, 1) = vecScale(1);
    matScale(2, 2) = vecScale(2);
    matTrans = matTrans * matScale;

    return;
}

//=============================================================================================================

void CoRegistration::deleteModels()
{
    QVector<QSharedPointer<AbstractModel>> vecModels = m_pAnalyzeData->getModelsByType(ANSHAREDLIB_BEMDATA_MODEL);

    if (m_vecBemDataModels != vecModels) {
        m_vecBemDataModels = vecModels;
        if (m_vecBemDataModels.isEmpty()) {
            // empty bem and string
            m_pBem->clear();
            m_sCurrentSelectedBem = "";
        }
    }
    showBemList();
}

//=============================================================================================================

void CoRegistration::onModelChanged(QSharedPointer<mne::analyze::AbstractModel> pNewModel)
{
    if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_BEMDATA_MODEL) {
        updateBemList(pNewModel);
    }
}

//=============================================================================================================

void CoRegistration::onModelRemoved(QSharedPointer<mne::analyze::AbstractModel> pRemovedModel)
{
    if (pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_BEMDATA_MODEL) {
        removeFromBemList(pRemovedModel);
    }
}

//=============================================================================================================

bool CoRegistration::removeFromBemList(QSharedPointer<mne::analyze::AbstractModel> pNewModel)
{
    while (m_vecBemDataModels.contains(pNewModel)) {
        int iIndex = m_vecBemDataModels.indexOf(pNewModel);
        m_vecBemDataModels.remove(iIndex);
        if (m_sCurrentSelectedBem == QFileInfo(pNewModel->getModelPath()).fileName()) {
            m_sCurrentSelectedBem = "";
        }

        showBemList();
        return true;
    }
    return false;
}

//=============================================================================================================

QString CoRegistration::getBuildInfo()
{
    return QString(COREGISTRATIONPLUGIN::buildDateTime()) + QString(" - ") + QString(COREGISTRATIONPLUGIN::buildHash());
}
