#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the closed-form stand-in of the Universal Brain Model encoder that test_ml_ubm_encoder runs.

Needs ``pip install onnx`` (written with onnx 1.21). The model has the I/O contract of an encoder exported by
scripts/ml/export_ubm_onnx.py: inputs ``x`` (1, C, 1600) and ``channel_positions`` (1, C, F), output ``tokens``
(1, C * 16, W), float32 with fixed shapes, here C = 4 channels, F = 3 features and W = 5. Instead of a transformer
it computes, for channel c, 0.5-s step t (samples 100 t to 100 t + 99) and dimension k,

    m[c, t]            = mean of x[c, 100 t : 100 t + 100]
    tokens[c * 16 + t, k] = m[c, t] a[k] + (p[c] B)[k] + sum over c' of (m[c', t] e[k] + ((p[c'] - u) D)[k])

with u = -0.1, the feature value of the padding. The sum over all channels makes the tokens of a channel depend
on the others: a padded channel (x = 0, every feature u) adds nothing, any other content does. The constants
below are those of the test. It also writes three models that are no encoder: wrong input names, a dynamic
channel dimension, and a token count that does not fit the channels.

The output is byte-for-byte reproducible: ``python3 make_ubm_test_encoder.py`` rewrites the same files.
"""

from pathlib import Path

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper

CHANNELS = 4
SAMPLES = 1600
FEATURES = 3
WIDTH = 5
TOKEN_SAMPLES = 100
STEPS = SAMPLES // TOKEN_SAMPLES
UNKNOWN = np.float32(-0.1)

A = np.array([1.0, -2.0, 0.5, 3.0, -0.25], dtype=np.float32)
E = np.array([0.25, 0.0, -1.0, 0.5, 2.0], dtype=np.float32)
B = np.array([[0.5, -1.0, 2.0, 0.0, 1.5], [-0.75, 0.25, 1.0, -2.0, 0.5], [1.25, 0.5, -0.5, 1.0, -1.0]], dtype=np.float32)
D = np.array([[0.125, 0.0, -0.5, 1.0, 0.25], [0.0, 0.75, 0.25, -0.25, 0.5], [-1.0, 0.5, 0.0, 0.375, -0.125]], dtype=np.float32)

METADATA = {
    "mne_cpp.model": "closed-form stand-in of the Universal Brain Model encoder",
    "mne_cpp.size": "test",
    "mne_cpp.device": "eeg",
    "test.not_kept": "a key the encoder does not keep",
}

HERE = Path(__file__).parent


def finish(graph, metadata=None):
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 18)], producer_name="mne-cpp")
    model.ir_version = 10
    for key, value in (metadata or {}).items():
        entry = model.metadata_props.add()
        entry.key = key
        entry.value = value
    onnx.checker.check_model(model, full_check=True)
    return model


def int64s(name, values):
    return numpy_helper.from_array(np.array(values, dtype=np.int64), name)


def encoder():
    nodes = [
        # m (1, C, 16): mean of every block of 100 samples
        helper.make_node("Reshape", ["x", "blocks_shape"], ["blocks"]),
        helper.make_node("ReduceMean", ["blocks", "axis3"], ["m"], keepdims=0),
        helper.make_node("Unsqueeze", ["m", "axis3"], ["m4"]),
        helper.make_node("Mul", ["m4", "A"], ["own_signal"]),
        # (p[c] B) for every step
        helper.make_node("MatMul", ["channel_positions", "B"], ["pb"]),
        helper.make_node("Unsqueeze", ["pb", "axis2"], ["own_position"]),
        # the sums over all channels, of which a padded channel is 0
        helper.make_node("ReduceSum", ["m4", "axis1"], ["m_all"], keepdims=1),
        helper.make_node("Mul", ["m_all", "E"], ["all_signal"]),
        helper.make_node("Sub", ["channel_positions", "U"], ["shifted"]),
        helper.make_node("MatMul", ["shifted", "D"], ["pd"]),
        helper.make_node("ReduceSum", ["pd", "axis1"], ["pd_all"], keepdims=1),
        helper.make_node("Unsqueeze", ["pd_all", "axis2"], ["all_position"]),
        helper.make_node("Sum", ["own_signal", "own_position", "all_signal", "all_position"], ["grid"]),
        helper.make_node("Reshape", ["grid", "tokens_shape"], ["tokens"]),
    ]
    initializers = [
        int64s("blocks_shape", [1, CHANNELS, STEPS, TOKEN_SAMPLES]),
        int64s("tokens_shape", [1, CHANNELS * STEPS, WIDTH]),
        int64s("axis1", [1]),
        int64s("axis2", [2]),
        int64s("axis3", [3]),
        numpy_helper.from_array(A, "A"),
        numpy_helper.from_array(E, "E"),
        numpy_helper.from_array(B, "B"),
        numpy_helper.from_array(D, "D"),
        numpy_helper.from_array(np.array(UNKNOWN, dtype=np.float32), "U"),
    ]
    graph = helper.make_graph(
        nodes,
        "ubm_test_encoder",
        [helper.make_tensor_value_info("x", TensorProto.FLOAT, [1, CHANNELS, SAMPLES]),
         helper.make_tensor_value_info("channel_positions", TensorProto.FLOAT, [1, CHANNELS, FEATURES])],
        [helper.make_tensor_value_info("tokens", TensorProto.FLOAT, [1, CHANNELS * STEPS, WIDTH])],
        initializer=initializers,
    )
    return finish(graph, METADATA)


def event_fixture():
    """Weight-free Analyze/Scan test double: two moments per EEG channel and half-second.

    The metadata mocks the seeded export contract, never a pretrained checkpoint. The only
    initializers are integer reshape dimensions and axes. Positions are deliberately unused.
    """
    graph = helper.make_graph(
        [helper.make_node("Reshape", ["x", "shape"], ["patches"]),
         helper.make_node("Mul", ["patches", "patches"], ["squares"]),
         helper.make_node("ReduceMean", ["patches", "axis"], ["mean"], keepdims=1),
         helper.make_node("ReduceMean", ["squares", "axis"], ["power"], keepdims=1),
         helper.make_node("Concat", ["mean", "power"], ["tokens"], axis=2)],
        "test_only_eeg_moments",
        [helper.make_tensor_value_info("x", TensorProto.FLOAT, [1, 60, SAMPLES]),
         helper.make_tensor_value_info("channel_positions", TensorProto.FLOAT, [1, 60, FEATURES])],
        [helper.make_tensor_value_info("tokens", TensorProto.FLOAT, [1, 60 * STEPS, 2])],
        initializer=[int64s("shape", [1, 60 * STEPS, TOKEN_SAMPLES]), int64s("axis", [2])],
    )
    return finish(graph, {"mne_cpp.model": "universal-brain", "mne_cpp.size": "xtiny", "mne_cpp.device": "eeg",
                          "mne_cpp.weights": "random initialisation, seed 0",
                          "mne_cpp.weights_licence": "none (random initialisation)",
                          "test.description": "Closed-form test double only, no UBM weights"})


def no_encoder(name, x_name, x_shape, token_count):
    """Zeros of the declared token shape, whatever the inputs: a valid model whose ports are no encoder's."""
    graph = helper.make_graph(
        [helper.make_node("ConstantOfShape", ["tokens_shape"], ["tokens"],
                          value=numpy_helper.from_array(np.zeros(1, dtype=np.float32)))],
        name,
        [helper.make_tensor_value_info(x_name, TensorProto.FLOAT, x_shape),
         helper.make_tensor_value_info("channel_positions", TensorProto.FLOAT, [1, CHANNELS, FEATURES])],
        [helper.make_tensor_value_info("tokens", TensorProto.FLOAT, [1, token_count, WIDTH])],
        initializer=[int64s("tokens_shape", [1, token_count, WIDTH])],
    )
    return finish(graph)


def closed_form(x, positions):
    """The tokens of (C, 1600) signals and (C, F) positions, padded to the capacity as the encoder does."""
    channels = x.shape[0]
    xs = np.zeros((CHANNELS, SAMPLES), dtype=np.float64)
    ps = np.full((CHANNELS, FEATURES), UNKNOWN, dtype=np.float64)
    xs[:channels] = x
    ps[:channels] = positions
    m = xs.reshape(CHANNELS, STEPS, TOKEN_SAMPLES).mean(axis=2)
    tokens = (m[:, :, None] * A + (ps @ B)[:, None, :] + m.sum(axis=0)[None, :, None] * E
              + ((ps - UNKNOWN) @ D).sum(axis=0))
    return tokens.reshape(CHANNELS * STEPS, WIDTH)[: channels * STEPS]


if __name__ == "__main__":
    onnx.save(encoder(), HERE / "ubm_test_encoder.onnx")
    onnx.save(event_fixture(), HERE / "test_only_eeg_moments.onnx")
    onnx.save(no_encoder("wrong_names", "signal", [1, CHANNELS, SAMPLES], CHANNELS * STEPS), HERE / "ubm_wrong_names.onnx")
    onnx.save(no_encoder("dynamic_channels", "x", [1, "channels", SAMPLES], CHANNELS * STEPS), HERE / "ubm_dynamic_channels.onnx")
    onnx.save(no_encoder("wrong_token_count", "x", [1, CHANNELS, SAMPLES], CHANNELS * STEPS - 1), HERE / "ubm_wrong_token_count.onnx")

    # A check of the graph against the closed form, with ONNX Runtime if it is installed
    try:
        import onnxruntime
    except ImportError:
        onnxruntime = None
    if onnxruntime is not None:
        rng = np.random.default_rng(2026)
        x = rng.standard_normal((CHANNELS, SAMPLES)).astype(np.float32)
        p = rng.standard_normal((CHANNELS, FEATURES)).astype(np.float32)
        session = onnxruntime.InferenceSession(str(HERE / "ubm_test_encoder.onnx"))
        (tokens,) = session.run(None, {"x": x[None], "channel_positions": p[None]})
        print("max |onnx - closed form| =", np.abs(tokens[0] - closed_form(x, p)).max())
