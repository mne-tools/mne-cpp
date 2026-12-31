#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Check pretrained Analyze → Scan (offline raw and embeddings) and Browse on the MNE sample.

Only local, separately obtained weights are used. Nothing is uploaded or published. This small
four-condition check is not tutorial accuracy, online inference or a physical timing measurement.
Run from the repository with the pinned UBM environment. The processor reads the local weights folder.
"""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import json
import math
import os
from pathlib import Path
import subprocess
import sys

import export_ubm_onnx as export

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts' / 'parity'))


def require(ok, message):
    if not ok:
        raise ValueError(message)


def reference(report, device, size, weights, sliding, stride):
    """Independently crop, preprocess, encode and score on the original recording clock."""
    import mne
    import numpy as np
    import torch
    from sklearn.preprocessing import RobustScaler
    from universal_brain import load_processor

    path = Path(report['recording_id'])
    raw = mne.io.read_raw_fif(path, verbose=False)
    rate = raw.info['sfreq']
    require((raw.first_samp, raw.last_samp, rate) == (report['first_sample'], report['last_sample'], report['sfreq']),
            'Recording clock differs')
    labels = {int(t): int(c) for t, _, c in mne.find_events(raw, stim_channel='STI 014', verbose=False)}
    raw.pick(['eeg'] if device == 'eeg' else ['mag', 'grad'])
    require(raw.ch_names == [c['name'] for c in report['channels']], 'Channel order differs')
    # Use only the reference processor's spatial features; never scale held-out samples with its whole-file statistics.
    positions = load_processor(weights, device=device)(path, starts=[0.0], duration=8.0)['channel_positions']
    encoder = export.build_encoder(size, device, weights)
    sensor_map = report['sensor_map']
    require(sensor_map['frame'] == 'MNI305' and sensor_map['feature'] == 0, 'Wrong sensor frame or feature')
    require([s['name'] for s in sensor_map['sensors']] == raw.ch_names, 'Sensor map order differs')
    np.testing.assert_allclose([s['position_m'] for s in sensor_map['sensors']], positions.numpy()[0, :, :3],
                               atol=2e-7, rtol=0)
    mapped = iter(sensor_map['events'])

    def encode(signal, first, sample=None):
        window = torch.from_numpy(signal[:, first:first + 1600][None])
        with torch.no_grad():
            tokens = encoder(window, positions).numpy().reshape(len(raw.ch_names), 16, -1)
        if sample is not None:
            event = next(mapped)
            require(event['sample'] == sample, 'Sensor map anchor differs')
            expected = tokens[:, 4:6, 0].mean(axis=1, dtype='float64')
            np.testing.assert_allclose(event['values'], expected, atol=1e-5, rtol=0)
            require(np.argmax(event['values']) == np.argmax(expected), 'Sensor map peak differs')
        return tokens[:, 4:6].mean(axis=(0, 1), dtype='float64')

    scaler = RobustScaler()
    embeddings = []
    event_windows = {}
    error = 0.0
    require(report['training']['end'] == report['training_end'] <= report['held_out']['begin'], 'Split leakage')
    for split in ('training', 'held_out'):
        spec = report[split]
        start, end = spec['begin'], spec['end']
        block = raw.copy().crop((start - raw.first_samp) / rate, (end - 1 - raw.first_samp) / rate).load_data()
        require((block.first_samp, block.last_samp) == (start, end - 1), 'Incorrect sample support')
        block.notch_filter([50., 100., 150., 200., 250., 60., 120., 180., 240.], picks='all', verbose=False)
        block.filter(0.1, 75., picks='all', verbose=False)
        block.resample(200., verbose=False)
        data = block.get_data().T
        if split == 'training':
            scaler.fit(data)
            np.testing.assert_allclose(scaler.center_, [c['median'] for c in report['channels']], rtol=1e-7, atol=1e-18)
            np.testing.assert_allclose(scaler.scale_, [c['iqr_scale'] for c in report['channels']], rtol=1e-8, atol=1e-25)
        scaled = scaler.transform(data).T.astype('float32').clip(-20, 20)
        rows = []
        for event, observed in zip(spec['events'], report[split + '_embeddings'], strict=True):
            sample = event['sample']
            require(sample == observed['sample'] and labels[sample] == event['condition_id'] == observed['condition_id'],
                    f'Wrong event at {sample}')
            first = round(((sample - start) / rate - 2) * 200)
            row = encode(scaled, first, sample if split == 'held_out' else None)
            if split == 'held_out':
                event_windows[first] = sample, row
            np.testing.assert_allclose(row, observed['embedding'], atol=1e-5, rtol=0)
            error = max(error, float(np.max(np.abs(row - observed['embedding']))))
            rows.append(row)
        embeddings.append(np.stack(rows))

    require(next(mapped, None) is None, 'Extra sensor map event')
    train, test = embeddings
    ids = np.array(report['condition_ids'])
    y = np.array([e['condition_id'] for e in report['training']['events']])
    means = np.stack([train[y == i].mean(axis=0) for i in ids])
    residual = np.vstack([train[y == i] - mu for i, mu in zip(ids, means)])
    cov = residual.T @ residual / len(train)
    alpha = report['shrinkage']
    cov = (1 - alpha) * cov + alpha * np.trace(cov) * np.eye(len(cov)) / len(cov)
    precision = np.linalg.inv(cov)

    def check_scores(vectors, decisions):
        delta = vectors[:, None, :] - means
        scores = -0.5 * np.einsum('ijk,kl,ijl->ij', delta, precision, delta)
        scores -= scores[:, :1]
        np.testing.assert_allclose(scores, [r['scores'] for r in decisions], atol=0.01, rtol=5e-4)
        np.testing.assert_array_equal(ids[scores.argmax(axis=1)], [r['predicted'] for r in decisions])

    check_scores(test, report['decisions'])
    # The held-out interval is prepared once. Keep the original trigger at a grid/event collision.
    grid = set(range(0, scaled.shape[1] - 1600 + 1, stride))
    require((sliding['model_samples'], sliding['model_sfreq'], sliding['stride_samples']) ==
            (scaled.shape[1], 200, stride), 'Wrong model clock')
    vectors = []
    for offset, window in zip(sorted(grid | event_windows.keys()), sliding['windows'], strict=True):
        require((window['model_begin'], window['model_sample'], window['model_end']) ==
                (offset, offset + 400, offset + 1600), 'Incorrect model window')
        require(window['scored'] == (offset in event_windows) and window['on_grid'] == (offset in grid),
                'Incorrect event/grid membership')
        if offset in event_windows:
            anchor, vector = event_windows[offset]
            left, right = anchor - math.ceil(2 * rate), anchor + math.ceil(6 * rate)
            require(window['actual'] == labels[anchor], 'Incorrect sliding event label')
        else:
            anchor = start + round((offset + 400) * rate / 200)
            left = start + math.floor(offset * rate / 200)
            right = min(end, start + math.ceil((offset + 1600) * rate / 200))
            require('actual' not in window, 'Unlabelled window used for scoring')
            vector = encode(scaled, offset)
        require((window['begin'], window['sample'], window['end']) == (left, anchor, right), 'Wrong raw support')
        np.testing.assert_allclose(window['onset_s'], raw.times[anchor - raw.first_samp], atol=1e-12, rtol=0)
        vectors.append(vector)
    check_scores(np.stack(vectors), sliding['windows'])

    # Include an unlabelled, overlapping context unavailable in Analyze's event report.
    browse_vectors = dict(event_windows.values())
    extra = min(browse_vectors) + round(rate / 2)
    browse_vectors[extra] = encode(scaled, round(((extra - start) / rate - 2) * 200))
    return raw, error, browse_vectors


def check_browse_extraction(browse, model, report, raw, vectors):
    """Check Browse's own pooled windows and all query rankings against PyTorch and NumPy."""
    import numpy as np

    digest = json.loads(model.with_suffix('.json').read_text(encoding='utf-8'))['sha256']
    require(digest == export.sha256(model), 'Local encoder differs from the export record')
    fields = ('recording_id', 'first_sample', 'last_sample', 'sfreq', 'channels', 'features', 'training_end')
    decode = {key: report[key] for key in fields}
    for split in ('training', 'held_out'):
        decode[split] = {key: report[split][key] for key in ('begin', 'end')}
    params = dict(model=str(model), model_sha256=digest, decode=decode, samples=list(vectors))
    extracted = browse.call('browse.ubm.extract', params)
    require(extracted['model_sha256'] == digest and extracted['features'] == report['features'],
            'Lost Browse encoder provenance')
    rate = raw.info['sfreq']
    require((extracted['file'], extracted['first_sample'], extracted['last_sample'], extracted['sfreq']) ==
            (report['recording_id'], raw.first_samp, raw.last_samp, rate), 'Wrong Browse clock')
    samples = np.array(list(vectors))
    expected = np.stack(list(vectors.values()))
    windows = extracted['windows']
    for at, window in zip(samples, windows, strict=True):
        require((window['begin'], window['sample'], window['end']) ==
                (at - math.ceil(2 * rate), at, at + math.ceil(6 * rate)), 'Wrong Browse support')
    actual = np.array([window['embedding'] for window in windows])
    np.testing.assert_allclose(actual, expected, atol=1e-5, rtol=0)
    unit = expected / np.linalg.norm(expected, axis=1, keepdims=True)
    search = {key: extracted[key] for key in ('file', 'first_sample', 'last_sample', 'sfreq', 'windows')}
    for i, at in enumerate(samples):
        ranked = browse.call('browse.ubm.search', dict(search, query_sample=int(at), limit=len(windows) - 1))
        if i == 0:
            direct = browse.call('browse.ubm.extract', dict(params, query_sample=int(at), limit=len(windows) - 1))
            provenance = ('file', 'first_sample', 'last_sample', 'sfreq', 'features', 'model_sha256')
            require('windows' not in direct and all(direct[key] == extracted[key] for key in provenance),
                    'Unexpected embeddings or missing provenance in native Browse ranking')
            require(direct['query'] == ranked['query'] and direct['matches'] == ranked['matches'],
                    'Native Browse ranking differs from extract then search')
        cosine = unit @ unit[i]
        order = [j for j in np.lexsort((samples, -cosine)) if j != i]
        require(ranked['query']['sample'] == at, 'Wrong Browse query')
        np.testing.assert_array_equal([m['sample'] for m in ranked['matches']], samples[order])
        np.testing.assert_allclose([m['time'] for m in ranked['matches']], raw.times[samples[order] - raw.first_samp],
                                   atol=1e-12, rtol=0)
        np.testing.assert_allclose([m['similarity'] for m in ranked['matches']], cosine[order], atol=1e-5, rtol=0)
    return {'windows': len(windows), 'max_embedding_error': float(np.max(np.abs(actual - expected)))}


def check(args, device, work):
    import mne
    import numpy as np
    from check_browse_parity import Browse as HeadlessApp, RAW

    def program(name):
        return args.bin / ('mne_' + name + ('.exe' if os.name == 'nt' else ''))

    os.environ['MNE_CPP_SETTINGS_DIR'] = str(work / 'settings')
    registry = json.loads(subprocess.check_output([program('analyze'), '--registry-json']))
    entry = next(c for c in registry['commands'] if c['id'] == 'analyze.ubm.decode')
    model = args.models / export.file_name(args.size, device, args.weights)
    probe = work / 'probe.json'
    params = dict(entry['examples'][0], raw=str(RAW), model=str(model), file=str(probe), map_feature=0)
    with closing_app(HeadlessApp(program('analyze'), work / 'analyze')) as analyze:
        report = analyze.call(entry['id'], params)
    features = report['features']
    require(features['model_id'] == f'universal-brain-{args.size}-{device}' and
            features['mne_cpp.weights'] == 'release ' + export.LOCK['configs'][args.size]['repo'] and
            features['mne_cpp.weights_sha256'] == export.sha256(args.weights / 'model.safetensors') and
            features['mne_cpp.weights_licence'] == 'CC-BY-NC-4.0' and features['mne_cpp.attribution'],
            'Missing or mismatched pretrained identity, attribution or licence')
    file = work / 'analyze.json'
    file.write_text(json.dumps(report), encoding='utf-8')
    replay = json.loads(subprocess.check_output([program('scan'), '--headless', '--ubm-replay', file, '--probe', probe]))
    require(replay['mode'] == 'offline_embeddings' and replay['features'] == features and
            replay['accuracy'] == report['accuracy'], 'Scan identity or accuracy mismatch')
    # No cached embeddings, labels predicted by Analyze or accuracy are available to the raw replay.
    inputs = {key: value for key, value in report.items()
              if key not in ('training_embeddings', 'held_out_embeddings', 'decisions', 'accuracy', 'sensor_map')}
    raw_file = work / 'raw-replay.json'
    raw_file.write_text(json.dumps(inputs), encoding='utf-8')
    command = [program('scan'), '--headless', '--ubm-replay', raw_file, '--probe', probe,
               '--ubm-raw', RAW, '--ubm-model', model]
    decoded = json.loads(subprocess.check_output(command))
    stride = 813  # One grid collision on the MNE sample; mapping it back naively loses one raw sample.
    sliding = json.loads(subprocess.check_output([*command, '--ubm-stride-samples', str(stride)]))
    require(sliding['mode'] == 'offline_raw_sliding' and sliding['causal'] is False and
            sliding['decisions'] == decoded['decisions'] and sliding['accuracy'] == decoded['accuracy'] and
            sliding['features'] == features, 'Sliding replay changed event scores or provenance')
    raw, error, browse_vectors = reference(report, device, args.size, args.weights, sliding, stride)
    (work / 'sliding.json').write_text(json.dumps(sliding, indent=2) + '\n', encoding='utf-8')
    require(decoded['mode'] == 'offline_raw' and decoded['prepare_ns'] > 0, 'Missing raw replay preparation')
    for key in ('recording_id', 'sfreq', 'first_sample', 'last_sample', 'features', 'training_end',
                'condition_ids', 'shrinkage', 'accuracy', 'decisions'):
        require(decoded[key] == replay[key], f'Raw and embedding replay differ: {key}')
    for key in ('encode_ns', 'predict_ns'):
        require(len(decoded[key]) == len(report['decisions']) and all(ns >= 0 for ns in decoded[key]),
                f'Invalid raw replay timings: {key}')
    with closing_app(HeadlessApp(program('browse'), work / 'browse')) as browse:
        info = browse.call('browse.open', {'file': str(RAW)})
        extraction = check_browse_extraction(browse, model, report, raw, browse_vectors)
        windows = [{k: row[k] for k in ('begin', 'end', 'sample', 'embedding')} for row in report['held_out_embeddings']]
        clock = {k: info[k] for k in ('file', 'first_sample', 'last_sample', 'sfreq')}
        matches = browse.call('browse.ubm.search', dict(clock, windows=windows, query_sample=windows[0]['sample']))['matches']
        x = np.array([row['embedding'] for row in windows])
        unit = x / np.linalg.norm(x, axis=1, keepdims=True)
        cosine = unit @ unit[0]
        order = np.argsort(-cosine[1:], kind='stable') + 1
        np.testing.assert_array_equal([m['sample'] for m in matches], [windows[i]['sample'] for i in order])
        np.testing.assert_allclose([m['similarity'] for m in matches], cosine[order], atol=1e-13, rtol=0)
        # Give Browse only the calibration, local encoder, frozen probe and event times.
        # It must reproduce the independently checked Analyze scores without labels or embeddings.
        calibration = {key: inputs[key] for key in ('recording_id', 'first_sample', 'last_sample', 'sfreq',
                                                    'channels', 'features', 'training_end', 'condition_ids', 'shrinkage')}
        for split in ('training', 'held_out'):
            calibration[split] = {key: inputs[split][key] for key in ('begin', 'end')}
        scored = browse.call('browse.ubm.extract', dict(model=str(model), model_sha256=export.sha256(model),
                             decode=calibration, samples=[w['sample'] for w in reversed(windows)],
                             probe=json.loads(probe.read_text(encoding='utf-8'))))['predictions']
        require(scored['condition_ids'] == report['condition_ids'] and scored['features'] == features, 'Browse probe mismatch')
        for actual, expected in zip(scored['decisions'], report['decisions'], strict=True):
            require(all(actual[k] == expected[k] for k in ('sample', 'predicted', 'scores')), 'Browse decision differs')
        added = browse.call('browse.ubm.annotate', {'decode': scored})['annotations']
        output = work / 'predictions-annot.fif'
        browse.call('browse.annotations.save', {'file': str(output)})
        saved = mne.read_annotations(output)
        require(len(saved) == len(added), 'Saved annotation count differs')
        for i, (row, decision, annotation) in enumerate(zip(report['decisions'], replay['decisions'], added, strict=True)):
            require(all(decision[k] == row[k] for k in ('sample', 'actual', 'predicted', 'scores')), 'Scan decision differs')
            at = row['sample']
            np.testing.assert_allclose([decision['onset_s'], annotation['onset']], raw.times[at - raw.first_samp], atol=1e-12, rtol=0)
            require(saved.orig_time == raw.info['meas_date'] and round(saved.onset[i] * raw.info['sfreq']) == at and
                    saved.description[i] == f"UBM/{row['predicted']}" and saved.extras[i]['sample'] == at,
                    'Prediction is misplaced in FIFF')
            for key in ('model_id', 'mne_cpp.attribution', 'mne_cpp.weights_licence'):
                require(saved.extras[i][key] == features[key], f'Lost {key} in FIFF')
        browse.call('edit.undo')
        require(browse.call('browse.annotations.list')['count'] == info['annotations'], 'Undo did not restore annotations')
        browse.call('edit.redo')
        require(browse.call('browse.annotations.list')['count'] == len(added), 'Redo did not restore annotations')
    return {'features': features, 'channels': len(report['channels']), 'max_embedding_error': error,
            'decisions': replay['decisions'], 'predict_ns': replay['predict_ns'], 'accuracy': replay['accuracy'],
            'onnx_sha256': export.sha256(model), 'mode': 'offline_embeddings',
            'sliding_windows': len(sliding['windows']), 'stride_samples': stride, 'browse_extraction': extraction,
            'raw_replay': {key: decoded[key] for key in ('mode', 'prepare_ns', 'encode_ns', 'predict_ns')}}


@contextmanager
def closing_app(app):
    try:
        yield app
    finally:
        app.quit()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', type=Path, required=True)
    parser.add_argument('--size', choices=export.SIZES, default='xtiny')
    parser.add_argument('--weights', type=Path, required=True, help='Human-obtained local release folder')
    parser.add_argument('--models', type=Path, required=True, help='Converted EEG and MEG ONNX folder')
    parser.add_argument('--out', type=Path, required=True, help='New local results folder outside the repository')
    args = parser.parse_args()
    args.bin = args.bin.resolve()
    args.out = args.out.resolve()
    require(not args.out.is_relative_to(ROOT), 'Keep model outputs outside the source tree')
    os.umask(0o077)
    os.environ.update(HF_HUB_OFFLINE='1', HF_HUB_DISABLE_TELEMETRY='1', MNE_CPP_OPEN_URLS='0',
                      QT_QPA_PLATFORM='offscreen', SDL_VIDEODRIVER='dummy', MNE_CPP_UPDATE_CHECK='0')
    versions = export.check_environment()
    export.release_folder(args.size, args.weights)
    import torch
    torch.set_num_threads(2)
    torch.set_num_interop_threads(1)
    args.out.mkdir(parents=True, exist_ok=False)
    results = {'versions': versions, 'protocol': 'MNE sample, 8 training events and 4 held out; 8 s context, 1 s pooling'}
    for device in export.DEVICES:
        work = args.out / device
        work.mkdir()
        results[device] = check(args, device, work)
        print(device, 'max embedding delta', results[device]['max_embedding_error'], 'accuracy', results[device]['accuracy'])
    (args.out / 'summary.json').write_text(json.dumps(results, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
