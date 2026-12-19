// SPDX-License-Identifier: GPL-3.0-or-later
#include "mixed_fixture.h"
#include "../gl46/lamp_queue.h"

using Shape=std::array<double,2>;
static std::vector<Shape> readShapes(const char* path)
{
    std::ifstream in(path);
    unsigned n=0;
    CHECK(in>>n && n>=8 && n<=320);
    std::vector<Shape> shapes(n);
    for (auto& s:shapes)
    {
        CHECK(in>>s[0]>>s[1]);
        CHECK((s[0]>0 && s[1]>0) || (s[0]==0 && s[1]==0));
    }
    return shapes;
}

// The private layout supplies ordered apertures only. Give all lamps
// controlled overlapping footprints in the same room as the public route.
static std::vector<light_work::Request> arrange(Fixture& room,std::span<const Shape> shapes,
                                               unsigned step,Receipt r)
{
    auto& objects=room.s.objects;
    objects.resize(8+shapes.size());
    std::vector<light_work::Request> requests;
    const auto rotating=std::ranges::find_if(shapes,[](const auto& xy){return std::min(xy[0],xy[1])>1.05;});
    CHECK(rotating!=shapes.end());
    const auto selected=unsigned(rotating-shapes.begin());
    for (unsigned j=0;j<shapes.size();++j)
    {
        const Index i=j+8;
        auto& o=objects[i];
        o.enabled=true; o.type=1; o.key={1+i,1};
        const bool spot=shapes[j][0]!=0;
        const float side=j%2 ? -1.f : 1.f;
        const float x=-1.85f+.39f*(j%11);
        const float y=.22f+.34f*(j%5);
        o.transform.position={x,y,side*(2.1f+.15f*(j%9))};
        const float power=4.f/std::sqrt(float(shapes.size()));
        V colour{(.6f+.1f*(j%5))*power,(.3f+.085f*(j%6))*power,(.4f+.08f*(j%7))*power};
        // Give the first rotating projector a different image mid-sequence.
        const unsigned slide=j==selected && step>=4?Base:Cookie;
        o.lamp=scene::Lamp{spot,true,true,colour,{},11,.14f,spot?slide:0u};
        light_work::Shadow a{};
        a.policy=1; a.pose=r.serial;
        for (unsigned k=0;k<6;++k) a.stamps[k]={1,6*i+k,1,0};
        auto& p=a.projection;
        p.nearDepth=.05; p.farDepth=12; p.margin=.0001;
        for (int k=0;k<3;++k) p.apex[k]=o.transform.position[k];
        if (spot)
        {
            // Angles vary through a cube boundary. Stamps deliberately
            // stay fixed so ShadowHistory has to notice the rotation.
            const double yaw=.094*(j%7)+(j==selected && step>=3?.62:0.);
            const double roll=.33*(j%4);
            const double c=std::cos(yaw),s=std::sin(yaw),u=std::cos(roll),v=std::sin(roll);
            p.forward={s,0,-side*c};
            p.right={side*c*u,v,s*u};
            p.up={-side*c*v,u,-s*v};
            p.tanX=shapes[j][0]; p.tanY=shapes[j][1];
        }
        requests.push_back({i,a});
    }
    if (step==6) std::reverse(requests.begin(),requests.end());
    if (step==7) requests.clear();
    return requests;
}

static void run(const char* path,const std::string& route,unsigned capacity,unsigned batch,
                bool coherent,unsigned frames)
{
    const auto shapes=readShapes(path);
    const bool original=route=="original",direct=route=="direct";
    const bool retry=route=="retry";
    CHECK((direct || original || retry || route=="shared") && frames<=128 && frames>0 &&
          (original?(capacity==0 && frames==1):(capacity>0 && capacity<=320)));
    std::ifstream in("mesh.bin",std::ios::binary);
    in.exceptions(std::ios::failbit|std::ios::badbit);
    std::ofstream out("frame.raw",std::ios::binary);
    out.exceptions(std::ios::failbit|std::ios::badbit);
    Context gl;
    std::cout<<glGetString(GL_RENDERER)<<'\n'<<glGetString(GL_VERSION)<<'\n';
    const unsigned ring=retry?64u<<10:4u<<20;
    Device d(gl,3ull<<30,ring,coherent);
    {
        RasterQueue mesh(d);
        MixedQueue queue(d,gl,256,192,direct || original?MixedQueue::Mode::independent:
                                                       MixedQueue::Mode::shared,capacity);
        CHECK(d.counters().committed==3*ring+MixedQueue::imageBytes(256,192,capacity));
        const auto program=[&](std::string vs,std::string fs) {
            return d.program(read(vs+".vert"),read(fs+".frag"),[](GLuint){});
        };
        MixedQueue::Programs programs{program("fixedVertex","fixedMask"),program("mixedVertex","mixedGeometry"),
            program("screenVertex",original?"mixedLighting":"packetLight"),
            program("mixedVertex",original?"mixedBlend":"packetGlass")};
        const auto add=original?Handle{}:program("screenVertex","packetAdd");
        Fixture room(in,mesh);
        texture::Stream textures(d.identity(),64*1024);
        std::vector<texture::Request> initial;
        for (unsigned j=1;j<=Lobe;++j) initial.push_back(stage(textures,j,1));
        const auto complete=[&](Receipt r) {
            d.wait(r);
            for (auto h:textures.complete(r)) d.retire(h);
        };
        complete(queue.upload(textures,initial));
        std::vector<GLuint> queries(2*frames);
        gl.GenQueries(GLsizei(queries.size()),queries.data());
        struct Sample
        {
            unsigned n,faces;
            MixedQueue::Count work;
            nanoseconds cpu;
        };
        Reduced reduced;
        std::vector<Sample> samples;
        Pose base{};
        for (unsigned step=0;step<frames;++step)
        {
            // Keep the two original lamps for the first display. Reuse
            // the first pose for one more tick, then change the pose.
            if (step>=16)
            {
                room.joints=base;
                for (unsigned k:{0u,3u}) room.joints[k][3]+=.12f*std::sin(.22f*float(step));
            }
            constexpr unsigned poses[]={6,9,10,11};
            const unsigned poseStep=step<2?0:step<12?1:poses[std::min(step-12,3u)];
            room.update(in,d,mesh,poseStep);
            // The original two-lamp control starts at x=0. Hold both
            // cameras still for every comparison within the new layout.
            if (step==1) { room.s.views[0].eye[0]=.12f; room.s.views[1].eye[0]=-.12f; }
            if (step==15) base=room.joints;
            if (step==4) queue.upload(textures,std::array{stage(textures,Cutout,2)});
            const auto r=d.nextReceipt();
            std::vector<light_work::Request> requests;
            if (step) requests=arrange(room,shapes,step,r);
            const unsigned n=step?scene::index(requests.size()):2;
            auto begin=steady_clock::now();
            auto work=room.freeze(r,textures,step==11?14:0,step?&requests:nullptr);
            unsigned faces=0;
            for (auto& light:work.family.lights.fixed) faces+=std::popcount(light.demand.faces);
            reduced.publish(work.family.source,room.joints,room.reduced);
            const auto lut=textures.lookup({Lobe,1})->image;
            const DrawTimers timers{queries[2*step],queries[2*step+1]};
            const MixedQueue::Options options{step!=10,step!=9,true};
            if (!original && step==1)
            {
                auto invalid=work;
                std::reverse(invalid.family.lights.views[1].ordered.begin(),invalid.family.lights.views[1].ordered.end());
                try
                {
                    queue.executePackets(invalid,reduced.buffer,reduced.points,reduced.indices,room.joints,
                                         programs,add,lut,options,batch);
                    CHECK(false);
                }
                catch (const std::invalid_argument&) { CHECK(r.serial==d.nextReceipt().serial); }
                if (retry)
                {
                    // The single-light route runs out of uniform storage.
                    // Retry the same frozen work with eight lamps per block.
                    const auto prior=work.family.lights.fixed.front().demand.stamps;
                    try
                    {
                        queue.executePackets(work,reduced.buffer,reduced.points,reduced.indices,room.joints,
                                             programs,add,lut,options,1);
                        CHECK(false);
                    }
                    catch (const std::length_error&)
                    {
                        CHECK(d.nextReceipt().serial==r.serial &&
                              work.family.lights.fixed.front().demand.stamps==prior);
                    }
                }
            }
            const auto stats=original?
                queue.execute(work,reduced.buffer,reduced.points,reduced.indices,room.joints,programs,lut,options,timers):
                queue.executePackets(work,reduced.buffer,reduced.points,reduced.indices,room.joints,
                                     programs,add,lut,options,batch,timers);
            const auto cpu=duration_cast<nanoseconds>(steady_clock::now()-begin);
            CHECK(stats.poseUploads==unsigned(n>0));
            if (!original)
            {
                CHECK(stats.movingLamps==(direct?2:1)*n && stats.lampReads==2*n);
                CHECK(!direct || stats.fixedFaces==2*faces);
                if (!direct && capacity>=shapes.size())
                {
                    CHECK(stats.aliases==0);
                    if (step==2 || step==4 || step==6 || step>=9) CHECK(stats.fixedFaces==0);
                    if (step==3) CHECK(stats.fixedFaces==5);
                    if (step==8) CHECK(stats.fixedFaces==faces);
                }
            }
            samples.push_back({n,faces,stats,cpu});
            if (step<16 || step==frames-1)
            {
                // Compact diagnostic readback. The last two private packet
                // intermediates are reused within a display.
                unsigned channel=0;
                queue.inspect([&](auto a) {
                    unsigned k=channel++%9;
                    if (k==3 || k==4 || k==5 || k==(original?6u:8u))
                        out.write(reinterpret_cast<const char*>(a.data()),std::streamsize(a.size_bytes()));
                });
                complete(r);
            }
        }
        out.close();
        for (unsigned step=0;step<frames;++step)
        {
            GLuint64 a=0,b=0;
            gl.GetQueryObjectui64v(queries[2*step],GL_QUERY_RESULT,&a);
            gl.GetQueryObjectui64v(queries[2*step+1],GL_QUERY_RESULT,&b);
            CHECK(b>a);
            const auto& row=samples[step];
            const auto& v=row.work;
            std::cout<<step<<' '<<row.n<<' '<<row.faces<<' '<<v.fixedFaces<<' '<<v.fixedDraws<<' '
                     <<v.movingLamps<<' '<<v.movingFaces<<' '<<v.poseUploads<<' '<<v.surfaces<<' '
                     <<v.packets<<' '<<v.lampReads<<' '<<v.aliases<<' '<<row.cpu.count()<<' '<<(b-a)<<'\n';
        }
        gl.DeleteQueries(GLsizei(queries.size()),queries.data());
        for (auto& g:room.meshes) g.release(d);
        for (unsigned i=1;i<=Lobe;++i) CHECK(textures.evict({i,1}));
        complete({d.identity(),d.completed()});
        CHECK(!textures.bytes());
        for (auto h:{programs.fixed,programs.geometry,programs.light,programs.blend}) d.retire(h);
        if (!original) d.retire(add);
    }
    CHECK(d.counters().committed==3*ring);
    d.close();
    CHECK(!gl.errors && glGetError()==GL_NO_ERROR);
}

int main(int argc,char** argv)
try
{
    CHECK(argc==7 && (std::string(argv[5])=="coherent" || std::string(argv[5])=="flush"));
    run(argv[1],argv[2],unsigned(std::stoul(argv[3])),unsigned(std::stoul(argv[4])),
        std::string(argv[5])=="coherent",unsigned(std::stoul(argv[6])));
    return 0;
}
catch (const std::exception& e) {std::cerr<<e.what()<<'\n'; return 1;}
