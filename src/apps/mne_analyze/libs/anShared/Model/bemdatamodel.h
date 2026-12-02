//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     bemdatamodel.h
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.6
 * @date     August, 2020
 * @brief     BemDataModel class declaration.
 */

#ifndef ANSHAREDLIB_BEMDATAMODEL_H
#define ANSHAREDLIB_BEMDATAMODEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../anshared_global.h"
#include "../Utils/types.h"
#include "abstractmodel.h"
#include <mne/io/fiff/fiff_stream.h>
#include <mne/fwd/bem/bem_surface_set.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QObject>
#include <QSharedPointer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class BEMSurfaceSet;
}

//=============================================================================================================
// DEFINE NAMESPACE mne::analyze
//=============================================================================================================

namespace mne::analyze
{

//=============================================================================================================
// mne::analyze FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
/**
 *
 * @brief Model that holds and manages bem data.
 */
class ANSHAREDSHARED_EXPORT BemDataModel : public AbstractModel
{
    Q_OBJECT

public:
    typedef QSharedPointer<BemDataModel> SPtr;            /**< Shared pointer type for BemDataModel. */
    typedef QSharedPointer<const BemDataModel> ConstSPtr; /**< Const shared pointer type for BemDataModel. */

    //=========================================================================================================
    /**
    * Constructs a BemDataModel object.
    */
    explicit BemDataModel(QObject* parent = nullptr);

    //=========================================================================================================
    /**
     * Constructs a BemDataModel object.
     *
     * @param[in] sFilePath             The file path of the model. This is usually also the file path.
     * @param[in] pParent               The parent model. Default is set to NULL.
     */
    BemDataModel(const QString& sFilePath,
                 const QByteArray& byteLoadedData = QByteArray(),
                 QObject* pParent = nullptr);

    //=========================================================================================================
    /**
     * Destructs a BemDataModel.
     */
    ~BemDataModel() override;

    //=========================================================================================================
    /**
     * The type of this model (BemDataModel)
     *
     * @return The type of this model (BemDataModel).
     */
    inline MODEL_TYPE getType() const override;

    //=========================================================================================================
    /**
     * Get the Bem model (BemDataModel)
     *
     * @return The BEMSurfaceSet object.
     */
    inline std::shared_ptr<mne::BEMSurfaceSet> getBem();

    //=========================================================================================================
    /**
     * Returns whether there is currently data stored in the model
     *
     * @return Returns false if model is empty.
     */
    inline bool isEmpty() const;

    //=========================================================================================================
    // Inherited by QAbstractItemModel:
    virtual QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    virtual Qt::ItemFlags flags(const QModelIndex& index) const override;
    virtual QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
    virtual QModelIndex parent(const QModelIndex& index) const override;
    virtual int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    virtual int columnCount(const QModelIndex& parent = QModelIndex()) const override;

protected:
private:
    //=========================================================================================================
    /**
     * Helper function for initialization
     */
    void initBemData(std::unique_ptr<mne::FIFFStream> stream);

    std::shared_ptr<mne::BEMSurfaceSet> m_pBem; /**< Data. */

signals:
    //=========================================================================================================
    /**
     * Emits new Bem Model
     *
     * @param[in] pBem    The new Bem model.
     */
    void newBemAvailable(const std::shared_ptr<mne::BEMSurfaceSet> pBem);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline MODEL_TYPE BemDataModel::getType() const
{
    return MODEL_TYPE::ANSHAREDLIB_BEMDATA_MODEL;
}

inline bool BemDataModel::isEmpty() const
{
    return !m_pBem;
}

inline std::shared_ptr<mne::BEMSurfaceSet> BemDataModel::getBem()
{
    return m_pBem;
}

} // namespace mne::analyze

#endif // ANSHAREDLIB_BEMDATAMODEL_H
