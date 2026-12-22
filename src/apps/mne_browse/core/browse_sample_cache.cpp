//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_sample_cache.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of BrowseSampleCache.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "browse_sample_cache.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <set>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrowseSampleCache::BrowseSampleCache(std::size_t max_bytes, std::function<void()> arrived)
: m_maxBytes(max_bytes)
, m_arrived(std::move(arrived))
{
    m_thread = std::thread([this]() { run(); });
}

//=============================================================================================================

BrowseSampleCache::~BrowseSampleCache()
{
    {
        const std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    m_thread.join();
}

//=============================================================================================================

void BrowseSampleCache::set_input(BrowseTraceInput input)
{
    {
        const std::lock_guard lock(m_mutex);
        if (input.key == m_input.key && input.data == m_input.data) {
            return;
        }
        m_input = std::move(input);
        ++m_generation;
        m_blocks.clear();
        m_busy.clear();
    }
    m_wake.notify_all();
}

//=============================================================================================================

void BrowseSampleCache::set_view(int first, int span, int direction)
{
    {
        const std::lock_guard lock(m_mutex);
        m_viewFirst = first;
        m_viewSpan = std::max(span, 1);
        m_direction = direction;
    }
    m_wake.notify_all();
}

//=============================================================================================================

bool BrowseSampleCache::holds(int first, int last) const
{
    const std::lock_guard lock(m_mutex);
    if (!m_input.data) {
        return false;
    }
    for (int block = block_of(first); block <= block_of(last); ++block) {
        if (!m_blocks.contains(block)) {
            return false;
        }
    }
    return true;
}

//=============================================================================================================

std::pair<int, int> BrowseSampleCache::held_range(int sample, int first, int last) const
{
    const std::lock_guard lock(m_mutex);
    if (!m_input.data || last < first) {
        return {0, -1};
    }
    const int lowest = block_of(first);
    const int highest = block_of(last);
    int from = std::clamp(block_of(sample), lowest, highest);
    while (from <= highest && !m_blocks.contains(from)) {
        ++from;
    }
    if (from > highest) {
        return {0, -1};
    }
    int to = from;
    while (from > lowest && m_blocks.contains(from - 1)) {
        --from;
    }
    while (to < highest && m_blocks.contains(to + 1)) {
        ++to;
    }
    return {std::max(first, block_range(from).first), std::min(last, block_range(to).second)};
}

//=============================================================================================================

std::vector<std::vector<float>> BrowseSampleCache::copy(int first, int last) const
{
    std::vector<std::shared_ptr<const Block>> blocks;
    {
        const std::lock_guard lock(m_mutex);
        if (!m_input.data || last < first) {
            return {};
        }
        for (int block = block_of(first); block <= block_of(last); ++block) {
            const auto it = m_blocks.find(block);
            if (it == m_blocks.end()) {
                return {};
            }
            blocks.push_back(it->second);
        }
    }
    const std::size_t channels = blocks.front()->rows.size();
    std::vector<std::vector<float>> rows(channels, std::vector<float>(static_cast<std::size_t>(last - first + 1)));
    for (const std::shared_ptr<const Block>& block : blocks) {
        const int length = block->rows.empty() ? 0 : static_cast<int>(block->rows.front().size());
        const int from = std::max(first, block->first);
        const int to = std::min(last, block->first + length - 1);
        if (to < from) {
            continue;
        }
        for (std::size_t ch = 0; ch < channels; ++ch) {
            std::memcpy(rows[ch].data() + (from - first), block->rows[ch].data() + (from - block->first), static_cast<std::size_t>(to - from + 1) * sizeof(float));
        }
    }
    return rows;
}

//=============================================================================================================

int BrowseSampleCache::compute_now(int first, int last)
{
    BrowseTraceInput input;
    std::uint64_t generation = 0;
    std::vector<int> missing;
    {
        const std::lock_guard lock(m_mutex);
        if (!m_input.data) {
            return 0;
        }
        for (int block = block_of(first); block <= block_of(last); ++block) {
            if (!m_blocks.contains(block)) {
                missing.push_back(block);
            }
        }
        if (missing.empty()) {
            return 0;
        }
        input = m_input;
        generation = m_generation;
    }
    // In runs of neighbouring blocks: a filter computes its margins once per run
    std::size_t at = 0;
    while (at < missing.size()) {
        std::size_t end = at + 1;
        while (end < missing.size() && end - at < 4 && missing[end] == missing[end - 1] + 1) {
            ++end;
        }
        keep(compute(input, missing[at], missing[end - 1]), generation);
        at = end;
    }
    const std::lock_guard lock(m_mutex);
    m_computedNow += missing.size();
    return static_cast<int>(missing.size());
}

//=============================================================================================================

std::size_t BrowseSampleCache::bytes() const
{
    const std::lock_guard lock(m_mutex);
    std::size_t total = 0;
    for (const auto& [index, block] : m_blocks) {
        for (const std::vector<float>& row : block->rows) {
            total += row.size() * sizeof(float);
        }
    }
    return total;
}

//=============================================================================================================

int BrowseSampleCache::block_count() const
{
    const std::lock_guard lock(m_mutex);
    return static_cast<int>(m_blocks.size());
}

//=============================================================================================================

std::uint64_t BrowseSampleCache::computed_ahead() const
{
    const std::lock_guard lock(m_mutex);
    return m_computedAhead;
}

//=============================================================================================================

std::uint64_t BrowseSampleCache::computed_now() const
{
    const std::lock_guard lock(m_mutex);
    return m_computedNow;
}

//=============================================================================================================

bool BrowseSampleCache::idle() const
{
    const std::lock_guard lock(m_mutex);
    const std::vector<int> planned = plan();
    return m_busy.empty() && std::ranges::all_of(planned, [this](int block) { return m_blocks.contains(block); });
}

//=============================================================================================================

void BrowseSampleCache::run()
{
    std::unique_lock lock(m_mutex);
    while (true) {
        std::vector<int> run;
        m_wake.wait(lock, [this, &run]() {
            if (m_stop) {
                return true;
            }
            // The first block of the plan that is neither there nor computed, and its neighbours of the plan after it
            // in the direction of motion: a filter computes its margins once per run
            const std::vector<int> planned = plan();
            const auto wanted = [this](int block) {
                return !m_blocks.contains(block) && !m_busy.contains(block);
            };
            const auto first = std::ranges::find_if(planned, wanted);
            if (first == planned.end()) {
                return false;
            }
            const std::set<int> plannedSet(planned.begin(), planned.end());
            const int step = m_direction < 0 ? -1 : 1;
            const std::size_t longest = m_input.filtered.empty() ? 2 : 4;
            run = {*first};
            while (run.size() < longest && plannedSet.contains(run.back() + step) && wanted(run.back() + step)) {
                run.push_back(run.back() + step);
            }
            return true;
        });
        if (m_stop) {
            return;
        }
        m_busy.insert(run.begin(), run.end());
        const BrowseTraceInput input = m_input;
        const std::uint64_t generation = m_generation;
        const auto [lowest, highest] = std::ranges::minmax(run);
        lock.unlock();
        std::vector<std::shared_ptr<const Block>> blocks = compute(input, lowest, highest);
        keep(std::move(blocks), generation);
        if (m_arrived) {
            m_arrived();
        }
        lock.lock();
        if (generation == m_generation) {
            m_computedAhead += run.size();
            for (const int block : run) {
                m_busy.erase(block);
            }
        }
    }
}

//=============================================================================================================

int BrowseSampleCache::block_of(int sample) const
{
    const int offset = sample - m_input.first_sample;
    return offset >= 0 ? offset / block_samples : -((-offset + block_samples - 1) / block_samples);
}

//=============================================================================================================

std::pair<int, int> BrowseSampleCache::block_range(int block) const
{
    const int count = m_input.data ? static_cast<int>(m_input.data->cols()) : 0;
    const int first = m_input.first_sample + block * block_samples;
    return {first, std::min(first + block_samples, m_input.first_sample + count) - 1};
}

//=============================================================================================================

int BrowseSampleCache::block_limit() const
{
    const std::size_t channels = m_input.data ? static_cast<std::size_t>(m_input.data->rows()) : 0;
    const std::size_t perBlock = std::max<std::size_t>(channels * block_samples * sizeof(float), 1);
    // The blocks of the window shown are kept whatever the bound
    const int shown = m_viewSpan / block_samples + 2;
    return std::max(static_cast<int>(m_maxBytes / perBlock), shown);
}

//=============================================================================================================

std::vector<int> BrowseSampleCache::plan() const
{
    std::vector<int> planned;
    if (!m_input.data || m_input.data->cols() <= 0) {
        return planned;
    }
    const int blocks = block_of(m_input.first_sample + static_cast<int>(m_input.data->cols()) - 1) + 1;
    const int span = std::max(m_viewSpan, 1);
    const int first = std::clamp(m_viewFirst, m_input.first_sample, m_input.first_sample + static_cast<int>(m_input.data->cols()) - 1);
    std::set<int> seen;
    const auto add = [&](int block) {
        if (block >= 0 && block < blocks && seen.insert(block).second) {
            planned.push_back(block);
        }
    };
    for (int block = block_of(first); block <= block_of(first + span - 1); ++block) {
        add(block);
    }
    // Then ahead and behind, nearest first, two blocks ahead for every one behind
    const int step = m_direction < 0 ? -1 : 1;
    const int aheadFrom = step > 0 ? block_of(first + span - 1) + 1 : block_of(first) - 1;
    const int behindFrom = step > 0 ? block_of(first) - 1 : block_of(first + span - 1) + 1;
    const int aheadCount = (ahead_windows * span + block_samples - 1) / block_samples;
    const int behindCount = (behind_windows * span + block_samples - 1) / block_samples;
    int ahead = 0;
    int behind = 0;
    while (ahead < aheadCount || behind < behindCount) {
        for (int k = 0; k < 2 && ahead < aheadCount; ++k, ++ahead) {
            add(aheadFrom + step * ahead);
        }
        if (behind < behindCount) {
            add(behindFrom - step * behind);
            ++behind;
        }
    }
    planned.resize(std::min(planned.size(), static_cast<std::size_t>(block_limit())));
    return planned;
}

//=============================================================================================================

std::vector<std::shared_ptr<const BrowseSampleCache::Block>> BrowseSampleCache::compute(const BrowseTraceInput& input, int first_block, int last_block) const
{
    std::vector<std::shared_ptr<const Block>> blocks;
    if (!input.data) {
        return blocks;
    }
    const int count = static_cast<int>(input.data->cols());
    const auto range = [&input, count](int block) {
        const int first = input.first_sample + block * block_samples;
        return std::pair{first, std::min(first + block_samples, input.first_sample + count) - 1};
    };
    const int from = range(first_block).first;
    const int to = range(last_block).second;
    const MatrixXd samples = browse_segment(input, from, to);
    if (samples.cols() != to - from + 1) {
        return blocks;
    }
    for (int index = first_block; index <= last_block; ++index) {
        const auto [first, last] = range(index);
        auto block = std::make_shared<Block>();
        block->first = first;
        block->rows.assign(static_cast<std::size_t>(samples.rows()), std::vector<float>(static_cast<std::size_t>(last - first + 1)));
        // In pieces of columns that stay in the cache while every row takes its part
        constexpr Index kPiece = 256;
        for (Index column = first - from; column <= last - from; column += kPiece) {
            const Index end = std::min<Index>(column + kPiece, last - from + 1);
            for (Index ch = 0; ch < samples.rows(); ++ch) {
                float* row = block->rows[static_cast<std::size_t>(ch)].data();
                for (Index s = column; s < end; ++s) {
                    row[s - (first - from)] = static_cast<float>(samples(ch, s));
                }
            }
        }
        blocks.push_back(std::move(block));
    }
    return blocks;
}

//=============================================================================================================

void BrowseSampleCache::keep(std::vector<std::shared_ptr<const Block>> blocks, std::uint64_t generation)
{
    const std::lock_guard lock(m_mutex);
    if (generation != m_generation) {
        return;
    }
    for (std::shared_ptr<const Block>& block : blocks) {
        const int index = block_of(block->first);
        m_blocks[index] = std::move(block);
    }
    // Over the bound: the blocks the view does not plan go, the farthest from it first
    const int limit = block_limit();
    if (std::ssize(m_blocks) <= limit) {
        return;
    }
    const std::vector<int> planned = plan();
    const std::set<int> keepers(planned.begin(), planned.end());
    const int centre = block_of(m_viewFirst + m_viewSpan / 2);
    std::vector<int> others;
    for (const auto& [index, block] : m_blocks) {
        if (!keepers.contains(index)) {
            others.push_back(index);
        }
    }
    std::ranges::sort(others, [centre](int a, int b) { return std::abs(a - centre) > std::abs(b - centre); });
    for (const int index : others) {
        if (std::ssize(m_blocks) <= limit) {
            break;
        }
        m_blocks.erase(index);
    }
}
