//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     view3d.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.6
 * @date     August, 2020
 * @brief    View3D class defintion.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "view3d.h"

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>
#include <anShared/Management/communicator.h>
#include <anShared/Management/analyzedata.h>
#include <anShared/Model/bemdatamodel.h>
#include <anShared/Model/dipolefitmodel.h>
#include <anShared/Model/abstractmodel.h>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace VIEW3DPLUGIN;
using namespace mne::analyze;
using namespace mne::viz;
using namespace mne::viz::qt;
using namespace mne;

namespace
{

/** The widget of the 3-D view, which owns the brain scene it shows, so the scene lives as long as the widget. */
class BrainSurfaceView : public RenderSurfaceView
{
public:
    explicit BrainSurfaceView(BrainSceneTree* tree)
    : m_scene(queued_dispatcher(this))
    {
        m_scene.setTree(tree);
        setClient(&m_scene);
    }

    ~BrainSurfaceView() override
    {
        setClient(nullptr);
    }

    BrainSurfaceView(const BrainSurfaceView&) = delete;
    BrainSurfaceView& operator=(const BrainSurfaceView&) = delete;

    BrainSceneView& scene()
    {
        return m_scene;
    }

private:
    BrainSceneView m_scene; /**< The scene. */
};

} // namespace
//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

View3D::View3D()
: m_pCommu(nullptr)
, m_pView3D()
, m_bPickingActivated(false)
{
    m_iFiducial = 1;
}

//=============================================================================================================

View3D::~View3D()
{
    // The view may outlive the plugin in the main window; it must not keep the plugin's tree
    if (BrainSceneView* scene = brainView()) {
        scene->setTree(nullptr);
    }
}

//=============================================================================================================

BrainSceneView* View3D::brainView() const
{
    return m_pView3D ? &static_cast<BrainSurfaceView*>(m_pView3D.data())->scene() : nullptr;
}

//=============================================================================================================

QSharedPointer<AbstractPlugin> View3D::clone() const
{
    auto pView3DClone = QSharedPointer<View3D>::create();
    return pView3DClone;
}

//=============================================================================================================

void View3D::init()
{
    m_pCommu = new Communicator(this);
    m_p3DModel = QSharedPointer<BrainSceneTree>::create();
}

//=============================================================================================================

void View3D::unload()
{
}

//=============================================================================================================

QString View3D::getName() const
{
    return "3D View";
}

//=============================================================================================================

QMenu* View3D::getMenu()
{
    return nullptr;
}

//=============================================================================================================

QWidget* View3D::getView()
{
    // The main window adopts the view
    std::unique_ptr<RenderSurfaceView> view;
    if (!m_pView3D) {
        // The toolkit-free brain scene in a QRhi surface
        view = std::make_unique<BrainSurfaceView>(m_p3DModel.data());
        view->setMinimumSize(800, 600);
        m_pView3D = view.get();

        // The view has no scene colour, coordinate axes or light colour; it takes screenshots and turns
        connect(this, &View3D::takeScreenshotChanged, m_pView3D.data(), [this]() {
            if (BrainSceneView* scene = brainView()) {
                scene->saveSnapshot();
            }
        });
        connect(this, &View3D::rotationChanged, m_pView3D.data(), [this](bool enabled) {
            if (BrainSceneView* scene = brainView()) {
                scene->setAutomatedRotation(enabled);
            }
        });
    }
    new3DModel(m_p3DModel);

    return view ? view.release() : m_pView3D.data();
}

//=============================================================================================================

QDockWidget* View3D::getControl()
{
    return nullptr;
}

//=============================================================================================================

void View3D::handleEvent(QSharedPointer<Event> e)
{
    switch (e->getType()) {
        case EVENT_TYPE::SELECTED_BEM_CHANGED:
            updateCoregBem(e->getData().value<QSharedPointer<mne::analyze::BemDataModel>>());
            break;
        case EVENT_TYPE::NEW_DIGITIZER_ADDED:
            updateCoregDigitizer(e->getData().value<DigPointSet>());
            break;
        case EVENT_TYPE::NEW_FIDUCIALS_ADDED:
            updateCoregMriFid(e->getData().value<DigPointSet>());
            break;
        case EVENT_TYPE::NEW_TRANS_AVAILABE:
            updateCoregTrans(e->getData().value<mne::Transform>());
            break;
        case EVENT_TYPE::FID_PICKING_STATUS:
            fiducialPicking(e->getData().value<bool>());
            break;
        case EVENT_TYPE::FIDUCIAL_CHANGED:
            onFiducialChanged(e->getData().value<int>());
            break;
        case EVENT_TYPE::VIEW3D_SETTINGS_CHANGED:
            settingsChanged(e->getData().value<mne::analyze::View3DParameters>());
            break;
        case EVENT_TYPE::SELECTED_MODEL_CHANGED:
            onModelChanged(e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>());
            break;
        case EVENT_TYPE::MODEL_REMOVED:
            onModelRemoved(e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>());
            break;
        default:
            Log::warning("[View3D::handleEvent] Received an Event that is not handled by switch cases.");
    }
}

//=============================================================================================================

QVector<EVENT_TYPE> View3D::getEventSubscriptions(void) const
{
    QVector<EVENT_TYPE> temp;
    temp.push_back(SELECTED_BEM_CHANGED);
    temp.push_back(NEW_DIGITIZER_ADDED);
    temp.push_back(NEW_FIDUCIALS_ADDED);
    temp.push_back(NEW_TRANS_AVAILABE);
    temp.push_back(FID_PICKING_STATUS);
    temp.push_back(FIDUCIAL_CHANGED);
    temp.push_back(VIEW3D_SETTINGS_CHANGED);
    temp.push_back(SELECTED_MODEL_CHANGED);
    temp.push_back(MODEL_REMOVED);
    return temp;
}

//=============================================================================================================

void View3D::updateCoregBem(QSharedPointer<mne::analyze::BemDataModel> pNewModel)
{
    if (!pNewModel) {
        Log::warning("[View3D::updateCoregBem] Null Bem Model pointer.");
        return;
    } else if (!m_p3DModel) {
        Log::warning("[View3D::updateCoregBem] Null scene tree");
        return;
    } else if (pNewModel->getType() == ANSHAREDLIB_BEMDATA_MODEL) {
        if (!pNewModel->getBem().get()->empty()) {
            m_bemTreeCoreg = m_p3DModel->addBemSurface("Co-Registration", QFileInfo(pNewModel->getModelPath()).fileName().toStdString(),
                                                       (*pNewModel->getBem().get())[0]);
        }
    }
    return;
}

//=============================================================================================================

void View3D::updateCoregDigitizer(const DigPointSet& digSet)
{
    m_p3DModel->addDigitizerData(digSet.points());
    return;
}

//=============================================================================================================
void View3D::updateCoregMriFid(const DigPointSet& digSetFid)
{
    m_p3DModel->addDigitizerData(digSetFid.points());
    return;
}

//=============================================================================================================

void View3D::updateCoregTrans([[maybe_unused]] const mne::Transform& headMriTrans)
{
    // Note: Per-item transforms for digitizers are not yet applied here.
    // The coregistration transform will need to be applied via the scene tree's node transforms
    // or by rebuilding the digitizer data in the transformed space.
    return;
}

//=============================================================================================================

void View3D::fiducialPicking(const bool bActivatePicking)
{
    m_bPickingActivated = bActivatePicking;

    if (bActivatePicking) {
        onFiducialChanged(m_iFiducial);
    }
}

//=============================================================================================================

void View3D::newPickingEvent(const QVector3D& worldIntersection)
{
    QVariant data = QVariant::fromValue(worldIntersection);
    m_pCommu->publishEvent(EVENT_TYPE::NEW_FIDUCIAL_PICKED, data);
}

//=============================================================================================================

void View3D::onFiducialChanged(const int iFiducial)
{
    // Note: the 3-D view has no setCameraRotation(int degrees).
    // Camera rotation for fiducial picking is not yet supported.
    m_iFiducial = iFiducial;
}

//=============================================================================================================

void View3D::new3DModel(QSharedPointer<BrainSceneTree> pModel)
{
    m_pCommu->publishEvent(EVENT_TYPE::SET_DATA3D_TREE_MODEL, QVariant::fromValue(pModel));
}

//=============================================================================================================

void View3D::settingsChanged(mne::analyze::View3DParameters viewParameters)
{
    switch (viewParameters.m_settingsToApply) {
        case mne::analyze::View3DParameters::View3DSetting::sceneColor:
            emit sceneColorChanged(viewParameters.m_sceneColor);
            break;
        case mne::analyze::View3DParameters::View3DSetting::rotation:
            emit rotationChanged(viewParameters.m_bToggleRotation);
            break;
        case mne::analyze::View3DParameters::View3DSetting::coordAxis:
            emit showCoordAxis(viewParameters.m_bToogleCoordAxis);
            break;
        case mne::analyze::View3DParameters::View3DSetting::fullscreen:
            emit showFullScreen(viewParameters.m_bToggleFullscreen);
            break;
        case mne::analyze::View3DParameters::View3DSetting::lightColor:
            emit lightColorChanged(viewParameters.m_lightColor);
            break;
        case mne::analyze::View3DParameters::View3DSetting::lightIntensity:
            emit lightIntensityChanged(viewParameters.m_dLightIntensity);
            break;
        case mne::analyze::View3DParameters::View3DSetting::screenshot:
            emit takeScreenshotChanged();
            break;
        default:
            Log::info("[View3D::settingsChanged] Unknown setting");
    }
}

//=============================================================================================================

void View3D::newDipoleFit(const mne::Dipole& ecdSet)
{
    m_p3DModel->addDipoles(ecdSet);
}

//=============================================================================================================

void View3D::onModelChanged(QSharedPointer<mne::analyze::AbstractModel> pNewModel)
{
    if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_DIPOLEFIT_MODEL && !m_dipoleItems.contains(pNewModel.data())) {
        m_dipoleItems.insert(pNewModel.data(), m_p3DModel->addDipoles(qSharedPointerCast<DipoleFitModel>(pNewModel)->data({}).value<mne::Dipole>()));
    }
}

//=============================================================================================================

void View3D::onModelRemoved(QSharedPointer<mne::analyze::AbstractModel> pRemovedModel)
{
    if (pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_DIPOLEFIT_MODEL) {
        if (m_dipoleItems.contains(pRemovedModel.data())) {
            m_p3DModel->remove(m_dipoleItems.take(pRemovedModel.data()));
        }
        if (m_pView3D) {
            m_pView3D->update();
        }

    } else if (pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_BEMDATA_MODEL) {
        if (!m_p3DModel->contains(m_bemTreeCoreg)) {
            return;
        }
        // The BEM goes with its "Co-Registration" subject
        const int subject = m_p3DModel->parent(m_bemTreeCoreg);
        m_p3DModel->remove(subject >= 0 ? subject : m_bemTreeCoreg);
        m_bemTreeCoreg = -1;
        if (m_pView3D) {
            m_pView3D->update();
        }
    }
}

//=============================================================================================================

QString View3D::getBuildInfo()
{
    return QString(mne::build_date_time());
}
