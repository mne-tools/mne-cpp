//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     node_parameter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Node parameter definitions: value checks and JSON conversion.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "node_parameter.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <type_traits>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** A number of a value, if it is one. */
std::optional<double> number_of(const NodeParameterValue& value)
{
    if (const auto* integer = std::get_if<std::int64_t>(&value)) {
        return static_cast<double>(*integer);
    }
    if (const auto* real = std::get_if<double>(&value)) {
        return *real;
    }
    return std::nullopt;
}

EngineExpected<double> in_range(const NodeParameterInfo& info, double number)
{
    if (!std::isfinite(number) || number < info.minimum || number > info.maximum) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("{} = {} is outside [{}, {}]", info.id, number, info.minimum, info.maximum));
    }
    return number;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::to_string(ParameterApply apply) noexcept
{
    switch (apply) {
        case ParameterApply::Immediate:
            return "immediate";
        case ParameterApply::BlockBoundary:
            return "block_boundary";
        case ParameterApply::Restart:
            return "restart_required";
    }
    return "unknown";
}

//=============================================================================================================

std::string_view mne::to_string(NodeParameterType type) noexcept
{
    switch (type) {
        case NodeParameterType::Bool:
            return "bool";
        case NodeParameterType::Int:
            return "int";
        case NodeParameterType::Double:
            return "double";
        case NodeParameterType::Choice:
            return "choice";
        case NodeParameterType::Text:
            return "text";
        case NodeParameterType::List:
            return "list";
    }
    return "unknown";
}

//=============================================================================================================

EngineExpected<NodeParameterValue> mne::check_parameter_value(const NodeParameterInfo& info, const NodeParameterValue& value)
{
    const auto wrong = [&info]() {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("{} takes a value of type {}", info.id, to_string(info.type)));
    };
    switch (info.type) {
        case NodeParameterType::Bool:
            if (std::holds_alternative<bool>(value)) {
                return value;
            }
            return wrong();
        case NodeParameterType::Int: {
            const std::optional<double> number = number_of(value);
            if (!number || std::floor(*number) != *number) {
                return wrong();
            }
            auto checked = in_range(info, *number);
            if (!checked) {
                return std::unexpected(checked.error());
            }
            return NodeParameterValue(static_cast<std::int64_t>(std::llround(*checked)));
        }
        case NodeParameterType::Double: {
            const std::optional<double> number = number_of(value);
            if (!number) {
                return wrong();
            }
            auto checked = in_range(info, *number);
            if (!checked) {
                return std::unexpected(checked.error());
            }
            return NodeParameterValue(*checked);
        }
        case NodeParameterType::Choice: {
            const auto* text = std::get_if<std::string>(&value);
            if (!text) {
                return wrong();
            }
            if (std::ranges::find(info.options, *text) == info.options.end()) {
                return engine_error(EngineErrorCode::InvalidParameter, std::format("{} = '{}' is not one of its options", info.id, *text));
            }
            return value;
        }
        case NodeParameterType::Text:
            if (std::holds_alternative<std::string>(value)) {
                return value;
            }
            return wrong();
        case NodeParameterType::List: {
            const auto* list = std::get_if<std::vector<double>>(&value);
            if (!list) {
                return wrong();
            }
            for (const double item : *list) {
                auto checked = in_range(info, item);
                if (!checked) {
                    return std::unexpected(checked.error());
                }
            }
            return value;
        }
    }
    return wrong();
}

//=============================================================================================================

JSONValue mne::parameter_to_json(const NodeParameterValue& value)
{
    return std::visit(
        [](const auto& v) -> JSONValue {
            using V = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<V, std::monostate>) {
                return JSONValue(nullptr);
            } else if constexpr (std::is_same_v<V, std::vector<double>>) {
                JSONArray array;
                array.reserve(v.size());
                for (const double item : v) {
                    // A named value: moving a JSONValue temporary into the array trips GCC 14's -Wmaybe-uninitialized at -O1
                    const JSONValue entry(item);
                    array.append(entry);
                }
                return JSONValue(std::move(array));
            } else {
                return JSONValue(v);
            }
        },
        value);
}

//=============================================================================================================

EngineExpected<NodeParameterValue> mne::parameter_from_json(const NodeParameterInfo& info, const JSONValue& value)
{
    NodeParameterValue converted;
    if (value.is_bool()) {
        converted = value.to_bool();
    } else if (value.is_integer()) {
        converted = value.to_integer();
    } else if (value.is_number()) {
        converted = value.to_double();
    } else if (value.is_string()) {
        converted = value.to_std_string();
    } else if (value.is_array()) {
        const JSONArray& array = value.to_array();
        std::vector<double> list;
        list.reserve(array.size());
        for (std::size_t i = 0; i < array.size(); ++i) {
            if (!array[i].is_number()) {
                return engine_error(EngineErrorCode::InvalidParameter, std::format("{} takes a list of numbers", info.id));
            }
            list.push_back(array[i].to_double());
        }
        converted = std::move(list);
    }
    return check_parameter_value(info, converted);
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ParameterChange::~ParameterChange() = default;
