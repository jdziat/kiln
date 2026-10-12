#
# This file is licensed under the Apache License v2.0 with LLVM Exceptions.
# See https://llvm.org/LICENSE.txt for license information.
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#
# (c) Copyright 2025 Advanced Micro Devices, Inc. or its affiliates
#
# LLM Matrix Multiplication for Strix Halo NPU2 (bfloat16 version)
# Uses standard bf16 data type with stable Peano-compiled kernel
# Achieves ~1.6 Tflops (use bfp16 version for ~10.2 Tflops when Chess compiler available)
#
import argparse
import numpy as np

from aie.iron import Kernel, ObjectFifo, Program, Runtime, Worker
from aie.iron.placers import SequentialPlacer
from aie.iron.device import NPU2, Tile
from aie.iron.controlflow import range_
from aie.helpers.taplib import TensorTiler2D
from ml_dtypes import bfloat16


def main():
    argparser = argparse.ArgumentParser(
        prog="LLM Matrix Multiplication for Strix Halo NPU2 (bf16)",
        description="Generates MLIR for LLaMA-style matrix multiplication with bfloat16",
    )
    # LLaMA-7B default dimensions
    argparser.add_argument("-M", type=int, default=4096, help="Output rows")
    argparser.add_argument("-K", type=int, default=4096, help="Inner dimension")
    argparser.add_argument("-N", type=int, default=4096, help="Output cols")
    # Tile sizes for bf16 (4x8x4 MAC dimensions on NPU2)
    argparser.add_argument("-m", type=int, default=64, help="Tile M dimension")
    argparser.add_argument("-k", type=int, default=64, help="Tile K dimension")
    argparser.add_argument("-n", type=int, default=32, help="Tile N dimension")
    # Use all 8 columns for maximum throughput
    argparser.add_argument("--n-aie-cols", type=int, choices=[1, 2, 4, 8], default=8)

    args = argparser.parse_args()
    print(llm_matmul_bf16(args.M, args.K, args.N, args.m, args.k, args.n, args.n_aie_cols))


def ceildiv(a, b):
    return (a + b - 1) // b


def llm_matmul_bf16(M, K, N, m, k, n, n_aie_cols):
    """
    Generate MLIR for LLM matrix multiplication C = A @ B using bfloat16.

    Args:
        M: Output rows (typically embedding_dim)
        K: Inner dimension
        N: Output columns
        m, k, n: Tile dimensions
        n_aie_cols: Number of AIE columns (1, 2, 4, or 8)

    Returns:
        MLIR module string
    """
    n_aie_rows = 4
    n_aie_cores = n_aie_rows * n_aie_cols

    # MAC dimensions for bf16 on NPU2: (4, 8, 8) native
    r, s, t = 4, 8, 8

    # Validate dimensions
    assert M % (m * n_aie_rows) == 0, f"M must be divisible by m * n_aie_rows"
    assert K % k == 0, f"K must be divisible by k"
    assert N % (n * n_aie_cols) == 0, f"N must be divisible by n * n_aie_cols"
    assert m % r == 0 and k % s == 0 and n % t == 0

    fifo_depth = 2
    n_tiles_per_core = (M // m) * (N // n) // n_aie_cores

    if n_aie_cols > n_aie_rows:
        n_shim_mem_A = n_aie_rows
    else:
        n_shim_mem_A = n_aie_cols

    n_A_tiles_per_shim = n_aie_rows // n_aie_cols if n_aie_cols < 4 else 1

    dev_ty = NPU2()

    # Tensor types using bfloat16
    A_ty = np.ndarray[(M * K,), np.dtype[bfloat16]]
    B_ty = np.ndarray[(K * N,), np.dtype[bfloat16]]
    C_ty = np.ndarray[(M * N,), np.dtype[bfloat16]]

    # L2 buffer types
    A_l2_ty = np.ndarray[(m * k * n_A_tiles_per_shim,), np.dtype[bfloat16]]
    B_l2_ty = np.ndarray[(k * n,), np.dtype[bfloat16]]
    C_l2_ty = np.ndarray[(m * n * n_aie_rows,), np.dtype[bfloat16]]

    # L1 buffer types
    A_l1_ty = np.ndarray[(m, k), np.dtype[bfloat16]]
    B_l1_ty = np.ndarray[(k, n), np.dtype[bfloat16]]
    C_l1_ty = np.ndarray[(m, n), np.dtype[bfloat16]]

    # Kernel definitions
    zero_kernel = Kernel("zero_bf16", f"mm_{m}x{k}x{n}.o", [C_l1_ty])
    matmul_kernel = Kernel(
        "matmul_bf16_bf16",
        f"mm_{m}x{k}x{n}.o",
        [A_l1_ty, B_l1_ty, C_l1_ty],
    )

    tiles = [[(col, row) for col in range(0, n_aie_cols)] for row in range(0, 6)]
    core_tiles = tiles[2:]

    A_l3l2_fifos = [None] * n_shim_mem_A
    A_l2l1_fifos = [None] * n_aie_rows
    B_l3l2_fifos = [None] * n_aie_cols
    B_l2l1_fifos = [None] * n_aie_cols
    C_l1l2_fifos = [[None] * n_aie_cols for _ in range(n_aie_rows)]
    C_l2l3_fifos = [None] * n_aie_cols

    # Setup ObjectFIFOs for matrix A
    for i in range(n_shim_mem_A):
        A_l3l2_fifos[i] = ObjectFifo(A_l2_ty, name=f"A_L3L2_{i}", depth=fifo_depth)
        start_row = i * n_A_tiles_per_shim
        stop_row = start_row + n_A_tiles_per_shim
        of_offsets = [m * k * j for j in range(stop_row - start_row)]
        # The vectorized microkernel consumes A in r x s blocks.
        a_dims = [[(m // r, r * k), (k // s, s), (r, k), (s, 1)]] * (stop_row - start_row)
        a_tmp_fifos = (
            A_l3l2_fifos[i]
            .cons()
            .split(
                of_offsets,
                obj_types=[A_l1_ty] * (stop_row - start_row),
                names=[f"A_L2L1_{row}" for row in range(start_row, stop_row)],
                dims_to_stream=a_dims,
                placement=Tile(2 * i if n_aie_cols == 8 else i, 1),
            )
        )
        for j in range(stop_row - start_row):
            A_l2l1_fifos[j + start_row] = a_tmp_fifos[j]

    # Setup ObjectFIFOs for matrix B and C
    for col in range(n_aie_cols):
        B_l3l2_fifos[col] = ObjectFifo(B_l2_ty, name=f"B_L3L2_{col}", depth=fifo_depth)
        B_l2l1_fifos[col] = (
            B_l3l2_fifos[col]
            .cons()
            .forward(
                obj_type=B_l1_ty,
                name=f"B_L2L1_{col}",
                # s x t blocks of row-major B, as the microkernel expects.
                dims_to_stream=[(k // s, s * n), (n // t, t), (s, n), (t, 1)],
                placement=Tile(col, 1),
            )
        )

        # The kernel writes C in r x t blocks; restore row-major on the way out.
        C_l2l3_fifos[col] = ObjectFifo(
            C_l2_ty,
            name=f"C_L2L3_{col}",
            depth=fifo_depth,
            dims_to_stream=[(m // r, r * n), (r, t), (n // t, r * t), (t, 1)],
        )
        of_offsets = [m * n * i for i in range(n_aie_rows)]
        c_tmp_fifos = (
            C_l2l3_fifos[col]
            .prod()
            .join(
                of_offsets,
                obj_types=[C_l1_ty] * n_aie_rows,
                names=[f"C_L1L2_{col}_{row}" for row in range(n_aie_rows)],
                depths=[fifo_depth] * n_aie_rows,
                placement=Tile(col, 1),
            )
        )
        for j in range(n_aie_rows):
            C_l1l2_fifos[j][col] = c_tmp_fifos[j]

    # Core compute function
    def core_fn(in_a, in_b, out_c, zero, matmul):
        loop = range(1)
        if n_tiles_per_core > 1:
            loop = range_(n_tiles_per_core)
        for _ in loop:
            elem_out = out_c.acquire(1)
            zero(elem_out)
            for _ in range_(K // k):
                elem_in_a = in_a.acquire(1)
                elem_in_b = in_b.acquire(1)
                matmul(elem_in_a, elem_in_b, elem_out)
                in_a.release(1)
                in_b.release(1)
            out_c.release(1)

    # Create workers
    workers = []
    for row in range(n_aie_rows):
        for col in range(n_aie_cols):
            tile_col, tile_row = core_tiles[row][col]
            workers.append(
                Worker(
                    core_fn,
                    [
                        A_l2l1_fifos[row].cons(),
                        B_l2l1_fifos[col].cons(),
                        C_l1l2_fifos[row][col].prod(),
                        zero_kernel,
                        matmul_kernel,
                    ],
                    placement=Tile(tile_col, tile_row),
                    stack_size=0xD00,
                )
            )

    # Tiling for data movement
    tb_max_n_rows = 4
    tb_n_rows = tb_max_n_rows // 2

    A_tiles = TensorTiler2D.group_tiler(
        (M, K),
        (m * n_A_tiles_per_shim, k),
        (1, K // k),
        pattern_repeat=N // n // n_aie_cols,
        prune_step=False,
    )
    # B is row-major K x N; send each core column's tiles column-first.
    B_tiles = TensorTiler2D.step_tiler(
        (K, N),
        (k, n),
        tile_group_repeats=(K // k, N // n // n_aie_cols),
        tile_group_steps=(1, n_aie_cols),
        tile_group_col_major=True,
        prune_step=False,
    )
    C_tiles = TensorTiler2D.step_tiler(
        (M, N),
        (m * n_aie_rows, n),
        tile_group_repeats=(tb_n_rows, N // n // n_aie_cols),
        tile_group_steps=(1, n_aie_cols),
        prune_step=False,
    )
    c_index = 0

    rt = Runtime()
    with rt.sequence(A_ty, B_ty, C_ty) as (A, B, C):
        rt.start(*workers)

        tg = rt.task_group()
        for tb in range(ceildiv(M // m // n_aie_rows, tb_max_n_rows)):
            for pingpong in [0, 1]:
                if c_index >= len(C_tiles):
                    break

                row_base = tb * tb_max_n_rows + pingpong * tb_max_n_rows // 2
                current_tb_n_rows = min(
                    [tb_max_n_rows // 2, M // m // n_aie_rows - row_base]
                )

                for col in range(n_aie_cols):
                    rt.drain(
                        C_l2l3_fifos[col].cons(),
                        C,
                        tap=C_tiles[c_index],
                        wait=True,
                        task_group=tg,
                        placement=Tile(col, 0),
                    )
                    c_index += 1

                    for tile_row in range(current_tb_n_rows):
                        tile_offset = (
                            (row_base + tile_row) * n_shim_mem_A + col
                        ) % len(A_tiles)

                        if col < n_aie_rows:
                            rt.fill(
                                A_l3l2_fifos[col].prod(),
                                A,
                                tap=A_tiles[tile_offset],
                                task_group=tg,
                                placement=Tile(2 * col if n_aie_cols == 8 else col, 0),
                            )

                        rt.fill(
                            B_l3l2_fifos[col].prod(),
                            B,
                            tap=B_tiles[col],
                            task_group=tg,
                            placement=Tile(col, 0),
                        )

                if tb > 0 or (tb == 0 and pingpong > 0):
                    rt.finish_task_group(tg)
                    tg = rt.task_group()
        rt.finish_task_group(tg)

    my_program = Program(dev_ty, rt)
    return my_program.resolve_program(SequentialPlacer())


if __name__ == "__main__":
    main()
