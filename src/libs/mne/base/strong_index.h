//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     strong_index.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    VertexIndex, SourceIndex and LabelId: indices that cannot be mixed up with each other or with an int.
 *
 * A vertex of a surface, a source of a source space (a row of a source estimate) and the id of a label or cluster
 * are all small integers, and passing one where another is expected places data at a wrong position without any
 * error (T19.2). Each is its own type here: constructed explicitly from an int, never converted back implicitly or
 * into another of them, comparable, hashable and formattable, and as cheap as the int it holds. value() is the int
 * for indexing a matrix or writing a file; make_indices() and index_values() convert whole lists at the boundaries
 * to files and Eigen.
 */

#ifndef BASE_STRONG_INDEX_H
#define BASE_STRONG_INDEX_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <concepts>
#include <cstddef>
#include <format>
#include <functional>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The int of an index type, which compares and orders only with indices of the same type.
 *
 * @brief Base of the strong index types VertexIndex, SourceIndex and LabelId.
 *
 * @snippet ex_base/main.cpp strong_index_usage
 *
 * @tparam Derived   The index type (CRTP), so that two index types never compare with each other.
 *
 * @since 3.0.0
 */
template<class Derived>
class StrongIndex
{
public:
    /** @return The index as an int, e.g. a row of a matrix; -1 for none. @since 3.0.0 */
    [[nodiscard]] constexpr int value() const noexcept
    {
        return m_value;
    }

    /** @return Whether the index is not negative, i.e. not "none". @since 3.0.0 */
    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return m_value >= 0;
    }

    /**
     * @param[in] a   Left index.
     * @param[in] b   Right index of the same type.
     *
     * @return Whether both are the same index.
     *
     * @since 3.0.0
     */
    friend constexpr bool operator==(const Derived& a, const Derived& b) noexcept
    {
        return a.value() == b.value();
    }

    /**
     * @param[in] a   Left index.
     * @param[in] b   Right index of the same type.
     *
     * @return Whether @p a comes before @p b.
     *
     * @since 3.0.0
     */
    friend constexpr bool operator<(const Derived& a, const Derived& b) noexcept
    {
        return a.value() < b.value();
    }

    /**
     * @param[in] a   Left index.
     * @param[in] b   Right index of the same type.
     *
     * @return Whether @p a comes after @p b.
     *
     * @since 3.0.0
     */
    friend constexpr bool operator>(const Derived& a, const Derived& b) noexcept
    {
        return a.value() > b.value();
    }

    /**
     * @param[in] a   Left index.
     * @param[in] b   Right index of the same type.
     *
     * @return Whether @p a does not come after @p b.
     *
     * @since 3.0.0
     */
    friend constexpr bool operator<=(const Derived& a, const Derived& b) noexcept
    {
        return a.value() <= b.value();
    }

    /**
     * @param[in] a   Left index.
     * @param[in] b   Right index of the same type.
     *
     * @return Whether @p a does not come before @p b.
     *
     * @since 3.0.0
     */
    friend constexpr bool operator>=(const Derived& a, const Derived& b) noexcept
    {
        return a.value() >= b.value();
    }

protected:
    // Only the index types construct their base, so no bare StrongIndex stands for an index
    /** Constructs the index -1, which stands for none. @since 3.0.0 */
    constexpr StrongIndex() noexcept = default;

    /**
     * @param[in] value   The index.
     *
     * @since 3.0.0
     */
    constexpr explicit StrongIndex(int value) noexcept
    : m_value(value)
    {
    }

private:
    int m_value = -1; /**< The index; -1 for none. */
};

//=============================================================================================================
/**
 * A vertex of a surface or source space: a row of its rr, the same on the white, pial, inflated and orig surfaces
 * of a hemisphere (FreeSurfer's vertex numbers, MNE's vertno).
 *
 * @brief Index of a vertex.
 *
 * @snippet ex_base/main.cpp strong_index_usage
 *
 * @since 3.0.0
 */
class VertexIndex : public StrongIndex<VertexIndex>
{
public:
    /** Constructs none (-1). @since 3.0.0 */
    constexpr VertexIndex() noexcept = default;

    /**
     * @param[in] value   The vertex; only explicitly, so that no int is taken for one by mistake.
     *
     * @since 3.0.0
     */
    constexpr explicit VertexIndex(int value) noexcept
    : StrongIndex(value)
    {
    }
};

//=============================================================================================================
/**
 * A source of a source space: a row of a source estimate, a (group of) column(s) of a gain matrix; for a clustered
 * source space a cluster.
 *
 * @brief Index of a source.
 *
 * @snippet ex_base/main.cpp strong_index_usage
 *
 * @since 3.0.0
 */
class SourceIndex : public StrongIndex<SourceIndex>
{
public:
    /** Constructs none (-1). @since 3.0.0 */
    constexpr SourceIndex() noexcept = default;

    /**
     * @param[in] value   The source; only explicitly, so that no int is taken for one by mistake.
     *
     * @since 3.0.0
     */
    constexpr explicit SourceIndex(int value) noexcept
    : StrongIndex(value)
    {
    }
};

//=============================================================================================================
/**
 * The id of a label of an annotation (FreeSurfer's colour table id, Label::label_id) or of the label a cluster of a
 * clustered source space belongs to.
 *
 * @brief Id of a label or cluster.
 *
 * @snippet ex_base/main.cpp strong_index_usage
 *
 * @since 3.0.0
 */
class LabelId : public StrongIndex<LabelId>
{
public:
    /** Constructs none (-1). @since 3.0.0 */
    constexpr LabelId() noexcept = default;

    /**
     * @param[in] value   The id; only explicitly, so that no int is taken for one by mistake.
     *
     * @since 3.0.0
     */
    constexpr explicit LabelId(int value) noexcept
    : StrongIndex(value)
    {
    }
};

//=============================================================================================================
/**
 * Makes indices of the ints of a list, e.g. the vertex numbers read from a file.
 *
 * @tparam Index    VertexIndex, SourceIndex or LabelId.
 * @tparam Values   A list of ints with size() and operator[], e.g. std::vector<int>.
 *
 * @param[in] values   The ints.
 *
 * @return One index per int, in the same order.
 *
 * @since 3.0.0
 */
template<class Index, class Values>
[[nodiscard]] std::vector<Index> make_indices(const Values& values)
{
    std::vector<Index> indices;
    indices.reserve(static_cast<std::size_t>(values.size()));
    for (decltype(values.size()) i = 0; i < values.size(); ++i) {
        indices.emplace_back(static_cast<int>(values[i]));
    }
    return indices;
}

//=============================================================================================================
/**
 * @tparam Index   VertexIndex, SourceIndex or LabelId.
 *
 * @param[in] count   The number of indices.
 *
 * @return The indices 0, 1, ..., count - 1, e.g. all vertices of a surface of @p count vertices.
 *
 * @since 3.0.0
 */
template<class Index>
[[nodiscard]] std::vector<Index> index_range(int count)
{
    std::vector<Index> indices;
    indices.reserve(static_cast<std::size_t>(count > 0 ? count : 0));
    for (int i = 0; i < count; ++i) {
        indices.emplace_back(i);
    }
    return indices;
}

//=============================================================================================================
/**
 * The ints of a list of indices, e.g. to write them to a file or to index an Eigen matrix with them.
 *
 * @tparam Values    The list to return, with resize() and operator[], e.g. std::vector<int>.
 * @tparam Indices   A list of VertexIndex, SourceIndex or LabelId with size() and operator[].
 *
 * @param[in] indices   The indices.
 *
 * @return Their ints, in the same order.
 *
 * @since 3.0.0
 */
template<class Values, class Indices>
[[nodiscard]] Values index_values(const Indices& indices)
{
    Values values;
    values.resize(static_cast<decltype(values.size())>(indices.size()));
    for (decltype(indices.size()) i = 0; i < indices.size(); ++i) {
        values[static_cast<decltype(values.size())>(i)] = indices[i].value();
    }
    return values;
}

} // namespace mne

//=============================================================================================================
/**
 * Hashes of the index types (VertexIndex, SourceIndex, LabelId), for std::unordered_map and std::unordered_set.
 */
template<class Index>
requires std::derived_from<Index, mne::StrongIndex<Index>> struct std::hash<Index>
{
    /** @param[in] index The index. @return The hash of its int. @since 3.0.0 */
    std::size_t operator()(Index index) const noexcept
    {
        return std::hash<int>{}(index.value());
    }
};

//=============================================================================================================
/**
 * Formatting of the index types (VertexIndex, SourceIndex, LabelId) as their int, for std::format and mne::Log.
 */
template<class Index>
requires std::derived_from<Index, mne::StrongIndex<Index>> struct std::formatter<Index> : std::formatter<int>
{
    /** @param[in] index The index. @param[in,out] ctx The format context. @return The end of the output. @since 3.0.0 */
    auto format(Index index, std::format_context& ctx) const
    {
        return std::formatter<int>::format(index.value(), ctx);
    }
};

#endif // BASE_STRONG_INDEX_H
