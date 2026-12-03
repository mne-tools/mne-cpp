//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *

 * @file     runmnagraphskill.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 *
 * @brief    RunMnaGraphSkill implementation.
 *
 *           Executes the pipeline of an MNA project. The project is loaded
 *           from disk, its `pipeline` list (List<PipelineNode>) is wrapped into a
 *           transient `PipelineGraph`, and `GraphExecutor::execute` is called.
 *           The produced result keys are reported back into the workflow
 *           graph as a JSON summary so downstream Studio steps can branch
 *           on success/failure.
 */

#include "runmnagraphskill.h"

#include <workflowgraph.h>

#include <mne/mna/pipeline_graph.h>
#include <mne/engine/graph_executor.h>
#include <mne/mna/mna_file.h>
#include <mne/mna/project.h>

#include <mne/base/json.h>
#include <mne/base/string_utils.h>

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

using namespace MNEANALYZESTUDIO;
using namespace mne;

namespace
{

QJsonObject objectSchema(const QJsonObject& properties, const QJsonArray& required = QJsonArray())
{
    return QJsonObject{
        {"type", "object"},
        {"properties", properties},
        {"required", required}};
}

QString resolveUri(const QString& uri)
{
    return ISkillOperator::localPathFromUri(uri);
}

} // namespace

RunMnaGraphSkill::RunMnaGraphSkill(QObject* parent)
: ISkillOperator(parent)
{
}

QJsonObject RunMnaGraphSkill::getOperatorDefinition() const
{
    return QJsonObject{
        {"skill_id", "mne.skills.run_mna_graph"},
        {"tool_name", "run_mna_graph"},
        {"display_name", "Run MNA Pipeline"},
        {"description", "Execute the pipeline of an MNA project and report the resulting context keys."},
        {"extension_id", "mna-skills"},
        {"extension_display_name", "MNA Project Skills"},
        {"inputs_schema", objectSchema(QJsonObject{{"project_path", QJsonObject{{"type", "string"}, {"title", "MNA project path"}}}}, QJsonArray{"project_path"})},
        {"parameters_schema", objectSchema(QJsonObject{{"graph_inputs", QJsonObject{{"type", "object"}, {"title", "Graph inputs"}, {"description", "Optional name->value map injected into GraphExecutor::execute."}}}})},
        {"outputs_schema", objectSchema(QJsonObject{{"result_keys", QJsonObject{{"type", "array"}, {"title", "Result keys"}, {"description", "List of nodeId::portName keys produced by the executor."}}}, {"node_count", QJsonObject{{"type", "integer"}, {"title", "Node count"}}}}, QJsonArray{"result_keys", "node_count"})}};
}

QJsonObject RunMnaGraphSkill::executeSkill(const WorkflowNode& nodeState)
{
    const QJsonObject inObj = nodeState.resolvedInputs.value("project_path").toObject();
    QString uri = inObj.value("uri").toString();
    if (uri.isEmpty()) {
        uri = nodeState.resolvedInputs.value("project_path").toString();
    }
    if (uri.isEmpty()) {
        return QJsonObject{
            {"status", "error"},
            {"message", QStringLiteral("Run MNA node `%1`: missing `project_path` input.").arg(nodeState.uid)}};
    }

    const QString path = resolveUri(uri);
    if (!QFileInfo::exists(path)) {
        return QJsonObject{
            {"status", "error"},
            {"message", QStringLiteral("Run MNA node `%1`: project `%2` not found.").arg(nodeState.uid, path)}};
    }

    Expected<Project> read = MnaFile::read(path_from_utf8(path.toStdString()));
    if (!read) {
        return QJsonObject{
            {"status", "error"},
            {"message", QStringLiteral("Run MNA node `%1`: %2").arg(nodeState.uid, QString::fromUtf8(read.error().what()))}};
    }

    // Wrap the project pipeline into a transient graph for the executor.
    PipelineGraph graph;
    for (PipelineNode& node : read->pipeline) {
        graph.add_node(std::move(node));
    }

    if (const StringList validationErrors = GraphExecutor::validate(graph); !validationErrors.empty()) {
        QJsonArray errs;
        for (const std::string& e : validationErrors) {
            errs.append(QString::fromStdString(e));
        }
        return QJsonObject{
            {"status", "error"},
            {"message", QStringLiteral("Run MNA node `%1`: graph validation failed.").arg(nodeState.uid)},
            {"errors", errs}};
    }

    const QByteArray inputsJson = QJsonDocument(nodeState.parameters.value("graph_inputs").toObject()).toJson(QJsonDocument::Compact);
    PortValues graphInputs;
    const JSONDocument inputsDocument = JSONDocument::from_json(inputsJson.toStdString());
    for (const auto& [key, value] : inputsDocument.object()) {
        graphInputs.emplace(key, value);
    }

    const GraphExecutor::Context context = GraphExecutor::execute(graph, graphInputs);

    QJsonArray keys;
    for (const auto& [key, value] : context.results) {
        keys.append(QString::fromStdString(key));
    }

    return QJsonObject{
        {"status", "completed"},
        {"message", QStringLiteral("Executed MNA pipeline `%1` (%2 nodes, %3 result keys).").arg(QFileInfo(path).fileName()).arg(graph.nodes().size()).arg(keys.size())},
        {"outputs", QJsonObject{{"result_keys", keys}, {"node_count", static_cast<int>(graph.nodes().size())}}}};
}
