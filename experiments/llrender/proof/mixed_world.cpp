// SPDX-License-Identifier: GPL-3.0-or-later
#include "mixed_fixture.h"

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
