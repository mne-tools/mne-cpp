//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     backend_bench.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Qt vs SDL3 benchmark (D65): the same 2-D and 3-D scenes through the GPUFrame renderers of both
 *           backends, offscreen, with fixed frame counts.
 */

#ifndef TEST_VIZ_BACKEND_CONFORMANCE_BACKEND_BENCH_H
#define TEST_VIZ_BACKEND_CONFORMANCE_BACKEND_BENCH_H

/**
 * Runs the benchmark: test_viz_backend_conformance --bench [--out results.json] [--frames n] [--warmup n]
 * [--width w] [--height h] [--ratio r] [--png-dir dir] [--scenes a,b,...] [--data dir].
 *
 * Every scene - plot widgets, the raw trace view, the evoked channel view, the panels of the application frame, the
 * brain with a source estimate, MRI slices and the multimodal scene of MNE Analyze - is drawn by every renderer of
 * this build (SDL GPU, QRhi) at the same size into an offscreen target, so no swap chain and no vertical sync limit
 * it. Each frame is animated (the camera turns, the traces scroll, the data changes) so that every frame has work to
 * do; a frame is timed from its input to the GPU's completion of it. The warm-up frames are left out. Per scene and
 * renderer the median and 95th percentile of the frame time and the process CPU time per frame are written; GPU time
 * is not: SDL3's GPU API has no timestamp queries, so it would compare nothing.
 *
 * @param[in] argc  Number of arguments.
 * @param[in] argv  The arguments, argv[1] being --bench.
 *
 * @return 0 when every scene was drawn by every renderer available, or when no GPU renderer exists here (a skip).
 */
int run_backend_bench(int argc, char* argv[]);

#endif // TEST_VIZ_BACKEND_CONFORMANCE_BACKEND_BENCH_H
