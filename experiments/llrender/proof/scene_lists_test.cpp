// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -Wall -Wextra -Werror -O2 scene_lists_test.cpp -o scene_lists_test
// Optional arguments are consecutive M1SP v1 files from one session, in tick order.
#include "../adapters/scene_extract.h"
#include "../core/lamp_plan.h"
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
namespace x=render_extract;
namespace r=render::scene;
using render::adapters::fromSample;
void verify(bool ok,int line)
{
    if (!ok) throw std::runtime_error("scene list check failed at "+std::to_string(line));
}
#define CHECK(...) verify((__VA_ARGS__),__LINE__)
template<class Fn> void reject(Fn fn)
{
    try { fn(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid publication accepted");
}

x::Face surface(x::Word family,x::Word alpha,x::Word texture)
{
    x::Face m;
    m.vertices=4; m.indices=6;
    m.texture=texture; m.family=family; m.alpha=alpha;
    return m;
}
x::Object item(x::Word slot,x::Word flags)
{
    x::Object o;
    o.key={slot,1}; o.type=4; o.flags=flags;
    return o;
}
void controls()
{
    r::Builder b;
    x::Sample s;
    s.tick=s.world=1; s.width=1280; s.height=720;
    s.origin={1.e12,0.,0.};
    s.views.resize(6);
    for (auto& v:s.views) v.mask={1,4};
    s.views[1].eye={17,0,9};
    s.views[2].flags=1; // HUD
    s.views[3].flags=2; // shadow
    s.views[4].flags=256; // include attached emitters
    s.views[5].mask={1};
    s.ui={{3,1,1,5,5},{1,0,0,2,2}};
    auto cloth=item(40,x::Enabled|x::Rigged|x::Attached);
    cloth.skeleton={7,1};
    cloth.faces={surface(1,1,91),surface(3,2,8),surface(2,1,3)};
    cloth.faces[1].flags=2;
    cloth.faces[1].cutoff=.45f;
    auto body=item(7,x::Enabled|x::Avatar);
    body.pose={{0,-1,{}},{1,0,{}}};
    body.faces={surface(1,0,1)};
    auto floor=item(6,x::Enabled);
    floor.faces={surface(3,0,7),surface(1,3,2),surface(2,1,1)};
    floor.faces[0].base[3]=.25f; // PBR opaque ignores the alpha factor
    floor.faces[2].base[3]=0;
    auto hud=item(2,x::Enabled|x::Hud);
    hud.faces={surface(1,1,71),surface(2,0,8)};
    auto hidden=cloth;
    hidden.key={11,1}; hidden.flags|=x::Hidden;
    auto disabled=floor;
    disabled.key={12,1}; disabled.flags=0;
    auto lamp=item(3,x::Enabled|x::Light|x::Eligible);
    lamp.light.radius=8; lamp.nearby=1;
    auto spot=lamp;
    spot.key={8,1}; spot.flags|=x::Projector; spot.nearby=0; spot.light.cookie=12;
    auto worn=lamp;
    worn.key={9,1}; worn.flags|=x::Attached; worn.skeleton=body.key;
    auto sky=item(22,x::Enabled);
    sky.type=1; sky.faces={surface(2,0,2)};
    s.objects={cloth,floor,hud,hidden,body,disabled,lamp,spot,worn,sky};
    auto a=b.publish(fromSample(s));
    CHECK(a->reset && a->fixed.empty() && a->moving==r::List({0,1,2,3,6}));
    CHECK(a->poses==r::List({4}) && a->draws.size()==8 && a->unresolved.size()==1);
    for (auto d:{0,1,2,6}) CHECK(a->draws[d].pose==0);
    CHECK(a->draws[3].pose==r::none && a->draws[1].coverage==r::Coverage::mask);
    CHECK(a->scene.objects[0].surfaces[1].twoSided && a->scene.objects[0].surfaces[1].cutoff==.45f);
    CHECK(a->view(0).visible==r::List({1,3,6,7}) && a->view(0).allAlpha==r::List({0,2}));
    CHECK(&a->view(0)==&a->view(1) && a->view(0).hudDraws.empty());
    CHECK(a->view(2).hudDraws==r::List({4,5}) && a->view(2).visible.empty());
    CHECK(a->scene.ui.at(0).depth==3 && a->scene.ui.at(1).depth==1);
    CHECK(a->view(3).visible==r::List({1,3,6}) && a->view(3).eligibleLights.empty());
    CHECK(a->view(5).visible==r::List({7}) && a->view(5).eligibleLights.empty());
    CHECK(a->eligibleLights==r::List({6,7,8}) && a->nearbyLights==r::List({6,8}));
    CHECK(a->view(0).eligibleLights==r::List({6,7}) && a->view(4).nearbyLights==r::List({6,8}));
    CHECK(a->scene.objects[7].lamp->projector && a->scene.objects[7].lamp->cookie==12);
    s.tick++;
    s.objects[1].visibleStamp=1;
    s.objects[4].pose[1].local.position[2]=1.f;
    auto steady=b.publish(fromSample(s));
    CHECK(!steady->reset && steady->fixed==r::List({3}) && steady->moving==r::List({0,1,2,6}));
    CHECK(steady->scene.objects[4].joints[1].local.position[2]==1.f);
    CHECK(a->scene.objects[4].joints[1].local.position[2]==0.f);
    s.tick++;
    s.objects[1].trs.position[0]=.0001f;
    auto moved=b.publish(fromSample(s));
    CHECK(moved->fixed.empty() && moved->moving==a->moving);
    s.tick++;
    s.objects[1].faces[0].alpha=1;
    s.objects[0].faces[0].base[3]=0;
    s.objects[4].flags|=x::PoseUnknown;
    auto changed=b.publish(fromSample(s));
    CHECK(changed->poses.empty() && changed->fixed.empty() && changed->view(0).allAlpha==r::List({0}));
    CHECK(changed->unresolved.size()==4);
    s.tick++;
    s.objects[4].flags=x::Enabled|x::Avatar|x::Hidden;
    auto restricted=b.publish(fromSample(s));
    CHECK(restricted->poses.empty() && restricted->nearbyLights==r::List({6}));
    s.tick++;
    s.origin[0]+=256.;
    s.objects[4].flags=x::Enabled|x::Avatar;
    s.objects.erase(s.objects.begin()+1);
    auto shifted=b.publish(fromSample(s));
    CHECK(shifted->removed==std::vector<r::Key>{{6,1}} && shifted->reset && shifted->fixed.empty());
    CHECK(r::relative(a->scene.origin,{.00001f,0,0},s.origin,{-256,0,0})[0]==.00001f);
    s.tick++;
    s.objects.push_back(floor);
    const auto invalid=[&] { reject([&]{ b.publish(fromSample(s)); }); };
    invalid(); // deleted generation
    s.objects.back().key.generation=2;
    s.objects.push_back(s.objects.back());
    invalid(); // duplicate
    s.objects.pop_back();
    s.objects.front().skeleton.generation=9;
    invalid(); // stale parent
    s.objects.front().skeleton=body.key;
    s.objects[3].pose[1].parent=1;
    invalid(); // cyclic joint
    s.objects[3].pose[1].parent=0;
    s.objects.back().faces[0].glow=std::numeric_limits<float>::quiet_NaN();
    invalid();
    s.objects.back().faces[0].glow=0;
    s.objects.back().flags|=x::BoundsUnknown;
    const auto replacement=b.publish(fromSample(s));
    CHECK(replacement->fixed.empty() && !replacement->reset && replacement->removed.empty());
    invalid(); // replayed tick
    s.tick++;
    CHECK(b.publish(fromSample(s))->fixed.empty());
    s.tick+=2;
    CHECK(b.publish(fromSample(s))->reset);
    s.tick++;
    s.world=0; s.objects.clear(); s.views.clear();
    const auto login=b.publish(fromSample(s));
    CHECK(login->draws.empty() && login->removed.size()==10 && login->scene.ui.size()==2);
}

// Test-only reader. Use scene.h's encoder as an independent byte-for-byte
// check before passing any private sample to the adapter.
class Reader
{
    x::Bytes bytes;
    std::size_t offset=0;
    template<class T> void get(T& value)
    {
        using Bits=std::conditional_t<sizeof(T)==4,std::uint32_t,std::uint64_t>;
        if (sizeof(T)>bytes.size()-offset) throw std::runtime_error("short scene");
        Bits bits=0;
        for (std::size_t j=0;j<sizeof(T);++j) bits|=Bits(bytes[offset++])<<(8*j);
        value=std::bit_cast<T>(bits);
    }
    template<class T,std::size_t N> void get(std::array<T,N>& v) { for (auto& x:v) get(x); }
    void get(x::Key& k) { get(k.slot); get(k.generation); }
    void get(x::Transform& t) { get(t.position); get(t.rotation); get(t.scale); }
    template<class... Ts> void fields(Ts&... v) { (get(v),...); }
    template<class T> void list(std::vector<T>& v,std::size_t minimum)
    {
        x::Word n;
        get(n);
        CHECK(n<=(bytes.size()-offset)/minimum);
        v.resize(n);
    }
public:
    x::Sample read(const std::filesystem::path& path)
    {
        const auto n=std::filesystem::file_size(path);
        CHECK(n<=256u<<20);
        bytes.resize(std::size_t(n));
        std::ifstream file(path,std::ios::binary);
        CHECK(file.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(n)).good());
        x::Sample s;
        x::Word magic,version;
        fields(magic,version,s.tick,s.world,s.width,s.height,s.origin);
        CHECK(magic==0x5053314du && version==1);
        list(s.views,76);
        for (auto& v:s.views)
        {
            fields(v.camera,v.flags,v.eye,v.at,v.left,v.up,v.fov,v.aspect,v.nearPlane,v.farPlane);
            list(v.mask,4);
            for (auto& t:v.mask) get(t);
        }
        list(s.ui,20);
        for (auto& w:s.ui) fields(w.depth,w.x,w.y,w.width,w.height);
        list(s.objects,108);
        for (auto& o:s.objects)
        {
            fields(o.key,o.visibleStamp,o.nearby,o.flags,o.type,o.lod,o.skeleton,o.low,o.high,o.trs);
            if (o.flags&x::Light)
                fields(o.light.color,o.light.cone,o.light.radius,o.light.falloff,o.light.cookie);
            list(o.faces,96);
            for (auto& f:o.faces)
                fields(f.pool,f.vertices,f.indices,f.texture,f.mip,f.family,f.alpha,f.flags,
                       f.cutoff,f.glow,f.base,f.emissive,f.metallic,f.roughness,f.uv);
            list(o.pose,48);
            for (auto& j:o.pose) fields(j.index,j.parent,j.local);
        }
        CHECK(offset==n);
        if (x::encode(s,1)!=bytes) throw std::invalid_argument("noncanonical scene packet");
        return s;
    }
};

// Isolate the cost of projector pose changes on a frozen set of casters.
// The census supplies no revision for mesh bytes or opacity textures, so
// this must never authorize reuse of a real viewer page.
struct FrozenRoom
{
    struct Projection
    {
        r::Transform transform;
        float fov,radius;
        bool operator==(const Projection&) const = default;
    };
    using Key=render::lamps::Key;
    using Mask=render::lamps::Mask;
    render::lamps::Cache cache;
    std::map<Key,std::pair<Projection,unsigned>> prior;
    std::size_t admitted=0,cold=0,changed=0,clean=0;
    unsigned policy=0;

    void submit(const r::Frame& f)
    {
        if (f.reset) { ++policy; prior.clear(); }
        std::vector<render::lamps::Demand> requests;
        std::map<Key,std::pair<Projection,unsigned>> current;
        std::map<Key,Mask> expected;
        for (auto i:f.nearbyLights)
        {
            const auto& o=f.scene.objects[i];
            const auto& l=*o.lamp;
            const auto [sx,sy,sz]=o.transform.scale;
            const auto fov=l.cone[0];
            if (!l.projector || o.attached || std::min({sx,sy,sz})<=0 || fov<=0 || fov>=3.1f ||
                l.color[0]*l.color[0]+l.color[1]*l.color[1]+l.color[2]*l.color[2]<.001f) continue;
            const double ty=std::tan(.5*fov),tx=ty*sx/sy;
            if (std::max(tx,ty)<=1.05) continue;
            const Mask faces=1u|(tx>1?6u:0u)|(ty>1?24u:0u);
            const Key key{o.key.slot,o.key.generation};
            const Projection p{o.transform,fov,l.radius};
            const auto old=prior.find(key);
            const bool fresh=old==prior.end(), dirty=fresh || old->second.first!=p;
            const auto revision=dirty ? f.scene.tick : old->second.second;
            const auto count=std::popcount(faces);
            admitted+=count;
            (fresh ? cold : dirty ? changed : clean)+=count;
            current.emplace(key,std::pair{p,revision});
            expected.emplace(key,dirty?faces:0);
            render::lamps::Demand d{key,faces,0};
            d.stamps.fill({revision,1,1,0});
            requests.push_back(d);
        }
        for (const auto& entry:prior) if (!current.contains(entry.first)) cache.evict(entry.first);
        auto frame=cache.begin(f.scene.tick,1,policy,requests);
        std::vector<Mask> draws;
        for (auto& g:frame.lights())
        {
            CHECK(g.redraw==expected.at(g.request.key));
            draws.push_back(g.redraw);
        }
        CHECK(cache.finish(frame,draws).size()==requests.size());
        prior.swap(current);
    }
};

void audit(const x::Sample& s,const r::Frame& f)
{
    CHECK(f.scene.tick==s.tick && f.scene.origin==s.origin && f.scene.objects.size()==s.objects.size());
    r::List lamps, nearby;
    for (r::Index i=0;i<s.objects.size();++i)
    {
        const auto& o=s.objects[i];
        if (!(o.flags&x::Eligible) || o.flags&(x::Hidden|x::Hud|x::Incomplete)) continue;
        if (o.skeleton.slot)
        {
            const auto& p=s.objects.at(f.bySlot.at(o.skeleton.slot));
            if (!(p.flags&x::Enabled) || p.flags&(x::Hidden|x::Hud)) continue;
        }
        lamps.push_back(i);
        if (o.nearby) nearby.push_back(i);
    }
    CHECK(f.eligibleLights==lamps && f.nearbyLights==nearby);
    CHECK(std::set<r::Index>(f.poses.begin(),f.poses.end()).size()==f.poses.size());
    std::vector<unsigned> membership(f.draws.size());
    for (auto list:{&f.fixed,&f.moving})
        for (auto id:*list) ++membership.at(id);
    std::pair<r::Index,r::Index> prior{};
    for (std::size_t i=0;i<f.draws.size();++i)
    {
        const auto& d=f.draws[i];
        const auto& o=s.objects.at(d.object);
        CHECK((o.flags&x::Enabled) && !(o.flags&(x::Hidden|x::Control|x::Incomplete)));
        const auto order=std::pair{d.object,d.face};
        CHECK(!i || prior<order);
        prior=order;
        CHECK(o.faces.at(d.face).texture==f.scene.objects.at(d.object).surfaces.at(d.face).texture);
        CHECK(membership[i]==unsigned(!(o.flags&x::Hud) && f.scene.objects[d.object].casts));
        if (o.flags&(x::Rigged|x::Avatar))
        {
            const auto& root=s.objects.at(f.poses.at(d.pose));
            CHECK(root.key==((o.flags&x::Avatar) ? o.key : o.skeleton));
            CHECK(!root.pose.empty() && !(root.flags&(x::PoseUnknown|x::Hidden)));
        }
        else CHECK(d.pose==r::none);
    }
}
}

int main(int argc,char** argv)
try
{
    controls();
    std::cout<<"Admission, order, pose sharing, camera masks, lights, origin and retirement passed.\n";
    r::Builder b;
    FrozenRoom lamps;
    std::size_t views=0, masks=0, draws=0, poses=0, fixed=0, moving=0, missing=0, eligible=0, active=0;
    for (int i=1;i<argc;++i)
    {
        const auto raw=Reader{}.read(argv[i]);
        const auto f=b.publish(fromSample(raw));
        audit(raw,*f);
        lamps.submit(*f);
        views+=f->scene.views.size(); masks+=f->candidates.size();
        draws+=f->draws.size(); poses+=f->poses.size();
        fixed+=f->fixed.size(); moving+=f->moving.size(); missing+=f->unresolved.size();
        eligible+=f->eligibleLights.size(); active+=f->nearbyLights.size();
    }
    if (argc>1) std::cout<<"Samples "<<argc-1<<", views "<<views<<", distinct mask lists "<<masks
        <<", draws "<<draws<<", pose sources "<<poses<<", stationary "<<fixed<<", moving or new "
        <<moving<<", unresolved "<<missing<<", eligible "<<eligible<<", eligible nearby "<<active
        <<", frozen wide faces "<<lamps.admitted<<", cold "<<lamps.cold<<", changed "<<lamps.changed
        <<", clean "<<lamps.clean<<'\n';
    return 0;
}
catch (const std::filesystem::filesystem_error&)
{
    std::cerr<<"Scene input unavailable\n";
    return 2;
}
catch (const std::exception& e)
{
    std::cerr<<e.what()<<'\n';
    return 1;
}
