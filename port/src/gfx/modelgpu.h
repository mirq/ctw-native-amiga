// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Resident model batches (features/gpu-vertex-work, step 2): a static model's batches as one buffer object, each
// batch drawn with its node matrix on the modelview stack, instead of transforming every vertex on the CPU every
// frame. Off unless the host turns it on (the Amiga host does); the immediate loops stay the reference and the
// fallback, and the PC build never takes this path.
#pragma once
#include "gfx/model.h"
#include <vector>

void Model_SetResident(bool on);
bool Model_Resident();

// The triangles of batch b in model space, as PropLibrary::drawModel and Vehicle::render emit them before the node
// matrix: per vertex x y z (times scale), nx ny nz (/ 32767), u v (/ 2048); the stitched strip's odd triangles
// with their 2nd and 3rd vertices swapped, triangles with two equal positions skipped. Appends to out.
void Model_BatchTriangles(const Model& m, const ModelBatch& b, std::vector<float>& out);

// The node matrix as an OpenGL column-major 4x4 (the loops' pp[r] = r[r][c] * q[c] + t[r]).
void Model_NodeToGl(const NodeMatrix& n, float out[16]);

// True when GL's normal transform of this node equals the loops' (n' = R n): R a rotation, or a rotation times a
// uniform scale when GL_NORMALIZE is on.
bool Model_NodeNormalsMatch(const NodeMatrix& n, bool normalize);

// Draws batch index bi of m resident with node matrix `node` (the current GL state is the batch's). False when it
// cannot (off, the node fails Model_NodeNormalsMatch): the caller then draws the batch with its loop.
// The arrays it sets up stay on for the next batch: the caller calls Model_ResidentEnd after its batches.
bool Model_DrawBatchResident(const Model& m, size_t bi, const NodeMatrix& node, bool normalize);
// The same for the run of batches first..last (Model_BatchRunEnd): one draw, as their triangles lie in a row.
bool Model_DrawBatchesResident(const Model& m, size_t first, size_t last, const NodeMatrix& node, bool normalize);
// The last batch of the run from batch i whose batches draw alike: neighbours in the array (so their triangles
// follow each other in the resident buffer) with i's texture, flags, node and alpha, each with a bit of `mask` in
// its visibility mask (~0u: every batch). The loops' state calls are the same for each batch of a run, so the run
// drawn at once gives the same picture (features/minigl-rework: the batches split only by their masks).
size_t Model_BatchRunEnd(const Model& m, size_t i, uint32_t mask);
void Model_ResidentEnd();   // the arrays off and the buffer unbound, as before the first resident batch

// True for the identity (rotation 1, translation 0): drawn without a matrix of its own.
bool Model_NodeIsIdentity(const NodeMatrix& n);
