// SPDX-License-Identifier: GPL-3.0-or-later
// Native indexed replay over an immutable scene packet. Bind the same
// G-buffer and shadow caster stream to the two pinned fragment controls.
#include "../gl46/context_win32.h"
#include "../gl46/raster.h"
#include "../core/presentation.h"
#include "../core/lamp_plan.h"
#include "world_depth.h"
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

using namespace render;
using namespace render::gl46;
using Draw=RasterPass::Draw;
using Vec=std::array<float,4>;
using Scene=std::array<Vec,18>;
using Light=std::array<Vec,46>;
static_assert(sizeof(Draw)==8 && sizeof(Scene)==288 && sizeof(Light)==736);

static void insist(bool condition,const char* why)
{
    if (!condition) throw std::runtime_error(why);
}
static std::string read(const std::string& path)
{
    std::ifstream in(path);
    insist(bool(in),path.c_str());
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

static void bindPoint(Api& gl, GLuint p, const Light& b)
{
    const char* names[]={"diffuseRect","specularRect","normalMap","depthMap","lightFunc"};
    const auto loc=[&](const char* key){return gl.GetUniformLocation(p,key);};
    for (GLint i=0;i<5;++i)
    {
        insist(loc(names[i])>=0,"inactive point sampler");
        gl.ProgramUniform1i(p,loc(names[i]),i);
    }
    gl.ProgramUniformMatrix4fv(p,loc("inv_proj"),1,GL_TRUE,b[0].data());
    gl.ProgramUniform3fv(p,loc("center"),1,b[8].data());
    gl.ProgramUniform3fv(p,loc("color"),1,b[24].data());
    gl.ProgramUniform1f(p,loc("size"),b[8][3]);
    gl.ProgramUniform1f(p,loc("falloff"),b[24][3]);
    gl.ProgramUniform1i(p,loc("classic_mode"),0);
    gl.ProgramUniform2fv(p,loc("screen_res"),1,&b[44][1]);
}

static constexpr std::array<Vec,4> identity={Vec{1,0,0,0},Vec{0,1,0,0},Vec{0,0,1,0},Vec{0,0,0,1}};
static void matrix(Api& gl,GLuint p,const char* name,const Vec* rows)
{
    const GLint loc=gl.GetUniformLocation(p,name);
    insist(loc>=0,name);
    gl.ProgramUniformMatrix4fv(p,loc,1,GL_TRUE,rows->data());
}

static void bindPick(Api& gl,GLuint p,const Scene& b)
{
    matrix(gl,p,"projection_matrix",b.data());
    matrix(gl,p,"texture_matrix0",identity.data());
    matrix(gl,p,"modelview_matrix",identity.data());
    std::array<Vec,9> palette;
    for (unsigned j=0;j<9;++j)
    {
        const Vec* m=j<6?b.data()+8+(j/3)*3:identity.data();
        palette[j]={m[0][j%3],m[1][j%3],m[2][j%3],m[j%3][3]};
    }
    const GLint location=gl.GetUniformLocation(p,"matrixPalette[0]");
    insist(location>=0,"missing reference palette");
    gl.ProgramUniformMatrix3x4fv(p,location,3,GL_FALSE,palette.front().data());
    gl.ProgramUniform1i(p,gl.GetUniformLocation(p,"diffuseMap"),0);
    gl.ProgramUniform1f(p,gl.GetUniformLocation(p,"minimum_alpha"),b[16][1]);
}

static void poison(Api& gl)
{
    gl.ClipControl(GL_UPPER_LEFT,GL_ZERO_TO_ONE);
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_NEVER);
    glColorMask(0,0,0,0);
    glEnable(GL_SCISSOR_TEST); glScissor(0,0,0,0);
    glEnable(GL_RASTERIZER_DISCARD);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ZERO,GL_ZERO);
    gl.BlendEquation(GL_FUNC_REVERSE_SUBTRACT);
    glPixelStorei(GL_PACK_SWAP_BYTES,1);
}

// Use the last frame's directional geometry as a control with identical
// starting depths in three independently addressable physical faces.
static void checkRetention(Device& d,RasterQueue& queue,RasterQueue::Table table,
                           RasterPass shadow,Handle inspect,unsigned width)
{
    namespace l=render::lamps;
    l::Cache cache;
    l::Demand request{{1,1},7,0};
    request.stamps.fill({1,1,1,0});
    shadow.timers={};
    insist(shadow.draws.size()==4,"expected shadow-only blocker");
    const std::array<std::string,3> faces={"front","left","right"};
    for (auto& name:faces) table[name]=d.image({width,width,Format::depth32f,true});
    const std::array taps={table["check"]=d.image({width,width,Format::rgba32f,true})};
    const std::array<std::string,1> roots={"inspect"};
    std::vector<float> baseline,previous;
    unsigned changed=0;
    for (unsigned tick=1;tick<=4;++tick)
    {
        if (tick==2 || tick==3) ++request.stamps[1].opaque;
        const auto frame=cache.begin(tick,d.identity(),1,std::span(&request,1));
        const auto mask=frame.lights()[0].redraw;
        insist(mask==((tick==1 || tick==4)?7u:2u),"wrong face set");
        std::vector<Version> imports={{"vertices",Write::buffer},{"indices",Write::buffer},
                                      {"atlas",Write::texture}};
        std::vector<Pass> passes;
        std::vector<RasterPass> commands;
        std::vector<Input> reads;
        for (unsigned j=0;j<3;++j)
        {
            reads.push_back({faces[j],Access::sample});
            if (!(mask&(1u<<j)))
            {
                imports.push_back({faces[j],Write::texture});
                continue;
            }
            passes.push_back({faces[j],{{"vertices",Access::vertex},{"indices",Access::index},
                                        {"atlas",Access::sample}},{{faces[j],Write::depth}}});
            commands.push_back(shadow);
            if (tick==2) commands.back().draws.pop_back();
        }
        passes.push_back({"inspect",reads,{{"check",Write::color}}});
        auto& consumer=commands.emplace_back();
        consumer.program=inspect;
        consumer.constants=shadow.constants;
        const auto packs=queue.execute(passes,compile(passes,imports,roots),table,commands,taps);
        const auto pack=packs.at(0).ticket;
        d.wait(pack.completion);
        std::vector<float> image(std::size_t(width)*width*4);
        insist(d.consume(pack,image),"retention readback");
        // Simulate a rejected completion even though the in-place
        // contents have changed. Only this diagnostic can inspect them.
        const std::array completed={tick==3?0u:mask};
        insist(cache.finish(frame,completed).empty()==(tick==3),"partial light exposed");
        if (tick==1) baseline=image;
        for (std::size_t i=0;i<image.size();i+=4)
        {
            insist(image[i]==baseline[i] && image[i+2]==baseline[i],"retained face altered");
            if (tick==2) changed+=image[i+1]!=baseline[i];
            else insist(image[i+1]==baseline[i],"failure or retry depth mismatch");
        }
        if (tick==3) insist(image!=previous,"failure did not overwrite old depth");
        previous.swap(image);
    }
    for (auto& name:faces) d.retire(table.at(name));
    d.retire(taps.front());
    std::cout << changed << '\n';
}

static void run(bool coherent,bool compiled,bool pressure)
{
    std::ifstream file("scene.bin",std::ios::binary);
    std::ofstream out("scene.raw",std::ios::binary);
    file.exceptions(std::ios::failbit|std::ios::badbit);
    out.exceptions(std::ios::failbit|std::ios::badbit);
    const auto load=[&](auto& value) {
        file.read(reinterpret_cast<char*>(value.data()),std::streamsize(std::span(value).size_bytes()));
    };
    std::array<unsigned,8> header;
    load(header);
    const auto [magic,w,h,sun,nv,ni,count,lists]=header;
    insist(magic==0x4d335331 && w>=160 && w<=1024 && h>=64 && h<=1024 && sun>0 && sun<=2048 &&
           nv && ni && nv<1'000'000 && ni<4'000'000 && lists==6 && count && count<=512,"bad scene header");
    std::array<Draw,6> draw;
    load(draw);
    std::vector<std::array<float,16>> vertices(nv);
    std::vector<unsigned> indices(ni);
    load(vertices);
    load(indices);
    for (auto v:vertices) for (float x:v) insist(std::isfinite(x),"nonfinite vertex");
    for (auto i:indices) insist(i<nv,"index outside vertex range");
    std::optional<world_fixture::Producer> producer;
    if (compiled) producer.emplace(draw,vertices,indices);
    Context gl;
    std::cout << glGetString(GL_RENDERER) << '\n' << glGetString(GL_VERSION) << '\n';
    Device d(gl,512ull<<20,65536,coherent);
    {
        RasterQueue queue(d);
        RasterQueue::Table table;
        std::unordered_map<std::string,Handle> programs;
        table["vertices"]=queue.immutable(std::as_bytes(std::span(vertices)));
        table["indices"]=queue.immutable(std::as_bytes(std::span(indices)));
        // Feed the reference object-skin function actual packed joint IDs
        // and fractional weights. A third, identity joint holds room space.
        auto packed=vertices;
        for (auto& v:packed)
        {
            const bool rigged=v[7]!=0;
            v[4]=rigged?(1-v[3])*.5f:2.5f;
            v[5]=rigged?1+v[3]*.5f:0;
            v[6]=v[7]=0;
        }
        table["packed"]=queue.immutable(std::as_bytes(std::span(packed)));
        // Independent quad in source pixels for Firestorm uiV and uiF.
        insist(ni>=6 && *std::max_element(indices.begin(),indices.begin()+6)<4,"quad indices");
        std::array<std::array<float,16>,4> quad{};
        for (unsigned j=0;j<4;++j)
        {
            auto& v=quad[j];
            v[8]=j==1 || j==2?1.f:0.f;
            v[9]=j>=2?1.f:0.f;
            v[0]=9+128*v[8]; v[1]=float(h)-37+30*v[9];
            v[12]=v[13]=v[14]=v[15]=1;
        }
        table["quad"]=queue.immutable(std::as_bytes(std::span(quad)));
        auto image=[&](std::string name,unsigned x,unsigned y) {
            std::vector<float> data(x*y*4);
            load(data);
            auto tex=d.image({x,y,Format::rgba32f});
            queue.upload({tex,data});
            table[name]=tex;
        };
        image("atlas",256,256);
        image("glyphs",128,30);
        auto link=[&](std::string name,std::string vs,std::string fs,unsigned bytes) {
            programs[name]=d.program(read(vs+".vert"),read(fs+".frag"),[&](GLuint p){
                if (!bytes) return;
                const GLenum props[]={GL_BUFFER_BINDING,GL_BUFFER_DATA_SIZE};
                GLint layout[2]{},blocks=0;
                gl.GetProgramiv(p,GL_ACTIVE_UNIFORM_BLOCKS,&blocks);
                insist(blocks==1,"unexpected block count");
                gl.GetProgramResourceiv(p,GL_UNIFORM_BLOCK,0,2,props,2,nullptr,layout);
                insist(layout[0]==7 && layout[1]==GLint(bytes),"unexpected block layout");
            });
        };
        for (auto key:{"geometry","glass"}) link(key,"eyeVertex",key,sizeof(Scene));
        link("shadow","sunVertex","shadow",sizeof(Scene));
        link("point","deferred","deferred",sizeof(Light));
        for (auto key:{"illumination","waterPass","exposed","label","present","inspectFaces"})
            link(key,"deferred",key,sizeof(Scene));
        link("refPoint","oracle","oracle-point",0);
        link("refShadow","adapter","oracle-shadow",sizeof(Scene));
        link("refPick","oracle-pick","oracle-pick",0);
        link("refHud","oracle-ui","oracle-ui",0);

        // Deliberately declare the consumer first. Even the presentation
        // pass executes only after the compiler resolves its dependencies.
        using A=Access;
        using W=Write;
        const std::vector<Version> imports={{"vertices",W::buffer},{"indices",W::buffer},
                                            {"packed",W::buffer},{"quad",W::buffer},
                                            {"atlas",W::texture},{"glyphs",W::texture}};
        const std::vector<Input> casters={{"vertices",A::vertex},{"indices",A::index},{"atlas",A::sample}};
        const std::vector<Input> blend={{"vertices",A::vertex},{"indices",A::index},{"z",A::sample}};
        const std::vector<Input> lit={{"base",A::sample},{"surface",A::sample},{"normal",A::sample},
                                     {"z",A::sample},{"atlas",A::sample},{"atlas",A::sample},{"atlas",A::sample}};
        std::vector<Pass> passes={
            {"display",{{"tone",A::sample},{"pick",A::sample},{"hud",A::sample}},{{"screen",W::color},{"hit",W::color}}},
            {"tone",{{"wet",A::sample},{"after",A::sample}},{{"tone",W::color}}},
            {"post",blend,{{"after",W::color}},{"water"}},
            {"water",{{"hdr",A::sample},{"before",A::sample},{"z",A::sample}},{{"wet",W::color}}},
            {"pre",blend,{{"before",W::color}},{"sunLight"}},
            {"sunLight",{{"base",A::sample},{"normal",A::sample},{"z",A::sample},{"sun",A::sample},
                         {"local",A::sample}},{{"hdr",W::color}}},
            {"point",lit,{{"local",W::color}}},
            {"shadow",casters,{{"sun",W::depth}}},
            {"geometry",casters,{{"base",W::color},{"surface",W::color},{"normal",W::color},
                                  {"pick",W::color},{"z",W::depth}}},
            {"label",{{"glyphs",A::sample}},{{"hud",W::color}},{"tone"}},
            {"refShadow",casters,{{"referenceZ",W::depth}}},
            {"refPoint",lit,{{"referenceLight",W::color}}},
            {"refPick",{{"packed",A::vertex},{"indices",A::index},{"atlas",A::sample}},
                       {{"referencePick",W::color},{"referenceDepth",W::depth}}},
            {"refHud",{{"quad",A::vertex},{"indices",A::index},{"glyphs",A::sample}},{{"referenceHud",W::color}}}
        };
        const std::array<std::string,5> roots={"display","refShadow","refPoint","refPick","refHud"};
        auto plan=compile(passes,imports,roots);
        insist(plan.size()==passes.size() && compile(passes,imports,std::span(roots).first(1)).size()==10,
               "reference pruning");
        std::map<std::string,std::size_t> slot;
        for (std::size_t j=0;j<passes.size();++j)
        {
            slot[passes[j].name]=j;
            for (auto& version:passes[j].writes)
            {
                const bool depth=version.writer==W::depth;
                const bool shadow=version.name=="sun" || version.name=="referenceZ";
                table[version.name]=d.image({shadow?sun:w,shadow?sun:h,
                    depth?Format::depth32f:Format::rgba32f,true});
            }
        }
        const std::string channels[]={"base","surface","normal","pick","z","sun","referenceZ","local","referenceLight",
                                      "hdr","before","wet","after","tone","hud","screen","hit",
                                      "referencePick","referenceDepth","referenceHud"};
        std::vector<Handle> taps;
        for (auto& channel:channels) taps.push_back(table.at(channel));
        using output::Tap;
        const output::Authority authority{taps.front().epoch,1,1,1,1,1,output::allow(Tap::diagnostic)};
        std::vector<output::Source> exports;
        std::vector<output::Request> requests;
        for (std::size_t j=0;j<taps.size();++j)
        {
            const auto& key=channels[j];
            const bool caster=key=="sun" || key=="referenceZ";
            const unsigned x=caster?sun:w, y=caster?sun:h, components=(caster||key=="z"||key=="referenceDepth")?1:4;
            exports.push_back({taps[j],Tap::diagnostic,x,y,components});
            requests.push_back({j+1,unsigned(j),0,0,x,y,false});
        }
        std::vector<GLuint> ids(plan.size()*2);
        gl.GenQueries(GLsizei(ids.size()),ids.data());
        std::ofstream times("draws.csv");
        Counters stats{};
        times << "frame,pass,gpu_ns\n";
        for (unsigned frame=0;frame<count;++frame)
        {
            std::array<unsigned,1> mode;
            Scene scene;
            Light light;
            load(mode); load(scene); load(light);
            for (auto v:scene) for (float x:v) insist(std::isfinite(x),"bad frame");
            for (auto v:light) for (float x:v) insist(std::isfinite(x),"bad light");
            insist(light[45][0]==0 && light[45][1]==1 && light[8][3]>0 && mode[0]<32,"unknown mode");
            Scene pre=scene;
            pre[17][2]=1;
            std::vector<RasterPass> commands(passes.size());
            const auto cmd=[&](std::string key,std::string shader,auto& uniforms) -> RasterPass& {
                auto p=slot.at(key);
                auto& item=commands[p];
                item.program=programs.at(shader);
                item.constants=std::as_bytes(std::span(uniforms));
                item.timers={ids[2*p],ids[2*p+1]};
                return item;
            };
            auto& g=cmd("geometry","geometry",scene);
            g.draws={draw[0],draw[1]};
            if (!(mode[0]&1)) g.draws.push_back(draw[2]);
            auto& sunPass=cmd("shadow","shadow",scene);
            sunPass.draws=g.draws;
            if (!(mode[0]&2)) sunPass.draws.push_back(draw[3]);
            auto& control=cmd("refShadow","refShadow",scene);
            control.draws=sunPass.draws;
            control.setup=[&](GLuint p) {
                gl.ProgramUniform1i(p,gl.GetUniformLocation(p,"diffuseMap"),0);
                gl.ProgramUniform1f(p,gl.GetUniformLocation(p,"minimum_alpha"),scene[16][1]);
            };
            cmd("point","point",light).clear={0,0,0,-1};
            auto& oracle=cmd("refPoint","refPoint",light);
            oracle.clear={0,0,0,-1};
            oracle.setup=[&](GLuint p){ bindPoint(gl,p,light); };
            cmd("sunLight","illumination",scene);
            for (auto key:{"pre","post"})
            {
                auto& glass=cmd(key,"glass",std::string(key)=="pre"?pre:scene);
                glass.over=true;
                if (!(mode[0]&8)) glass.draws={draw[4],draw[5]};
                if (mode[0]&4) std::reverse(glass.draws.begin(),glass.draws.end());
            }
            cmd("water","waterPass",scene);
            cmd("tone","exposed",scene);
            auto& hud=cmd("label","label",scene);
            if (!(mode[0]&16)) hud.scissor=std::array<GLint,4>{14,GLint(h)-34,109,24};
            cmd("display","present",scene);
            auto& pick=cmd("refPick","refPick",scene);
            pick.draws=g.draws;
            pick.setup=[&](GLuint p){bindPick(gl,p,scene);};
            auto& refHud=cmd("refHud","refHud",scene);
            refHud.draws={{0,6}};
            refHud.scissor=hud.scissor;
            refHud.setup=[&](GLuint p){
                auto ortho=identity;
                ortho[0]={2.f/float(w),0,0,-1};
                ortho[1]={0,2.f/float(h),0,-1};
                matrix(gl,p,"modelview_projection_matrix",ortho.data());
                matrix(gl,p,"texture_matrix0",identity.data());
                gl.ProgramUniform1i(p,gl.GetUniformLocation(p,"diffuseMap"),0);
            };

            // Reference programs keep their independent direct lists.
            if (producer)
                producer->publish(frame+1,mode[0],scene,d.nextReceipt(),table,g,sunPass,
                                  commands[slot.at("pre")],commands[slot.at("post")]);
            if (!frame)
            {
                const auto reject=[&](auto bindings,auto list) {
                    try { (void)queue.execute(passes,plan,bindings,list,taps); }
                    catch (const std::invalid_argument&) { return; }
                    throw std::logic_error("negative control accepted");
                };
                auto aliased=table;
                aliased["hdr"]=table.at("local");
                reject(aliased,commands);
                auto corrupt=commands;
                corrupt[slot.at("geometry")].draws[0].first=ni;
                reject(table,corrupt);
                // More than 64 KiB of indexed arguments. Replay an existing
                // tiny opaque triangle at identical depth. Other lists in
                // this graph must still batch and every tap must match.
                if (pressure)
                {
                    insist(draw[1].count>=9,"missing pressure control triangle");
                    g.draws.insert(g.draws.end(),3277,Draw{draw[1].first+6,3});
                }
            }
            if ((frame%2==0)==coherent) poison(gl);
            output::Batch batch(authority,d.nextReceipt(),exports,requests,256ull<<20);
            auto tickets=queue.execute(passes,plan,table,commands,batch.images());
            batch.attach(tickets);
            d.wait(tickets.front().ticket.completion);
            std::size_t received=0;
            batch.poll(d,[&](auto){return authority;},[&](output::Result result) {
                insist(result.id==++received && result.tap==Tap::diagnostic,"wrong output order");
                const auto& values=result.pixels;
                out.write(reinterpret_cast<const char*>(values.data()),std::streamsize(values.size()*4));
            });
            insist(batch.complete() && received==requests.size(),"pack not complete");
            for (auto& step:plan)
            {
                GLuint64 a=0,b=0;
                gl.GetQueryObjectui64v(ids[2*step.pass],GL_QUERY_RESULT,&a);
                gl.GetQueryObjectui64v(ids[2*step.pass+1],GL_QUERY_RESULT,&b);
                insist(b>=a,"GPU timestamp inversion");
                times << frame << ',' << passes[step.pass].name << ',' << b-a << '\n';
            }
            if (frame+1==count)
            {
                stats=d.counters();
                if (compiled)
                {
                    insist(queue.indirectCalls()>0,"world submission bypassed");
                    insist(queue.directFallbacks()==unsigned(pressure),"unexpected command pressure");
                    std::ofstream report("submission.txt");
                    report << queue.indirectCalls() << ' ' << queue.indirectRanges()
                           << ' ' << queue.directFallbacks() << '\n';
                }
                else insist(queue.indirectCalls()==0,"direct submission changed");
                checkRetention(d,queue,table,sunPass,programs.at("inspectFaces"),sun);
                if (compiled && !pressure)
                    world_fixture::checkDepth(d,queue,programs.at("shadow"),programs.at("inspectFaces"));
            }
        }
        gl.DeleteQueries(GLsizei(ids.size()),ids.data());
        for (auto& entry:table) d.retire(entry.second);
        for (auto& entry:programs) d.retire(entry.second);
        insist(d.counters().committed==3*65536 && !gl.errors && glGetError()==GL_NO_ERROR,"raster leak or GL error");
        std::cout << stats.uploads << ' ' << stats.raw << ' ' << stats.war << ' ' << stats.waw << ' '
                  << stats.transitions << ' ' << stats.crossFrame << ' ' << stats.retirements << ' '
                  << stats.highWater << ' ' << stats.waits << '\n';
    }
    d.close();
    insist(!gl.errors && glGetError()==GL_NO_ERROR,"shutdown diagnostics");
}

int main(int argc,char** argv)
{
    try
    {
        const bool pressure=argc==3 && std::string(argv[2])=="pressure";
        insist((argc==2 || pressure || (argc==3 && std::string(argv[2])=="world")) &&
               (std::string(argv[1])=="flush" || std::string(argv[1])=="coherent"),"mapping");
        run(std::string(argv[1])=="coherent",argc==3,pressure);
        return 0;
    }
    catch (const std::exception& e) {std::cerr << e.what() << '\n'; return 1;}
}
