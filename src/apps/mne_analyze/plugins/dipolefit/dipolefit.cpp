//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     dipolefit.cpp
 * @author   Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.7
 * @date     October, 2020
 * @brief    Definition of the DipoleFit class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dipolefit.h"

#include <mne/base/log.h>
#include <anShared/Management/analyzedata.h>
#include <anShared/Management/communicator.h>
#include <anShared/Model/abstractmodel.h>
#include <anShared/Model/fiffrawviewmodel.h>
#include <anShared/Model/bemdatamodel.h>
#include <anShared/Model/mricoordmodel.h>
#include <anShared/Model/covariancemodel.h>
#include <anShared/Model/averagingdatamodel.h>
#include <anShared/Model/dipolefitmodel.h>
#include <mne/viz/backends/qt/kit/panelwidget.h>
#include <mne/viz/panels/dipole_fit_panel.h>
#include <mne/inv/dipole_fit/dipole_fit_data.h>
#include <mne/inv/dipole_fit/dipole_fit.h>
#include <mne/inv/dipole_fit/dipole.h>
#include <mne/base/thread_pool.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QDebug>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace DIPOLEFITPLUGIN;
using namespace mne::analyze;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DipoleFit::DipoleFit()
{
}

//=============================================================================================================

DipoleFit::~DipoleFit()
{
    if (m_Future.valid()) {
        m_Future.wait();
    }
}

//=============================================================================================================

QSharedPointer<AbstractPlugin> DipoleFit::clone() const
{
    QSharedPointer<DipoleFit> pDipoleFitClone = QSharedPointer<DipoleFit>::create();
    return pDipoleFitClone;
}

//=============================================================================================================

void DipoleFit::init()
{
    m_pCommu = new Communicator(this);
}

//=============================================================================================================

void DipoleFit::unload()
{
}

//=============================================================================================================

QString DipoleFit::getName() const
{
    return "Dipole Fit";
}

//=============================================================================================================

QMenu* DipoleFit::getMenu()
{
    return nullptr;
}

//=============================================================================================================

QDockWidget* DipoleFit::getControl()
{
    using mne::viz::DipoleFitPanel;
    auto pDockWidgt = std::make_unique<QDockWidget>(getName());
    auto panel = std::make_shared<DipoleFitPanel>();

    //Receive Gui updates
    DipoleFitPanel::Callbacks callbacks;
    callbacks.fit = [this](const std::string& name) {
        onPerformDipoleFit(QString::fromStdString(name));
    };
    callbacks.set_changed = [this](int set) {
        onSetChanged(set);
    };
    callbacks.modality_changed = [this](bool eeg, bool meg) {
        onModalityChanged(eeg, meg);
    };
    callbacks.time_changed = [this](int tmin, int tmax, int tstep, int tint) {
        onTimeChanged(tmin, tmax, tstep, tint);
    };
    callbacks.baseline_changed = [this](int bmin, int bmax) {
        onBaselineChanged(bmin, bmax);
    };
    callbacks.fitting_changed = [this](double minDistance, double radius) {
        onFittingChanged(static_cast<float>(minDistance), static_cast<float>(radius));
    };
    callbacks.noise_changed = [this](double grad, double mag, double eeg) {
        onNoiseChanged(grad, mag, eeg);
    };
    callbacks.regularization_changed = [this](double grad, double mag, double eeg) {
        onRegChanged(grad, mag, eeg);
    };
    callbacks.sphere_changed = [this](double x, double y, double z, double radius) {
        onSphereChanged(x, y, z, radius);
    };
    callbacks.model_changed = [this](DipoleFitPanel::Model kind, const std::string& name) {
        onModelSelected(static_cast<int>(kind), QString::fromStdString(name));
    };
    panel->set_callbacks(std::move(callbacks));
    auto* pDipoleView = new mne::viz::qt::PanelWidget(panel, QString(), pDockWidgt.get());

    //Send Gui updates
    const auto add = [panel](DipoleFitPanel::Model kind) {
        return [panel, kind](const QString& sModelName) {
            panel->add_model(kind, sModelName.toStdString());
        };
    };
    connect(this, &DipoleFit::newBemModel, pDipoleView, add(DipoleFitPanel::Model::Bem));
    connect(this, &DipoleFit::newCovarianceModel, pDipoleView, add(DipoleFitPanel::Model::Noise));
    connect(this, &DipoleFit::newMriModel, pDipoleView, add(DipoleFitPanel::Model::Mri));
    connect(this, &DipoleFit::newMeasurment, pDipoleView, add(DipoleFitPanel::Model::Measurement));
    connect(this, &DipoleFit::getUpdate, pDipoleView, [panel]() {
        panel->report_parameters();
    });
    connect(this, &DipoleFit::removeModel, pDipoleView, [this, panel](const QString& sModelName, int iType) {
        if (iType < 1 || iType > 4) {
            mne::Log::warning("[DipoleFit::removeModel] Model type not recognized");
            return;
        }
        const auto kind = static_cast<DipoleFitPanel::Model>(iType);
        const std::string selected = panel->model(kind);
        panel->remove_model(kind, sModelName.toStdString());
        // A removed choice gives way to "None"
        if (panel->model(kind) != selected) {
            onModelSelected(iType, QString::fromStdString(panel->model(kind)));
        }
    });

    pDockWidgt->setWidget(pDipoleView);
    pDockWidgt->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    pDockWidgt->setObjectName(getName());

    emit getUpdate();

    return pDockWidgt.release();
}

//=============================================================================================================

QWidget* DipoleFit::getView()
{
    return nullptr;
}

//=============================================================================================================

void DipoleFit::handleEvent(QSharedPointer<Event> e)
{
    switch (e->getType()) {
        case EVENT_TYPE::SELECTED_MODEL_CHANGED:
            onModelChanged(e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>());
            break;
        case EVENT_TYPE::MODEL_REMOVED:
            onModelRemoved(e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>());
            break;
        default:
            mne::Log::warning("[DipoleFit::handleEvent] received an Event that is not handled by switch-cases");
            break;
    }
}

//=============================================================================================================

QVector<EVENT_TYPE> DipoleFit::getEventSubscriptions(void) const
{
    QVector<EVENT_TYPE> temp;
    temp.push_back(SELECTED_MODEL_CHANGED);
    temp.push_back(MODEL_REMOVED);
    return temp;
}

//=============================================================================================================

void DipoleFit::onPerformDipoleFit(const QString& sFitName)
{
    m_sFitName = sFitName;

    triggerLoadingStart("Performing Dipole Fit...");

    // Only the most recently started fit reports its result
    const quint64 iGeneration = ++m_iFitGeneration;
    m_Future = mne::ThreadPool::global().submit([this, pThis = QPointer<DipoleFit>(this), iGeneration] {
        mne::Dipole ecdSet = this->dipoleFitCalculation();
        if (pThis) {
            QMetaObject::invokeMethod(pThis, [this, iGeneration] {
                if (iGeneration == m_iFitGeneration) {
                    dipoleFitResults();
                } }, Qt::QueuedConnection);
        }
        return ecdSet;
    });
}

//=============================================================================================================

void DipoleFit::onModalityChanged(bool bEEG, bool bMEG)
{
    QMutexLocker lock(&m_FitMutex);

    m_DipoleSettings.include_meg = bMEG;
    m_DipoleSettings.include_eeg = bEEG;
}

//=============================================================================================================

void DipoleFit::onTimeChanged(int iMin,
                              int iMax,
                              int iStep,
                              int iInt)
{
    QMutexLocker lock(&m_FitMutex);

    m_DipoleSettings.tmin = static_cast<float>(iMin) / 1000.f;
    m_DipoleSettings.tmax = static_cast<float>(iMax) / 1000.f;
    m_DipoleSettings.tstep = static_cast<float>(iStep) / 1000.f;
    m_DipoleSettings.integ = static_cast<float>(iInt) / 1000.f;
}

//=============================================================================================================

void DipoleFit::onFittingChanged(float fMinDistance,
                                 float fSize)
{
    QMutexLocker lock(&m_FitMutex);

    m_DipoleSettings.guess_mindist = static_cast<float>(fMinDistance) / 1000.f;
    m_DipoleSettings.guess_rad = static_cast<float>(fSize) / 1000.f;
}

//=============================================================================================================

void DipoleFit::onModelChanged(QSharedPointer<mne::analyze::AbstractModel> pNewModel)
{
    QMutexLocker lock(&m_FitMutex);

    for (QSharedPointer<mne::analyze::AbstractModel> pModel : m_ModelList) {
        if (pModel == pNewModel) {
            return;
        }
    }

    if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_FIFFRAW_MODEL) {
        emit newMeasurment(QFileInfo(pNewModel->getModelPath()).fileName());
        m_ModelList.append(pNewModel);
    } else if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_BEMDATA_MODEL) {
        emit newBemModel(QFileInfo(pNewModel->getModelPath()).fileName());
        m_ModelList.append(pNewModel);
    } else if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_NOISE_MODEL) {
        emit newCovarianceModel(QFileInfo(pNewModel->getModelPath()).fileName());
        m_ModelList.append(pNewModel);
    } else if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_MRICOORD_MODEL) {
        emit newMriModel(QFileInfo(pNewModel->getModelPath()).fileName());
        m_ModelList.append(pNewModel);
    } else if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_AVERAGING_MODEL) {
        QSharedPointer<mne::analyze::AveragingDataModel> pAverageModel = qSharedPointerCast<AveragingDataModel>(pNewModel);
        if (pAverageModel->isFromFile()) {
            emit newMeasurment(QFileInfo(pNewModel->getModelPath()).fileName());
            m_ModelList.append(pNewModel);
        }
    }
}

//=============================================================================================================

void DipoleFit::newDipoleFit(mne::Dipole set, const QString& sFitName)
{
    QSharedPointer<mne::analyze::DipoleFitModel> pModel = QSharedPointer<mne::analyze::DipoleFitModel>(new mne::analyze::DipoleFitModel(set));
    m_pAnalyzeData->addModel<mne::analyze::DipoleFitModel>(pModel,
                                                           sFitName);
}

//=============================================================================================================

void DipoleFit::onBaselineChanged(int iBMin,
                                  int iBMax)
{
    QMutexLocker lock(&m_FitMutex);

    m_DipoleSettings.bmin = static_cast<float>(iBMin) / 1000.f;
    m_DipoleSettings.bmax = static_cast<float>(iBMax) / 1000.f;
}

//=============================================================================================================

void DipoleFit::onNoiseChanged(double dGrad,
                               double dMag,
                               double dEeg)
{
    QMutexLocker lock(&m_FitMutex);

    m_DipoleSettings.grad_std = 1e-13 * dGrad;
    m_DipoleSettings.mag_std = 1e-15 * dMag;
    m_DipoleSettings.eeg_std = 1e-6 * dEeg;
}

//=============================================================================================================

void DipoleFit::onRegChanged(double dRegGrad,
                             double dRegMag,
                             double dRegEeg)
{
    QMutexLocker lock(&m_FitMutex);

    m_DipoleSettings.grad_reg = dRegGrad;
    m_DipoleSettings.mag_reg = dRegMag;
    m_DipoleSettings.eeg_reg = dRegEeg;
}

//=============================================================================================================

void DipoleFit::onSetChanged(int iSet)
{
    QMutexLocker lock(&m_FitMutex);

    m_DipoleSettings.setno = iSet;
}

//=============================================================================================================

void DipoleFit::onSphereChanged(double dX,
                                double dY,
                                double dZ,
                                double dRadius)
{
    QMutexLocker lock(&m_FitMutex);

    m_DipoleSettings.r0[0] = dX / 1000.0;
    m_DipoleSettings.r0[1] = dY / 1000.0;
    m_DipoleSettings.r0[2] = dZ / 1000.0;

    m_DipoleSettings.eeg_sphere_rad = dRadius / 1000.0;
}

//=============================================================================================================

void DipoleFit::onNewBemSelected(const QString& sName)
{
    if (sName == "None") {
        m_DipoleSettings.bemname = "";
        return;
    }
    for (QSharedPointer<mne::analyze::AbstractModel> pModel : m_ModelList) {
        if (QFileInfo(pModel->getModelPath()).fileName() == sName) {
            m_DipoleSettings.bemname = pModel->getModelPath().toStdString();
            return;
        }
    }
}

//=============================================================================================================

void DipoleFit::onModelSelected(int iType, const QString& sName)
{
    switch (iType) {
        case 1:
            onNewMeasSelected(sName);
            break;
        case 2:
            onNewBemSelected(sName);
            break;
        case 3:
            onNewMriSelected(sName);
            break;
        default:
            onNewNoiseSelected(sName);
            break;
    }
}

//=============================================================================================================

void DipoleFit::onNewMriSelected(const QString& sName)
{
    if (sName == "None") {
        m_DipoleSettings.mriname = "";
        return;
    }
    for (QSharedPointer<mne::analyze::AbstractModel> pModel : m_ModelList) {
        if (QFileInfo(pModel->getModelPath()).fileName() == sName) {
            m_DipoleSettings.mriname = pModel->getModelPath().toStdString();
            return;
        }
    }
}

//=============================================================================================================

void DipoleFit::onNewNoiseSelected(const QString& sName)
{
    if (sName == "None") {
        m_DipoleSettings.noisename = "";
        return;
    }
    for (QSharedPointer<mne::analyze::AbstractModel> pModel : m_ModelList) {
        if (QFileInfo(pModel->getModelPath()).fileName() == sName) {
            m_DipoleSettings.noisename = pModel->getModelPath().toStdString();
            return;
        }
    }
}

//=============================================================================================================

void DipoleFit::onNewMeasSelected(const QString& sName)
{
    if (sName == "None") {
        m_DipoleSettings.measname = "";
        return;
    }

    //qDebug() << "DipoleFit::onNewMeasSelected";
    for (QSharedPointer<mne::analyze::AbstractModel> pModel : m_ModelList) {
        if (QFileInfo(pModel->getModelPath()).fileName() == sName) {
            if (pModel->getType() == MODEL_TYPE::ANSHAREDLIB_AVERAGING_MODEL) {
                m_DipoleSettings.measname = pModel->getModelPath().toStdString();
                m_DipoleSettings.is_raw = false;
            } else if (pModel->getType() == MODEL_TYPE::ANSHAREDLIB_FIFFRAW_MODEL) {
                m_DipoleSettings.measname = pModel->getModelPath().toStdString();
                m_DipoleSettings.is_raw = true;
            }
        }
    }
}

//=============================================================================================================

mne::Dipole DipoleFit::dipoleFitCalculation()
{
    QMutexLocker lock(&m_FitMutex);

    mne::Log::info("Checking integrity...");
    if (!m_DipoleSettings.checkIntegrity()) {
        return mne::Dipole();
    }

    mne::Log::info("Initializing settings...");
    mne::DipoleFit dipFit(&m_DipoleSettings);

    mne::Log::info("Calculating fit...");
    mne::Dipole ecdSet = dipFit.calculateFit();

    mne::Log::info("Done!");
    return ecdSet;
}

//=============================================================================================================

void DipoleFit::dipoleFitResults()
{
    newDipoleFit(m_Future.get(), m_sFitName);

    triggerLoadingEnd("Performing Dipole Fit...");
}

//=============================================================================================================

void DipoleFit::onModelRemoved(QSharedPointer<mne::analyze::AbstractModel> pRemovedModel)
{
    for (QSharedPointer<mne::analyze::AbstractModel> pModel : m_ModelList) {
        if (pModel == pRemovedModel) {
            m_ModelList.removeAt(m_ModelList.indexOf(pModel));

            if (pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_FIFFRAW_MODEL) {
                emit removeModel(QFileInfo(pRemovedModel->getModelPath()).fileName(), 1);
            } else if (pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_AVERAGING_MODEL) {
                emit removeModel(QFileInfo(pRemovedModel->getModelPath()).fileName(), 1);
            } else if (pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_BEMDATA_MODEL) {
                emit removeModel(QFileInfo(pRemovedModel->getModelPath()).fileName(), 2);
            } else if (pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_NOISE_MODEL) {
                emit removeModel(QFileInfo(pRemovedModel->getModelPath()).fileName(), 4);
            } else if (pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_MRICOORD_MODEL) {
                emit removeModel(QFileInfo(pRemovedModel->getModelPath()).fileName(), 3);
            }
            return;
        }
    }
}

//=============================================================================================================

void DipoleFit::triggerLoadingStart(QString sMessage)
{
    m_pCommu->publishEvent(LOADING_START, QVariant::fromValue(sMessage));
}

//=============================================================================================================

void DipoleFit::triggerLoadingEnd(QString sMessage)
{
    m_pCommu->publishEvent(LOADING_END, QVariant::fromValue(sMessage));
}

//=============================================================================================================

QString DipoleFit::getBuildInfo()
{
    return QString(DIPOLEFITPLUGIN::buildDateTime()) + QString(" - ") + QString(DIPOLEFITPLUGIN::buildHash());
}
