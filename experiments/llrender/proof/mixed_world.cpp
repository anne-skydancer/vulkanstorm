// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gl46/mixed_queue.h"
#include <fstream>
#include <sstream>
#include <iostream>

using namespace render;
using namespace render::gl46;
using Index=scene::Index;
using V=scene::Vec3;
using Vertex=std::array<float,20>;
using Weights=std::array<float,4>;
using Pose=MixedQueue::Joints;
using namespace std::chrono;
static_assert(sizeof(Vertex)==MixedQueue::vertexBytes);
static void check(bool valid,int line)
{
    if (!valid) throw std::runtime_error("mixed world line "+std::to_string(line));
}
#define CHECK(...) check(bool((__VA_ARGS__)),__LINE__)

static std::string read(const std::string& path)
{
    std::ifstream input(path);
    CHECK(input);
    std::ostringstream s;
    s<<input.rdbuf();
    return s.str();
}

template<class T> void load(std::ifstream& in,T& a)
{
    in.read(reinterpret_cast<char*>(a.data()),std::streamsize(std::span(a).size_bytes()));
}
template<class T> struct Mesh
{
    std::vector<T> pts;
    std::vector<Index> ix;
    void readMesh(std::ifstream& in)
    {
        std::array<unsigned,2> counts;
        load(in,counts);
        CHECK(counts[0] && counts[0]<=2000000 && counts[1] && counts[1]<=6000000 && counts[1]%3==0);
        pts.resize(counts[0]); ix.resize(counts[1]);
        load(in,pts); load(in,ix);
        for (auto& v:pts) scene::check(v);
        for (auto i:ix) CHECK(i<pts.size());
    }
};
struct Geometry
{
    Handle vertices,indices;
    Index nv{},ni{};
    V low{},high{};
    void upload(std::ifstream& in,RasterQueue& mesh)
    {
        Mesh<Vertex> data;
        data.readMesh(in);
        nv=scene::index(data.pts.size());
        ni=scene::index(data.ix.size());
        for (int k=0;k<3;++k) low[k]=high[k]=data.pts[0][k];
        for (auto& v:data.pts) for (int k=0;k<3;++k)
        {
            low[k]=std::min(low[k],v[k]); high[k]=std::max(high[k],v[k]);
        }
        vertices=mesh.immutable(std::as_bytes(std::span(data.pts)));
        indices=mesh.immutable(std::as_bytes(std::span(data.ix)));
    }
    void release(Device& d)
    {
        d.retire(vertices); d.retire(indices);
    }
};

// One CPU pose for both reduced components. The same palette is consumed
// by the beauty vertex shader. No lamp or camera loop invokes this code.
static V pose(const Weights& v,const Pose& rows)
{
    V result;
    for (unsigned j=0;j<3;++j)
    {
        const auto dot=[&](auto& r) { return v[0]*r[0]+v[1]*r[1]+v[2]*r[2]+r[3]; };
        const float a=dot(rows[j]),b=dot(rows[j+3]);
        result[j]=a+(b-a)*v[3];
    }
    return result;
}
struct Reduced
{
    world::ProxyBuffer buffer;
    std::vector<V> points;
    std::vector<Index> indices;
    void publish(const world::World& source,const Pose& joints,const std::array<Mesh<Weights>,2>& recipe)
    {
        points.clear(); indices.clear();
        const auto& r=source->use;
        buffer={source,r.serial,{r.epoch,UINT64_MAX-r.serial*2},{r.epoch,UINT64_MAX-r.serial*2-1},0,{}};
        for (unsigned i=0;i<2;++i)
        {
            const auto first=scene::index(points.size());
            auto& part=buffer.parts.emplace_back();
            part.owner={7+i,1};
            for (const auto& v:recipe[i].pts)
            {
                const auto p=pose(v,joints);
                if (points.size()==first) part.low=part.high=p;
                for (int j=0;j<3;++j)
                {
                    part.low[j]=std::min(part.low[j],p[j]); part.high[j]=std::max(part.high[j],p[j]);
                }
                points.push_back(p);
            }
            part.range=world::append(indices,recipe[i].ix,int(first),scene::index(points.size()));
        }
        buffer.indexCount=scene::index(indices.size());
    }
};

enum Map : unsigned { Base=1,Cutout,Normal,Orm,Gloss,Emit,Cookie,Lobe };
static constexpr texture::Space raw=texture::Space::linear;
static texture::Request stage(texture::Stream& stream,unsigned slot,unsigned rev)
{
    constexpr unsigned size=32;
    const texture::Request request{{slot,1},rev,size,size,0,1,raw};
    using Pixel=std::array<unsigned char,4>;
    std::array<Pixel,size*size> bytes{};
    for (unsigned y=0;y<size;++y) for (unsigned x=0;x<size;++x)
    {
        auto& p=bytes[x+y*size];
        const bool alt=bool((x/4+y/4)%2);
        switch (slot)
        {
        case Base: p=alt?Pixel{218,188,153,255}:Pixel{167,145,128,255}; break;
        case Cutout: p={158,204,135,static_cast<unsigned char>(alt==(rev==1)?255:0)}; break;
        case Normal: p=alt?Pixel{144,119,252,174}:Pixel{120,139,254,208}; break;
        case Orm: p=rev==1?Pixel{211,187,94,255}:Pixel{169,117,181,255}; break;
        case Gloss: p={119,161,188,77}; break;
        case Emit: p=rev==1?Pixel{63,51,60,255}:Pixel{215,90,155,255}; break;
        case Cookie: p=alt==(rev==1)?Pixel{240,152,125,255}:Pixel{127,205,225,172}; break;
        case Lobe:
            p.fill(static_cast<unsigned char>(255*std::pow((x+.5)/size,1+y*.75)));
            break;
        default: throw std::invalid_argument("image slot");
        }
    }
    CHECK(stream.request(request) && stream.accept(request,0,4*size,
          {reinterpret_cast<const std::uint8_t*>(bytes.data()),sizeof(bytes)}));
    return request;
}

struct Fixture
{
    scene::Builder builder;
    scene::Input s;
    std::array<Geometry,8> meshes{};
    Pose joints{};
    std::array<Mesh<Weights>,2> reduced;
    unsigned current=scene::none;
    Fixture(std::ifstream& in,RasterQueue& mesh)
    {
        std::array<unsigned,2> header;
        load(in,header);
        CHECK(header[0]==0x4d495831 && header[1]==6);
        for (unsigned i=0;i<6;++i) meshes[i].upload(in,mesh);
        s.width=256; s.height=192; s.world=true;
        s.views={{1,{},false,false,true,{1}},{2,{},false,false,true,{1}}};
        s.objects.resize(10);
        for (unsigned i=0;i<s.objects.size();++i)
        {
            auto& o=s.objects[i];
            o.key={1+i,1}; o.enabled=true; o.type=1;
            if (i>=8)
            {
                const auto colour=i==8?V{3.5f,2.1f,1.3f}:V{1.7f,3.8f,4.6f};
                o.lamp=scene::Lamp{i==9,true,true,colour,{},11,.14f,i==9?unsigned(Cookie):0u};
                continue;
            }
            o.avatar=i==6; o.attached=o.rigged=i==7;
            o.unknownBounds=i>=6;
            if (o.avatar) o.joints={{0,-1,{}},{1,0,{}}};
            if (o.rigged) o.skeleton={7,1};
            auto& m=o.surfaces.emplace_back();
            m.family=(i==1 || i==5 || i==7)?scene::Family::material:scene::Family::pbr;
            m.texture=i==3?Cutout:Base;
            m.coverage=i==3?scene::Coverage::mask:(i==4 || i==5)?scene::Coverage::blend:scene::Coverage::solid;
            m.cutoff=.5f; m.roughness=.69f; m.metallic=.55f; m.emissive={.11f,.07f,.05f};
            m.base={.89f,.92f,.98f,1};
            if (i==4) m.base={.16f,.67f,1,.42f};
            if (i==5) m.base={.88f,.31f,.18f,.35f};
        }
    }
    void update(std::ifstream& in,Device& d,RasterQueue& mesh,unsigned step)
    {
        constexpr unsigned sequence[]={0,1,1,1,1,1,2,2,2,3,4,5,5,5,5,5};
        if (sequence[step]!=current)
        {
            load(in,joints);
            for (auto& j:joints) scene::check(j);
            for (unsigned j=6;j<8;++j)
            {
                if (current!=scene::none) meshes[j].release(d);
                meshes[j].upload(in,mesh);
            }
            for (auto& part:reduced) part.readMesh(in);
            current=sequence[step];
        }
        for (unsigned j=0;j<8;++j)
        {
            auto& o=s.objects[j];
            o.low=meshes[j].low; o.high=meshes[j].high;
            auto& m=o.surfaces[0];
            m.vertices=meshes[j].nv; m.indices=meshes[j].ni;
        }
        for (int k=0;k<3;++k)
        {
            s.objects[6].joints[0].local.position[k]=joints[k][3];
            s.objects[6].joints[1].local.position[k]=joints[k+3][3]-joints[k][3];
        }
        const float half=.5f*std::atan2(joints[4][0],joints[3][0]);
        s.objects[6].joints[1].local.rotation={0,0,std::sin(half),std::cos(half)};
        s.views[0].eye={step?.12f:0.f,0,4.5f};
        s.views[1].eye={step?-.12f:0.f,0,-4.5f};
        s.objects[8].transform.position={step<5?1.95f:1.55f,1.63f,2.25f};
        s.objects[9].transform.position={-.82f,1.05f,-2.62f};
        if (!s.tick) { ++s.tick; mixed::publish(builder,s); }
        ++s.tick;
    }

    mixed::Submission freeze(Receipt r,texture::Stream& stream,unsigned step)
    {
        auto packet=mixed::publish(builder,s);
        auto frame=packet.frame;
        CHECK(frame->poses.size()==1 && frame->draws.size()==8 && frame->fixed.size()==6 && frame->moving.size()==2);
        std::array<world::Asset,8> assets;
        auto& maps=packet.maps;
        for (unsigned i=0;i<8;++i)
        {
            const auto& g=meshes[i];
            const auto& o=s.objects[i];
            const auto& m=o.surfaces[0];
            assets[i]={o.key,{m.texture,1},0,g.vertices,g.indices,{0,g.ni},g.ni,1,raw};
            auto& desc=maps[i];
            if (i!=1) desc.normal={Normal,1};
            const bool pbr=m.family==scene::Family::pbr;
            desc.packed={pbr?Orm:Gloss,1};
            if (pbr && i!=3) desc.emissive={Emit,1};
            desc.specular={.35f,.32f,.31f,.5f};
            desc.environment=.4f;
        }
        std::array<world::Consumer,2> views{};
        std::array<std::array<unsigned,8>,2> ranks{};
        for (unsigned j=0;j<views.size();++j)
        {
            auto& v=views[j];
            auto& order=ranks[j];
            // Far to near at each eye. The swapped control must change
            // only the intersecting translucent pixels.
            order[4]=j==unsigned(step==14);
            order[5]=1-order[4];
            v.camera={j,{},j?world::Plane{0,0,1,4.5}:world::Plane{0,0,-1,4.5},{0,1,0,10},false,order};
            v.lights.id=10+j; v.lights.sceneView=j;
            for (unsigned i=8;i<10;++i)
            {
                light_work::Shadow a{};
                a.policy=1; a.pose=r.serial;
                auto& p=a.projection;
                p.nearDepth=.05; p.farDepth=12;
                p.margin=.0001;
                for (int k=0;k<3;++k) p.apex[k]=s.objects[i].transform.position[k];
                if (i==9) { p.forward={0,0,1}; p.right={-1,0,0}; p.tanX=p.tanY=.98; }
                for (unsigned k=0;k<6;++k) a.stamps[k]={1,6*i+k,1,0};
                v.lights.ordered.push_back({i,a});
            }
        }
        const std::array cookies={world::Cookie{s.objects[9].key,{Cookie,1},raw}};
        auto result=mixed::prepare(frame,r,stream,assets,maps,views,cookies);
        CHECK(result && result->family.lights.compositeParts==scene::List{6,7});
        for (const auto& v:result->family.views)
            CHECK(v.solid.draws.size()==6 && v.afterWater.draws.size()==2);
        return std::move(result.value());
    }
};

static void run(const char* file,bool shared,bool coherent)
{
    std::ifstream in(file,std::ios::binary);
    in.exceptions(std::ios::failbit|std::ios::badbit);
    std::ofstream out(shared?"shared.raw":"direct.raw",std::ios::binary);
    out.exceptions(std::ios::failbit|std::ios::badbit);
    Context gl;
    std::cout<<glGetString(GL_RENDERER)<<'\n'<<glGetString(GL_VERSION)<<'\n';
    Device d(gl,512ull<<20,1<<18,coherent);
    constexpr auto initialBytes=3*(1<<18);
    constexpr auto targetBytes=MixedQueue::imageBytes(256,192);
    static_assert(targetBytes==(50ull<<20));
    try
    {
        MixedQueue oversized(d,gl,2048,2048,MixedQueue::Mode::shared);
        CHECK(false);
    }
    catch (const std::length_error&) { CHECK(d.counters().committed==initialBytes); }
    {
        RasterQueue mesh(d);
        MixedQueue queue(d,gl,256,192,shared?MixedQueue::Mode::shared:MixedQueue::Mode::independent);
        const auto program=[&](std::string vs,std::string fs) {
            return d.program(read(vs+".vert"),read(fs+".frag"),[](GLuint){});
        };
        MixedQueue::Programs programs{program("fixedVertex","fixedMask"),program("mixedVertex","mixedGeometry"),
                                      program("screenVertex","mixedLighting"),program("mixedVertex","mixedBlend")};
        Fixture room(in,mesh);
        texture::Stream textures(d.identity(),64*1024);
        std::vector<texture::Request> initial;
        for (unsigned j=1;j<=Lobe;++j) initial.push_back(stage(textures,j,1));
        const auto rejected=[&](auto attempt) {
            const auto before=d.nextReceipt();
            try { attempt(); CHECK(false); }
            catch (const std::invalid_argument&) { CHECK(d.nextReceipt().serial==before.serial); }
        };
        rejected([&]{queue.upload(textures,{});});
        rejected([&]{queue.upload(textures,std::array{initial.front(),initial.front()});});
        const auto complete=[&](Receipt r) {
            d.wait(r);
            for (auto h:textures.complete(r)) d.retire(h);
        };
        complete(queue.upload(textures,initial));
        // The control sequence inspects each output. The timed sequence
        // translates the final mesh through the same room and submits both
        // views without a readback, query drain or forced wait per display.
        constexpr unsigned controls=16, timed=80;
        std::array<GLuint,2*(controls+timed)> queries{};
        gl.GenQueries(GLsizei(queries.size()),queries.data());
        struct Sample
        {
            MixedQueue::Count work;
            nanoseconds prepare{},submit{};
            std::uint64_t waits{};
        };
        std::array<Sample,controls+timed> samples{};
        Pose finalPose{};
        Reduced reduced;
        for (unsigned frame=0;frame<samples.size();++frame)
        {
            const bool diagnostic=frame<controls;
            const unsigned step=diagnostic?frame:11;
            if (!diagnostic)
            {
                room.joints=finalPose;
                const float shift=.16f*std::sin(.19f*float(frame-controls+1));
                for (unsigned k:{0u,3u}) room.joints[k][3]+=shift;
            }
            room.update(in,d,mesh,step);
            if (frame==controls-1) finalPose=room.joints;
            const unsigned change=step==2?Orm:step==3?Cutout:step==6?Emit:step==7?Cookie:0u;
            if (change) queue.upload(textures,std::array{stage(textures,change,2)});
            const auto r=d.nextReceipt();
            const auto waits=d.counters().waits;
            const auto begin=steady_clock::now();
            auto work=room.freeze(r,textures,step);
            reduced.publish(work.family.source,room.joints,room.reduced);
            const auto prepared=steady_clock::now();
            if (!frame)
            {
                const auto attempt=[&](mixed::Submission invalid) {
                    rejected([&]{queue.execute(invalid,reduced.buffer,reduced.points,reduced.indices,
                            room.joints,programs,textures.lookup({Lobe,1})->image,{});});
                };
                attempt({});
                auto missing=work;
                missing.family.cookies.clear();
                attempt(std::move(missing));
                auto repeated=work;
                repeated.family.lights.fixed.front()=repeated.family.lights.fixed.back();
                attempt(std::move(repeated));
            }
            if (diagnostic && step%2==unsigned(shared))
            {
                gl.ClipControl(GL_UPPER_LEFT,GL_ZERO_TO_ONE);
                glDepthFunc(GL_NEVER); glColorMask(0,0,0,0);
                glEnable(GL_SCISSOR_TEST); glScissor(0,0,0,0);
                glEnable(GL_RASTERIZER_DISCARD); glEnable(GL_BLEND);
                glFrontFace(GL_CW); glBlendFunc(GL_ZERO,GL_ZERO);
                glPixelStorei(GL_PACK_SWAP_BYTES,1);
            }
            auto stats=queue.execute(work,reduced.buffer,reduced.points,reduced.indices,room.joints,
                programs,textures.lookup({Lobe,1})->image,{step!=13,step!=12,step!=15},
                {queries[2*frame],queries[2*frame+1]});
            const auto end=steady_clock::now();
            samples[frame]={stats,duration_cast<nanoseconds>(prepared-begin),
                            duration_cast<nanoseconds>(end-prepared),d.counters().waits-waits};
            if (diagnostic || frame+1==samples.size())
            {
                if (!diagnostic) out.open(shared?"shared.last":"direct.last",std::ios::binary);
                queue.inspect([&](auto a){out.write(reinterpret_cast<const char*>(a.data()),std::streamsize(a.size_bytes()));});
                complete(r);
                if (frame==controls-1 || !diagnostic) out.close();
            }
        }
        for (unsigned frame=0;frame<samples.size();++frame)
        {
            const auto& sample=samples[frame];
            const auto& stats=sample.work;
            GLuint64 a=0,b=0;
            gl.GetQueryObjectui64v(queries[2*frame],GL_QUERY_RESULT,&a);
            gl.GetQueryObjectui64v(queries[2*frame+1],GL_QUERY_RESULT,&b);
            CHECK(b>a && stats.poseUploads==1);
            std::cout<<frame<<' '<<stats.fixedFaces<<' '<<stats.fixedDraws<<' '<<stats.movingLamps<<' '
                     <<stats.movingFaces<<' '<<stats.poseUploads<<' '<<stats.surfaces<<' '
                     <<sample.prepare.count()<<' '<<sample.submit.count()<<' '<<(b-a)<<' '<<sample.waits<<'\n';
        }
        gl.DeleteQueries(GLsizei(queries.size()),queries.data());
        for (auto& geo:room.meshes) geo.release(d);
        for (unsigned i=1;i<=Lobe;++i) CHECK(textures.evict({i,1}));
        complete({d.identity(),d.completed()});
        CHECK(!textures.bytes());
        for (auto h:{programs.fixed,programs.geometry,programs.light,programs.blend}) d.retire(h);
        CHECK(d.counters().committed==initialBytes+targetBytes);
    }
    CHECK(d.counters().committed==initialBytes);
    d.close();
    CHECK(!gl.errors && glGetError()==GL_NO_ERROR);
}
int main(int argc,char** argv)
try
{
    CHECK(argc==4 && (std::string(argv[2])=="shared" || std::string(argv[2])=="direct") &&
          (std::string(argv[3])=="coherent" || std::string(argv[3])=="flush"));
    run(argv[1],std::string(argv[2])=="shared",std::string(argv[3])=="coherent");
    return 0;
}
catch (const std::exception& e) {std::cerr<<e.what()<<'\n'; return 1;}
