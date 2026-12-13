//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     model_trainer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    @ref mne::ModelTrainer convenience wrapper that drives Python training scripts via @ref mne::PythonRunner.
 *
 * Inference in mne-cpp goes through ONNX Runtime, but training itself
 * stays in Python where the ecosystem lives (PyTorch, scikit-learn,
 * MNE-Python). @ref mne::ModelTrainer is the thin C++ side that
 * launches those scripts as child processes, optionally inside a
 * managed virtual environment, without embedding a Python interpreter
 * or linking against @c libpython.
 *
 * The class adds three things on top of the generic
 * @ref mne::PythonRunner "PythonRunner": prerequisite checking via
 * @c is_package_available so callers can fail fast with a useful message,
 * automatic delegation to @c run_in_venv when a @c venv_dir is configured
 * (which creates and updates the venv before the script runs), and
 * convention-friendly defaults that match the @c scripts/ml/training/
 * layout shipped with the repository. The whole class is compiled
 * out under @c WASMBUILD because WebAssembly cannot start processes
 * (mne_pybridge is not built there).
 */

#ifndef ML_MODEL_TRAINER_H
#define ML_MODEL_TRAINER_H

#ifndef WASMBUILD // PythonRunner starts processes, which WebAssembly cannot

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ml_global.h"

#include <mne/pybridge/python_runner.h>

#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Launches Python training scripts via @ref mne::PythonRunner with automatic venv handling and prerequisite checks.
 *
 * Training logic (PyTorch, scikit-learn, MNE-Python, …) lives entirely
 * in the @c .py scripts under @c scripts/ml/training/ and runs in a
 * child process; no Python embedding or @c libpython linkage is
 * required. If the configured @ref mne::PythonRunnerConfig
 * carries a @c venv_dir, the runner creates and updates the venv before
 * each script invocation so dependencies are pinned per training job.
 *
 * @snippet ex_ml/main.cpp model_trainer_usage
 */
class MLSHARED_EXPORT ModelTrainer
{
public:
    //=========================================================================================================
    /**
     * Construct an ModelTrainer with default PythonRunner configuration.
     */
    ModelTrainer();

    //=========================================================================================================
    /**
     * Construct an ModelTrainer with explicit PythonRunner configuration.
     *
     * @param[in] config     PythonRunner configuration to use.
     */
    explicit ModelTrainer(const mne::PythonRunnerConfig& config);

    //=========================================================================================================
    /**
     * Access the underlying PythonRunner for callback/config changes.
     *
     * @return Reference to the PythonRunner instance.
     */
    mne::PythonRunner& runner();

    //=========================================================================================================
    /**
     * Run a training script.
     *
     * If the PythonRunner is configured with a venv_dir and package_dir,
     * the venv is created/updated automatically before the script runs.
     *
     * @param[in] scriptPath     Path to the .py training script.
     * @param[in] args           Arguments forwarded to the script.
     *
     * @return PythonRunnerResult with exit code, output, and progress.
     */
    mne::PythonRunnerResult run(const std::filesystem::path& scriptPath, const mne::StringList& args = {});

    //=========================================================================================================
    /**
     * Check that the required Python packages are importable.
     *
     * @param[in] packages   List of package names (e.g. {"torch", "mne"}).
     *
     * @return List of packages that could NOT be imported (empty = all OK).
     */
    mne::StringList check_prerequisites(const mne::StringList& packages) const;

private:
    mne::PythonRunner m_runner; /**< Underlying Python process launcher. */
};

} // namespace mne

#endif // WASMBUILD

#endif // ML_MODEL_TRAINER_H
