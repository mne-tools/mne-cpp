//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     spirv_reflection.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The resources a SPIR-V module binds - entry point, inputs, outputs, uniform blocks with their std140
 *           layout and samplers - for comparing the SPIR-V of two shader compilers of the same GLSL.
 *
 * Reads only what a vertex or fragment shader of mne_viz declares (OpEntryPoint, OpDecorate, OpMemberDecorate, the
 * scalar, vector, matrix, array, struct, image and pointer types, OpConstant and OpVariable); no SPIR-V tool is needed.
 */

#ifndef TESTS_COMMON_SPIRV_REFLECTION_H
#define TESTS_COMMON_SPIRV_REFLECTION_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace spirv_reflection
{

/** A uniform block: where it is bound, its size and the offset and type of each member. */
struct SpirvUniformBlock
{
    int set = 0;                        /**< Descriptor set. */
    int binding = 0;                    /**< Binding in the set. */
    std::uint32_t size = 0;             /**< Bytes up to the end of the last member. */
    std::vector<std::uint32_t> offsets; /**< Offset of each member. */
    std::vector<std::string> members;   /**< SpirvType of each member, e.g. "mat4x4<f32>" or "vec3<f32>". */

    friend bool operator==(const SpirvUniformBlock&, const SpirvUniformBlock&) = default;
};

/** The resources of one shader stage. */
struct SpirvReflection
{
    bool valid = false;                            /**< Whether the words were a SPIR-V module with one entry point. */
    std::string entry_point;                       /**< Name of the entry point. */
    int execution_model = -1;                      /**< 0 vertex, 4 fragment. */
    std::map<int, std::string> inputs;             /**< SpirvType of each input by location. */
    std::map<int, std::string> outputs;            /**< SpirvType of each output by location; built-ins left out. */
    std::vector<SpirvUniformBlock> uniform_blocks; /**< Uniform blocks by (set, binding). */
    std::vector<std::pair<int, int>> samplers;     /**< Combined image samplers as (set, binding). */
};

namespace detail
{

constexpr std::uint32_t kMagic = 0x07230203u;

enum Op : std::uint32_t
{
    OpEntryPoint = 15,
    OpTypeInt = 21,
    OpTypeFloat = 22,
    OpTypeVector = 23,
    OpTypeMatrix = 24,
    OpTypeImage = 25,
    OpTypeSampledImage = 27,
    OpTypeArray = 28,
    OpTypeStruct = 30,
    OpTypePointer = 32,
    OpConstant = 43,
    OpVariable = 59,
    OpDecorate = 71,
    OpMemberDecorate = 72
};

enum Decoration : std::uint32_t
{
    Block = 2,
    ArrayStride = 6,
    MatrixStride = 7,
    BuiltIn = 11,
    Location = 30,
    Binding = 33,
    DescriptorSet = 34,
    Offset = 35
};

enum StorageClass : std::uint32_t
{
    UniformConstant = 0,
    Input = 1,
    Uniform = 2,
    Output = 3
};

struct SpirvType
{
    std::uint32_t op = 0;
    std::vector<std::uint32_t> operands; /**< The words after the result id. */
};

struct SpirvModule
{
    std::map<std::uint32_t, SpirvType> types;
    std::map<std::uint32_t, std::uint32_t> constants;                                                  /**< Value of each 32-bit constant. */
    std::map<std::uint32_t, std::map<std::uint32_t, std::uint32_t>> decorations;                       /**< id -> decoration -> value. */
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::map<std::uint32_t, std::uint32_t>> members; /**< (struct, member) -> decoration -> value. */
    std::vector<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> variables;                    /**< (id, pointer type, storage class). */

    bool decorated(std::uint32_t id, std::uint32_t decoration) const
    {
        const auto found = decorations.find(id);
        return found != decorations.end() && found->second.contains(decoration);
    }

    std::uint32_t decoration(std::uint32_t id, std::uint32_t decoration) const
    {
        const auto found = decorations.find(id);
        if (found == decorations.end()) {
            return 0;
        }
        const auto value = found->second.find(decoration);
        return value != found->second.end() ? value->second : 0;
    }

    std::string name(std::uint32_t id) const
    {
        const auto found = types.find(id);
        if (found == types.end()) {
            return "?";
        }
        const SpirvType& type = found->second;
        switch (type.op) {
            case OpTypeInt:
                return (type.operands.size() > 1 && type.operands[1] != 0 ? "i" : "u") + std::to_string(type.operands.empty() ? 0 : type.operands[0]);
            case OpTypeFloat:
                return "f" + std::to_string(type.operands.empty() ? 0 : type.operands[0]);
            case OpTypeVector:
                return "vec" + std::to_string(type.operands.at(1)) + "<" + name(type.operands.at(0)) + ">";
            case OpTypeMatrix:
                return "mat" + std::to_string(type.operands.at(1)) + "x" + name(type.operands.at(0));
            case OpTypeArray: {
                const auto length = constants.find(type.operands.at(1));
                return "array<" + name(type.operands.at(0)) + ", " + std::to_string(length != constants.end() ? length->second : 0) + ">";
            }
            case OpTypeSampledImage:
                return "sampler";
            case OpTypeStruct: {
                std::string result = "struct{";
                for (const std::uint32_t member : type.operands) {
                    result += name(member) + ";";
                }
                return result + "}";
            }
            default:
                return "op" + std::to_string(type.op);
        }
    }

    /** Bytes a member of this type takes in a std140 block, with the strides the module declares. */
    std::uint32_t size(std::uint32_t id, std::uint32_t matrix_stride) const
    {
        const auto found = types.find(id);
        if (found == types.end()) {
            return 0;
        }
        const SpirvType& type = found->second;
        switch (type.op) {
            case OpTypeInt:
            case OpTypeFloat:
                return type.operands.empty() ? 0 : type.operands[0] / 8;
            case OpTypeVector:
                return type.operands.at(1) * size(type.operands.at(0), 0);
            case OpTypeMatrix:
                return type.operands.at(1) * matrix_stride;
            case OpTypeArray: {
                const auto length = constants.find(type.operands.at(1));
                return (length != constants.end() ? length->second : 0) * decoration(id, ArrayStride);
            }
            default:
                return 0;
        }
    }
};

} // namespace detail

//=============================================================================================================
/**
 * @param[in] words     A SPIR-V module.
 *
 * @return Its resources; valid is false if the words are no SPIR-V module.
 */
inline SpirvReflection reflect(std::span<const std::uint32_t> words)
{
    using namespace detail;
    SpirvReflection result;
    if (words.size() < 5 || words[0] != kMagic) {
        return result;
    }
    SpirvModule module;
    int entryPoints = 0;
    for (std::size_t at = 5; at < words.size();) {
        const std::uint32_t count = words[at] >> 16;
        const std::uint32_t op = words[at] & 0xffffu;
        if (count == 0 || at + count > words.size()) {
            return result;
        }
        const std::span<const std::uint32_t> operands = words.subspan(at + 1, count - 1);
        switch (op) {
            case OpEntryPoint: {
                ++entryPoints;
                result.execution_model = static_cast<int>(operands[0]);
                const auto* bytes = reinterpret_cast<const char*>(operands.subspan(2).data()); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): SPIR-V packs literal strings into words
                const char* end = bytes + 4 * (operands.size() - 2);
                result.entry_point = std::string(bytes, std::find(bytes, end, '\0'));
                break;
            }
            case OpTypeInt:
            case OpTypeFloat:
            case OpTypeVector:
            case OpTypeMatrix:
            case OpTypeImage:
            case OpTypeSampledImage:
            case OpTypeArray:
            case OpTypeStruct:
            case OpTypePointer:
                module.types[operands[0]] = SpirvType{op, std::vector<std::uint32_t>(operands.begin() + 1, operands.end())};
                break;
            case OpConstant:
                if (operands.size() == 3) {
                    module.constants[operands[1]] = operands[2];
                }
                break;
            case OpVariable:
                module.variables.emplace_back(operands[1], operands[0], operands[2]);
                break;
            case OpDecorate:
                module.decorations[operands[0]][operands[1]] = operands.size() > 2 ? operands[2] : 1u;
                break;
            case OpMemberDecorate:
                module.members[{operands[0], operands[1]}][operands[2]] = operands.size() > 3 ? operands[3] : 1u;
                break;
            default:
                break;
        }
        at += count;
    }
    if (entryPoints != 1) {
        return result;
    }

    for (const auto& [id, pointer, storage] : module.variables) {
        const auto pointerType = module.types.find(pointer);
        if (pointerType == module.types.end() || pointerType->second.operands.size() < 2) {
            continue;
        }
        const std::uint32_t pointee = pointerType->second.operands[1];
        const auto type = module.types.find(pointee);
        const bool builtIn = module.decorated(id, BuiltIn) || (module.members.contains({pointee, 0}) && module.members.at({pointee, 0}).contains(BuiltIn));
        if ((storage == Input || storage == Output) && !builtIn && module.decorated(id, Location)) {
            (storage == Input ? result.inputs : result.outputs)[static_cast<int>(module.decoration(id, Location))] = module.name(pointee);
        } else if (storage == Uniform && type != module.types.end() && type->second.op == OpTypeStruct) {
            SpirvUniformBlock block;
            block.set = static_cast<int>(module.decoration(id, DescriptorSet));
            block.binding = static_cast<int>(module.decoration(id, Binding));
            const std::vector<std::uint32_t>& memberTypes = type->second.operands;
            for (std::uint32_t member = 0; member < memberTypes.size(); ++member) {
                const auto decorations = module.members.find({pointee, member});
                const auto value = [&](std::uint32_t decoration) -> std::uint32_t {
                    if (decorations == module.members.end()) {
                        return 0;
                    }
                    const auto found = decorations->second.find(decoration);
                    return found != decorations->second.end() ? found->second : 0;
                };
                block.offsets.push_back(value(Offset));
                block.members.push_back(module.name(memberTypes[member]));
                block.size = std::max(block.size, value(Offset) + module.size(memberTypes[member], value(MatrixStride)));
            }
            result.uniform_blocks.push_back(std::move(block));
        } else if (storage == UniformConstant && type != module.types.end() && type->second.op == OpTypeSampledImage) {
            result.samplers.emplace_back(static_cast<int>(module.decoration(id, DescriptorSet)), static_cast<int>(module.decoration(id, Binding)));
        }
    }
    result.valid = true;
    return result;
}

} // namespace spirv_reflection

#endif // TESTS_COMMON_SPIRV_REFLECTION_H
