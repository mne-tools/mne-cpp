//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiffblockreader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @version  2.1.0
 * @brief    Declaration of the FiffBlockReader class.
 */

#ifndef FIFFBLOCKREADER_H
#define FIFFBLOCKREADER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/raw.h>
#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE MNEBROWSE
//=============================================================================================================

namespace MNEBROWSE
{

//=============================================================================================================
/**
 * @brief Lightweight, demand-paging FIFF raw data reader.
 *
 * Opens a FIFF file and reads only the measurement info on construction (fast).
 * Individual sample blocks are read on demand via loadBlockAsync() on the thread pool and delivered to the
 * BlockLoaded callback on the owner's thread (through OwnerPost), so the GUI stays responsive. Standard C++.
 *
 * Usage:
 * @code
 *   FiffBlockReader reader(postToGuiThread, [](const Eigen::MatrixXd& data, int first) { show(data, first); });
 *   if (reader.open("/path/to/data.fif")) {
 *       reader.loadBlockAsync(reader.firstSample(), reader.firstSample() + 30000);
 *   }
 * @endcode
 */
class FiffBlockReader
{
public:
    /** Runs a task on the thread that owns the reader, e.g. through the event loop of a window. */
    using OwnerPost = std::function<void(std::function<void()>)>;

    /** Receives a block read by loadBlockAsync(): channels x samples and the first sample. */
    using BlockLoaded = std::function<void(const Eigen::MatrixXd& data, int firstSample)>;

    //=========================================================================================================
    /**
     * Constructs a reader without an open file.
     *
     * @param[in] post            Runs the delivery of an asynchronously read block on the owner's thread;
     *                            without it loadBlockAsync() delivers nothing (readBlockSync() still reads).
     * @param[in] blockLoaded     Receives the blocks of loadBlockAsync().
     */
    explicit FiffBlockReader(OwnerPost post = {}, BlockLoaded blockLoaded = {});

    FiffBlockReader(const FiffBlockReader&) = delete;
    FiffBlockReader& operator=(const FiffBlockReader&) = delete;

    //=========================================================================================================
    /**
     * Destroys the FIFF block reader and releases any open resources.
     */
    ~FiffBlockReader();

    //=========================================================================================================
    /**
     * Open a FIFF raw file and read only the measurement info.
     * This is fast (header only) and must be called before any other method.
     *
     * @param[in] path  Absolute path to the .fif file.
     * @return true on success.
     */
    bool open(const std::filesystem::path& path);

    //=========================================================================================================
    /**
     * Open raw FIFF content that is already resident in memory.
     * Primarily used by the WASM/browser file picker path where there is no stable filesystem path.
     *
     * @param[in] data         Raw FIFF file contents.
     * @return true on success.
     */
    bool openBuffer(std::vector<std::byte> data);

    //=========================================================================================================
    /**
     * Close the file and release all resources.
     */
    void close();

    //=========================================================================================================
    /**
     * Returns whether a raw file is currently open.
     *
     * @return True if the reader holds a valid raw FIFF handle.
     */
    bool isOpen() const
    {
        return !!m_raw && !m_raw->empty();
    }

    // ── File metadata ─────────────────────────────────────────────────

    //=========================================================================================================
    /**
     * Returns the measurement information of the currently opened raw file.
     *
     * @return Shared measurement info pointer.
     */
    std::shared_ptr<mne::Info> fiffInfo() const
    {
        return m_fiffInfo;
    }

    //=========================================================================================================
    /**
     * Returns the first sample index of the opened raw file.
     *
     * @return First raw-file sample index.
     */
    int firstSample() const
    {
        return m_firstSample;
    }

    //=========================================================================================================
    /**
     * Returns the last sample index of the opened raw file.
     *
     * @return Last raw-file sample index.
     */
    int lastSample() const
    {
        return m_lastSample;
    }

    //=========================================================================================================
    /**
     * Returns the total number of available samples.
     *
     * @return Total raw-file sample count.
     */
    int totalSamples() const
    {
        return m_lastSample - m_firstSample + 1;
    }

    // ── Asynchronous block loading ────────────────────────────────────

    //=========================================================================================================
    /**
     * Request an asynchronous load of samples [from, to].
     * The result is delivered to the BlockLoaded callback.
     * Calling again while a load is in progress cancels the previous request
     * (the in-flight read completes, but its result is discarded).
     *
     * @param[in] from  First sample to load (absolute index).
     * @param[in] to    Last sample to load (inclusive, absolute index).
     */
    void loadBlockAsync(int from, int to);

    //=========================================================================================================
    /**
     * Synchronous block read.  Blocks the calling thread.
     * Returns an empty matrix on error.
     *
     * @param[in] from  First sample (absolute index).
     * @param[in] to    Last sample (inclusive, absolute index).
     */
    Eigen::MatrixXd readBlockSync(int from, int to);

    //=========================================================================================================
    /**
     * Recompute the SSP projector matrix from the active flags in Info::projs.
     * After calling this, subsequent reads will apply the updated projections.
     */
    void updateProjections();

private:
    //=========================================================================================================
    /**
     * Performs the actual block read for a sample range.
     *
     * @param[in] from  First sample to load.
     * @param[in] to    Last sample to load.
     * @return Loaded channel-by-sample matrix, or an empty matrix on error.
     */
    Eigen::MatrixXd doRead(int from, int to);

    //=========================================================================================================
    /**
     * Starts an async block read; onReadFinished() runs on this object's thread when it is done.
     *
     * @param[in] from  First sample to load.
     * @param[in] to    Last sample to load.
     */
    void startRead(int from, int to);

    //=========================================================================================================
    /**
     * Takes the result of the finished async read and either starts the pending request or delivers it.
     */
    void onReadFinished();

    std::filesystem::path m_path;                                 /**< Path of the open file; empty for a buffer. */
    OwnerPost m_post;                                             /**< Runs the delivery of an async read on the owner's thread. */
    BlockLoaded m_blockLoaded;                                    /**< Receives the async reads. */
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true); /**< Expires with the reader, so a delivery posted before its destruction is dropped. */
    std::shared_ptr<mne::Raw> m_raw;                              /**< Raw FIFF reader used for header and block access. */
    std::shared_ptr<mne::Info> m_fiffInfo;                        /**< Cached measurement information of the open file. */
    int m_firstSample = 0;                                        /**< First sample index of the open raw file. */
    int m_lastSample = 0;                                         /**< Last sample index of the open raw file. */

    std::future<Eigen::MatrixXd> m_readFuture; /**< Currently running async block read; valid until its result is taken. */
    int m_inFlightFrom = 0;                    /**< First sample of the currently running async read. */
    bool m_loading = false;                    /**< True while an async read is running. */

    // Queued-up request: set when loadBlockAsync() is called while a read is running.
    // The in-flight read is allowed to complete (no waitForFinished), but its result
    // is discarded; then the pending request is started immediately.
    bool m_hasPending = false; /**< True if another block read is queued behind the current one. */
    int m_pendingFrom = 0;     /**< First sample of the queued request. */
    int m_pendingTo = 0;       /**< Last sample of the queued request. */
};

} // namespace MNEBROWSE

#endif // FIFFBLOCKREADER_H
