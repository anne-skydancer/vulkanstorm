// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llvertexbuffer.h"
#include "llmeshsupply.h"
#include "../../../experiments/llrender/core/alpha_owned.h"

namespace render_extract::m5
{
// Shared geometry contract for the main deferred and transparency passes.
// The caller owns the current program and its material state. A descriptor
// borrows only the publication referenced by this synchronous submission.
inline bool describeMesh(render::alpha_owned::Mesh& mesh,const LLVertexBuffer& vb,
                         U32 mask,U64 revision) noexcept
{
    using VB=LLVertexBuffer;
    using F=render::alpha_owned::Format;
    static_assert(VB::TYPE_MAX==14);
    constexpr F formats[]={F::float3,F::float3,F::float2,F::float2,F::float2,F::float2,
                           F::color,F::color,F::float4,F::float1,F::float4,F::float4,F::joints,F::index};
    if (!revision || revision!=vb.publishedRevision() || !mask || (mask & ~vb.getTypeMask())) return false;
    const auto src=vb.elementSource();
    mesh.revision=revision;
    mesh.vertices=src.vertices;
    mesh.indices=src.indices;
    mesh.vertexBytes=vb.getSize();
    mesh.indexBytes=vb.getIndicesSize();
    mesh.restoreArray=VB::boundVertexArray();
    mesh.mask=mask;
    const auto* volume=vb.volume();
    if (volume)
    {
        if (!llmesh::active || !volume->covers(vb,llmesh::active->epoch)) return false;
        mesh.token=volume->token;
        mesh.indexOffset=volume->indexOffset;
        mesh.baseVertex=volume->baseVertex;
        mesh.pageBytes=volume->vertexCapacity*VB::calcVertexSize(volume->layout);
        mesh.pageIndexBytes=volume->indexCapacity;
    }
    for (U32 i=0;i<VB::TYPE_MAX;++i)
    {
        const bool alias=i==VB::TYPE_COLOR && (mask&VB::MAP_EMISSIVE);
        if (!alias && !(mask&(1u<<i))) continue;
        const auto field=alias ? VB::TYPE_EMISSIVE : i==VB::TYPE_TEXTURE_INDEX ?
            VB::TYPE_VERTEX : VB::AttributeType(i);
        mesh.attributes[i]={(volume ? volume->planes[field] : vb.getOffset(field))+(i==VB::TYPE_TEXTURE_INDEX ? 12u : 0u),
                            VB::sTypeSize[field],formats[i]};
    }
    return true;
}
}
