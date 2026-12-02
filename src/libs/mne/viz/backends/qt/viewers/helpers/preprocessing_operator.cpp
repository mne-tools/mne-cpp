//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     preprocessing_operator.cpp
 * @author   Florian Schlembach <fschlembach@web.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Jens Haueisen <jens.haueisen@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     February 2014
 * @brief    Implementation of the PreprocessingOperator pre-processing-operator wrapper.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "preprocessing_operator.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

PreprocessingOperator::PreprocessingOperator()
: m_OperatorType(UNKNOWN)
, m_sName("unknown")
{
}

//=============================================================================================================

PreprocessingOperator::PreprocessingOperator(const PreprocessingOperator& obj)
{
    m_OperatorType = obj.m_OperatorType;
    m_sName = obj.m_sName;
}

//=============================================================================================================

PreprocessingOperator::PreprocessingOperator(OperatorType type)
: m_OperatorType(type)
, m_sName("unknown")
{
}

//=============================================================================================================

PreprocessingOperator::~PreprocessingOperator()
{
}
