# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Writes the stateful test models of test_engine_inference_stream.

A running sum per channel carried across blocks: y = cumsum(x, axis=2) + state, state_out = y[:, :, -1:].
x and y are [1, 4, T] (T left open), state and state_out [1, 4, 1]. One model in double precision, one in
single precision (the precision of a model is part of the model, D22). Needs the onnx package only:

    python3 make_stateful_integrator.py
"""

import os

import onnx
from onnx import TensorProto, helper


def integrator(element, name):
    x = helper.make_tensor_value_info("x", element, [1, 4, "T"])
    state = helper.make_tensor_value_info("state", element, [1, 4, 1])
    y = helper.make_tensor_value_info("y", element, [1, 4, "T"])
    state_out = helper.make_tensor_value_info("state_out", element, [1, 4, 1])
    constants = [
        helper.make_tensor("axis", TensorProto.INT64, [], [2]),
        helper.make_tensor("starts", TensorProto.INT64, [1], [-1]),
        helper.make_tensor("ends", TensorProto.INT64, [1], [2**62]),
        helper.make_tensor("axes", TensorProto.INT64, [1], [2]),
    ]
    nodes = [
        helper.make_node("CumSum", ["x", "axis"], ["sum"]),
        helper.make_node("Add", ["sum", "state"], ["y"]),
        helper.make_node("Slice", ["y", "starts", "ends", "axes"], ["state_out"]),
    ]
    graph = helper.make_graph(nodes, name, [x, state], [y, state_out], initializer=constants)
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 14)], producer_name="mne-cpp")
    model.ir_version = 8
    onnx.checker.check_model(model)
    return model


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    onnx.save(integrator(TensorProto.DOUBLE, "integrator_f64"), os.path.join(here, "stateful_integrator_f64.onnx"))
    onnx.save(integrator(TensorProto.FLOAT, "integrator_f32"), os.path.join(here, "stateful_integrator_f32.onnx"))
