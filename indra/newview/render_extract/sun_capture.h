// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "record_session.h"
#include "../lldrawpool.h"
#include "llvertexbuffer.h"
#include "../../../experiments/llrender/core/sun_batch.h"
#include "../../../experiments/llrender/core/sun_ranges.h"
#include <glm/gtc/type_ptr.hpp>

namespace render_extract::m5
{
// This adapter operates only between pre-cull and publication. Keep the
// viewer references inside capture(), and only owned arrays beyond it.
struct SunCapture
{
    using Batch=render::sun::Batch;
    using Matrix=render::sun::Matrix;
    using Serial=std::uint64_t;
    using Spans=std::vector<render::sun::Span>;
    Batch batch;
    std::vector<records::Id> owners;
    std::vector<records::Id> hints;
    Serial tries{}, empty{}, skipped{}, invalid{}, late{}, over{}, failures{};
    Serial xyzChecked{}, xyzDifferent{};
    Serial window{}, hinted{};
    unsigned attempts{}, submitted{};
    Serial vertices{}, indices{};
    unsigned next{};
    bool sealed{};

    void start(Serial worlds)
    {
        reset();
        if (window!=worlds/120)
        {
            window=worlds/120;
            attempts=submitted=0;
            hints.clear();
        }
        next=unsigned(window%4);
    }

    bool due() const { return attempts<12 && submitted<2; }

    void reset()
    {
        batch={};
        owners.clear();
        vertices=indices=0;
        sealed=false;
    }

    static bool valid(const LLVolumeFace& f)
    {
        return f.mNumVertices>=3 && f.mNumVertices<=f.mNumAllocatedVertices && f.mPositions &&
            f.mNumIndices>=3 && f.mNumIndices%3==0 && f.mIndices;
    }

    // Only the actual indices are compared. VBO padding and the float
    // carrying a texture index in W have no part in the solid shadow.
    bool append(const LLVolumeFace& src,render::mesh::Key key,const Matrix& relative,
                const Matrix& clip,const U8* baked,const U16* words,unsigned base)
    {
        if (!valid(src) || !baked || !words) return false;
        if (vertices+src.mNumVertices>Batch::maxVertices ||
            indices+src.mNumIndices>Batch::maxIndices || batch.faces.size()>=Batch::maxFaces)
        {
            ++over;
            return false;
        }
        render::sun::Face face;
        face.key=key;
        face.state={relative,clip};
        face.positions.resize(4*src.mNumVertices,1.f);
        face.baked.resize(4*src.mNumVertices,1.f);
        face.indices.assign(src.mIndices,src.mIndices+src.mNumIndices);
        face.reference.reserve(src.mNumIndices);
        for (int i=0;i<src.mNumIndices;++i)
        {
            const unsigned local=unsigned(words[i])-base;
            if (local>=unsigned(src.mNumVertices) || local!=src.mIndices[i]) return false;
            face.reference.push_back(U16(local));
        }
        // Separate stale source geometry from final projection arithmetic.
        // Keep both streams intact even when the CPU writer disagrees.
        LLMatrix4a transform(relative.data());
        Serial different=0;
        for (int i=0;i<src.mNumVertices;++i)
        {
            std::copy_n(src.mPositions[i].getF32ptr(),3,&face.positions[4*i]);
            std::memcpy(&face.baked[4*i],baked+16*i,12);
            LLVector4a p;
            transform.affineTransform(src.mPositions[i],p);
            different+=!std::equal(p.getF32ptr(),p.getF32ptr()+3,&face.baked[4*i]);
        }
        const auto finite=[](const auto& a) {
            return std::all_of(a.begin(),a.end(),[](float v){return meshFinite(v);});
        };
        if (!finite(face.positions) || !finite(face.baked) || !finite(relative) || !finite(clip)) return false;
        for (const auto& existing:batch.faces)
            if (existing.key==key && (existing.indices!=face.indices ||
                existing.positions.size()!=face.positions.size() ||
                std::memcmp(existing.positions.data(),face.positions.data(),face.positions.size()*sizeof(float))))
                return false;
        vertices+=src.mNumVertices;
        xyzChecked+=src.mNumVertices;
        xyzDifferent+=different;
        indices+=src.mNumIndices;
        batch.faces.push_back(std::move(face));
        return true;
    }

    using Ranges=std::unordered_multimap<const LLVertexBuffer*,const LLDrawInfo*>;
    // A rotating walk through the entire scene rarely intersects a small
    // cascade. Seed the next pre-cull walk with IDs only. Neither eligibility
    // nor visibility, transforms or VBOs survive to the following display.
    void nominate(LLCullResult& result,const Ranges& ranges)
    {
        const auto n=result.getVisibleGroupsSize();
        if (!n || ranges.empty()) return;
        auto** groups=result.beginVisibleGroups();
        unsigned visited=0;
        for (unsigned i=0;i<n && i<64 && visited<128 && hints.size()<4;++i)
        {
            auto* g=groups[(tries*37+i)%n];
            if (!g || g->isDead()) continue;
            for (auto j=g->getDataBegin();j!=g->getDataEnd() && visited<128 && hints.size()<4;++j)
            {
                ++visited;
                auto* d=static_cast<LLDrawable*>((*j)->getDrawable());
                if (!d || d->isDead() || d->isActive()) continue;
                auto* v=records::volume(d->getVObj().get());
                if (!v || v->isAttachment() || v->isFlexible()) continue;
                for (auto* f:d->getFaces())
                    if (f && ranges.find(f->getVertexBuffer())!=ranges.end())
                    {
                        hints.push_back(records::look_detail::id(v->getID()));
                        break;
                    }
            }
        }
    }

    void beforeCull(Serial id,records::FrameInputs* inputs=current())
    {
        if (hints.empty() || !due()) return;
        if (!inputs || inputs->display!=id || inputs->tick!=gFrameCount) return;
        const auto start=std::chrono::steady_clock::now();
        for (const auto& key:hints)
        {
            if (auto* v=records::resolve(key))
            {
                inputs->request(*v);
                ++hinted;
            }
            if (std::chrono::steady_clock::now()-start>=std::chrono::microseconds(250)) break;
        }
        hints.clear();
    }

    void member(const records::CurrentMember& member,const records::Row& row,
                const Ranges& ranges,const glm::mat4& view,const glm::mat4& projection,Spans* spans)
    {
        auto* object=records::resolve(member.key.id);
        auto* drawable=object ? object->mDrawable.get() : nullptr;
        if (!drawable || drawable->isActive() || drawable->isState(LLDrawable::ANIMATED_CHILD) ||
            !drawable->getRegion() || object->isFlexible() || object->isAttachment() ||
            (object->isSculpted() && !object->isMesh())) return;
        const auto* mesh=object->getVolume();
        if (!mesh || row.geometry->resident<0) return;
        const auto* model=&drawable->getRegion()->mRenderMatrix;
        glm::mat4 modelView=view;
        modelView*=glm::make_mat4(&model->mMatrix[0][0]);
        glm::mat4 product=projection;
        product*=modelView;
        Matrix clip;
        std::copy_n(glm::value_ptr(product),16,clip.begin());
        for (auto* face:drawable->getFaces())
        {
            if (batch.faces.size()>=Batch::maxFaces) return;
            if (!face || face->isState(LLFace::RIGGED) || face->getIndicesStart()<0) continue;
            const auto* vb=face->getVertexBuffer();
            if (!vb) continue;
            const auto matches=ranges.equal_range(vb);
            const auto n=face->getIndicesCount(),first=U32(face->getIndicesStart()),base=U32(face->getGeomIndex());
            const int offset=face->getTEOffset();
            if (offset<0 || offset>=mesh->getNumVolumeFaces() || !n) continue;
            const auto& src=mesh->getVolumeFace(offset);
            for (auto i=matches.first;i!=matches.second;++i)
            {
                const auto& draw=*i->second;
                if (draw.mModelMatrix!=model || draw.mOffset>first || draw.mStart>base ||
                    Serial(first)+n>Serial(draw.mOffset)+draw.mCount ||
                    Serial(base)+face->getGeomCount()>Serial(draw.mEnd)+1) continue;
                if (!valid(src) || U32(src.mNumIndices)!=n || src.mNumVertices>face->getGeomCount() ||
                    face->getGeomCount()-src.mNumVertices>3 || Serial(first)+n>vb->getNumIndices() ||
                    Serial(base)+face->getGeomCount()>vb->getNumVerts() ||
                    vb->getIndicesSize()!=Serial(vb->getNumIndices())*2 ||
                    !vb->hasDataType(LLVertexBuffer::TYPE_VERTEX) ||
                    vb->hasDataType(LLVertexBuffer::TYPE_JOINT) || vb->hasDataType(LLVertexBuffer::TYPE_WEIGHT) ||
                    vb->hasDataType(LLVertexBuffer::TYPE_WEIGHT4) || !vb->getMappedData() || !vb->getMappedIndices() ||
                    vb->getOffset(LLVertexBuffer::TYPE_VERTEX)+Serial(vb->getNumVerts())*16>vb->getSize())
                { ++skipped; break; }
                const auto* positions=vb->getMappedData()+vb->getOffset(LLVertexBuffer::TYPE_VERTEX)+16*base;
                const auto* elements=reinterpret_cast<const U16*>(vb->getMappedIndices())+first;
                const auto& asset=object->isMesh() && row.geometry->mesh!=records::Id{} ?
                    row.geometry->mesh : member.key.id;
                const auto prior=over;
                if (append(src,{asset,U32(row.geometry->resident),U32(offset)},member.where.relative,
                           clip,positions,elements,base))
                {
                    if (spans) spans->push_back({&draw,draw.mOffset,draw.mCount,first,n});
                }
                else if (prior==over) ++invalid;
                break;
            }
        }
    }

    static records::FrameInputs* current()
    {
        return records::session ? records::session->sunFrame() : nullptr;
    }

    void capture(Serial id,LLCullResult& result,const unsigned* passes,unsigned count,unsigned cascade,
                 unsigned width,unsigned height,const float* view,const float* projection,
                 records::FrameInputs* inputs=current(),Spans* spans=nullptr)
    {
        if (batch.display || !id || cascade!=next ||
            !width || !height || width>4096 || height>4096) return;
        if (!inputs || inputs->display!=id || inputs->tick!=gFrameCount) return;
        ++tries;
        ++attempts;
        batch={id,cascade,width,height,{}};
        Ranges ranges;
        // Match against actual unrigged solid batches. An LLDrawInfo may
        // contain several faces, only one of which owns the back pointer.
        for (unsigned j=0;j<count && ranges.size()<4096;++j)
        {
            const auto n=result.getRenderMapSize(passes[j]);
            if (!n) continue;
            auto** draws=result.beginRenderMap(passes[j]);
            for (unsigned i=0;i<n && ranges.size()<4096;++i)
            {
                const auto* d=draws[(i+(tries/2)%n)%n];
                if (d && d->mCount && d->mVertexBuffer && !d->mAvatar && !d->mSkinInfo && d->mModelMatrix)
                    ranges.emplace(d->mVertexBuffer.get(),d);
            }
        }
        const auto v=glm::make_mat4(view),p=glm::make_mat4(projection);
        if (!ranges.empty())
        {
            for (auto& pair:inputs->units)
            {
                auto& unit=pair.second;
                if (unit.actorOwned || !unit.gate.accepts(id,gFrameCount)) continue;
                const auto initial=batch.faces.size();
                for (const auto& item:unit.members)
                    if (const auto* row=inputs->journal.ready(item.key)) member(item,*row,ranges,v,p,spans);
                if (batch.faces.size()!=initial) owners.push_back(pair.first);
                if (batch.faces.size()>=Batch::maxFaces) break;
            }
        }
        if (batch.faces.empty()) ++empty;
        if (due()) nominate(result,ranges);
    }

    // Check publication with a copy of the gate. The ordinary record
    // comparison must still observe every change and count it once.
    void seal(Serial id,records::FrameInputs* inputs=current())
    {
        if (batch.faces.empty()) return;
        if (inputs && inputs->display==id && batch.display==id && inputs->tick==gFrameCount)
        {
            records::FrameInputs check{inputs->journal};
            check.begin(id);
            for (const auto& key:owners)
            {
                auto unit=inputs->units.at(key);
                if (!check.seal(unit,id)) { ++late; return; }
            }
            sealed=true;
        }
        else ++late;
    }

    // Keep borrowed draw identities on the caller's stack. A failed
    // placement or a non-identical CPU bake disqualifies this submission.
    bool live(Serial id,LLCullResult& result,const unsigned* passes,unsigned count,unsigned cascade,
              unsigned width,unsigned height,const float* view,const float* projection,Spans& spans,
              records::FrameInputs* inputs=current())
    {
        reset();
        spans.clear();
        next=cascade;
        attempts=submitted=0;
        const auto bad=invalid, different=xyzDifferent;
        capture(id,result,passes,count,cascade,width,height,view,projection,inputs,&spans);
        if (spans.size()!=batch.faces.size() || bad!=invalid || different!=xyzDifferent) return false;
        seal(id,inputs);
        if (!sealed) return false;
        const auto keep=render::sun::planRanges(spans);
        size_t dst=0;
        for (auto src:keep)
        {
            if (dst!=src)
            {
                batch.faces[dst]=std::move(batch.faces[src]);
                spans[dst]=spans[src];
            }
            ++dst;
        }
        spans.resize(dst);
        batch.faces.resize(dst);
        return dst!=0;
    }

    // Signed out only. One merged LLDrawInfo, no face back pointers.
    // Trim the last index range and try to publish a stale display too.
    static bool mergedProbe(Serial id,LLVOVolume& object)
    {
        const auto* volume=object.getVolume();
        auto* d=object.mDrawable.get();
        if (!current() || !d || !d->getRegion() || !volume || volume->getNumVolumeFaces()!=6 ||
            d->getFaces().size()!=6) return false;
        const auto& faces=d->getFaces();
        U32 nv=0,ni=0;
        for (int i=0;i<6;++i)
        {
            const auto& src=volume->getVolumeFace(i);
            if (!valid(src) || !faces[i] || faces[i]->getVertexBuffer()) return false;
            nv+=(src.mNumVertices+3)&~3;
            ni+=src.mNumIndices;
        }
        LLPointer<LLVertexBuffer> vb=new LLVertexBuffer(LLVertexBuffer::MAP_VERTEX);
        LLStrider<LLVector4a> verticesOut;
        LLStrider<U16> indicesOut;
        if (nv>65535 || !vb->allocateBuffer(nv,ni)) return false;
        if (!vb->getVertexStrider(verticesOut) || !vb->getIndexStrider(indicesOut))
        {
            vb->unmapBuffer();
            return false;
        }
        LLMatrix4a bake(object.getRelativeXform());
        U32 base=0,first=0;
        for (int i=0;i<6;++i)
        {
            const auto& src=volume->getVolumeFace(i);
            auto* face=faces[i];
            face->setSize(src.mNumVertices,src.mNumIndices,true);
            face->setGeomIndex(U16(base));
            face->setIndicesIndex(S32(first));
            face->setVertexBuffer(vb.get());
            for (int k=0;k<src.mNumVertices;++k)
                bake.affineTransform(src.mPositions[k],verticesOut[base+k]);
            for (int k=0;k<src.mNumIndices;++k)
                indicesOut[first+k]=U16(base+src.mIndices[k]);
            base+=face->getGeomCount();
            first+=src.mNumIndices;
        }
        vb->unmapBuffer();
        LLPointer<LLDrawInfo> draw=new LLDrawInfo(0,U16(nv-1),ni,0,nullptr,vb.get());
        draw->mModelMatrix=&d->getRegion()->mRenderMatrix;
        LLCullResult cull;
        cull.clear();
        const unsigned pass=LLRenderPass::PASS_SIMPLE;
        cull.pushDrawInfo(pass,draw.get());
        if (auto* group=d->getSpatialGroup()) cull.pushVisibleGroup(group);
        records::FrameInputs inputs{current()->journal};
        inputs.begin(id);
        const glm::mat4 identity(1.f);
        SunCapture probe;
        auto take=[&] {
            probe.reset();
            probe.capture(id,cull,&pass,1,0,320,256,glm::value_ptr(identity),glm::value_ptr(identity),&inputs);
        };
        take();
        const bool missed=probe.empty==1 && probe.hints.size()==1;
        inputs.begin(++id);
        probe.beforeCull(id,&inputs);
        take();
        probe.seal(id,&inputs);
        const bool full=missed && probe.hinted==1 && probe.sealed && probe.batch.faces.size()==6 &&
            probe.indices==ni && probe.xyzChecked>0 && !probe.xyzDifferent;
        SunCapture candidate;
        Spans spans;
        auto transfer=[&] {
            return candidate.live(id,cull,&pass,1,0,320,256,glm::value_ptr(identity),
                                  glm::value_ptr(identity),spans,&inputs);
        };
        const bool complete=transfer() && spans.size()==6 && candidate.batch.faces.size()==6;
        draw->mCount-=3;
        const bool partial=!transfer() && spans.empty() && candidate.batch.faces.empty();
        draw->mCount+=3;
        draw->mCount-=faces.back()->getIndicesCount();
        const bool shorter=transfer() && spans.size()==5 && candidate.batch.faces.size()==5;
        LL_INFOS("Window") << "M5 live ranges complete=" << complete << " partial_rejected=" << partial
            << " trimmed=" << shorter << LL_ENDL;
        take();
        probe.seal(id+1,&inputs);
        const bool trimmed=probe.batch.faces.size()==5 && probe.indices==draw->mCount &&
            !probe.sealed && probe.late==1;
        for (auto* face:faces)
        {
            face->setVertexBuffer(nullptr);
            face->setGeomIndex(0);
            face->setIndicesIndex(0);
            face->setSize(0,0);
        }
        if (!full || !trimmed || !complete || !partial || !shorter || probe.batch.faces.empty()) return false;
        // A one-vertex discrepancy must survive the independent captures.
        auto& control=probe.batch.faces.front();
        if (control.key.face>=6) return false;
        const auto& src=volume->getVolumeFace(int(control.key.face));
        control.baked[0]+=.5f;
        SunCapture altered;
        const bool detected=altered.append(src,control.key,control.state.relative,control.state.clip,
            reinterpret_cast<const U8*>(control.baked.data()),src.mIndices,0) &&
            altered.xyzDifferent==1 && altered.batch.faces.front().baked==control.baked;
        LL_INFOS("Window") << "M5 merged sun full=" << full << " trimmed=" << trimmed
            << " selected=" << probe.batch.faces.size() << " skipped=" << probe.skipped
            << " invalid=" << probe.invalid << " detected=" << detected << LL_ENDL;
        return full && trimmed && !probe.invalid && !probe.skipped && detected;
    }

    // The signed-out probe feeds real decoded faces and a separately
    // transformed SSE reference through the exact same copy and draw path.
    void fixture(Serial display,LLVOVolume& object)
    {
        batch={display,0,320,256,{}};
        const auto* volume=object.getVolume();
        if (!volume || !mergedProbe(display,object)) return;
        const LLMatrix4 relative(LLQuaternion::DEFAULT,LLVector4(0.f,0.f,3576.f,1.f));
        LLMatrix4a bake(relative);
        Matrix matrix;
        std::memcpy(matrix.data(),relative.mMatrix,sizeof(matrix));
        const Matrix clip{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,-3576,1};
        for (int i=0;i<volume->getNumVolumeFaces();++i)
        {
            const auto& src=volume->getVolumeFace(i);
            if (!valid(src)) continue;
            std::vector<float> legacy(4*src.mNumVertices);
            for (int k=0;k<src.mNumVertices;++k)
            {
                LLVector4a p;
                bake.affineTransform(src.mPositions[k],p);
                std::copy_n(p.getF32ptr(),3,&legacy[4*k]);
            }
            if (!append(src,{{},0,U32(i)},matrix,clip,reinterpret_cast<const U8*>(legacy.data()),src.mIndices,0))
                ++invalid;
        }
        sealed=true;
    }
};
}
