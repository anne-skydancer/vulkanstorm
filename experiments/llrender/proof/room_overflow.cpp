// SPDX-License-Identifier: GPL-3.0-or-later
// Local helper for room_overflow.py. Only consumes validated in-process
// fixture data over a private pipe, never files from the viewer.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
using namespace std;
using U = uint32_t;
constexpr int N=64, FACE=5*N*N, PIXELS=6*FACE, MODELS=6, FIELDS=5;
constexpr int RESOLVED=1, WHITE=2, CORE=4, RANGE=8, WORLD=16, AVATAR=32;
constexpr double NEAR_Z=.05, FAR_Z=16.;
struct Light { double p[3], reach; U slot; };
struct Vertex { double x,y,z,u,v; };
struct Material {
    U slot,mode,missing,overlay;
    double alpha,cutoff;
    unsigned char texture[4096];
    double sample(double u,double v) const {
        if (missing!=0) return alpha;
        double x=(u-floor(u))*N-.5, y=(v-floor(v))*N-.5;
        int i=int(floor(x)),j=int(floor(y));
        x-=i; y-=j;
        auto tex=[&](int a,int b){return texture[(b&63)*64+(a&63)];};
        return alpha*((1-y)*((1-x)*tex(i,j)+x*tex(i+1,j))+
                      y*((1-x)*tex(i,j+1)+x*tex(i+1,j+1)))/255.;
    }
};
struct Hit { float reverse; uint16_t axial; uint8_t blocks, sheets; U object; };
using Rays = vector<vector<Hit>>;

template<typename T> void get(T* p,size_t n=1) {
    if (fread(p,sizeof(T),n,stdin)!=n) exit(11);
}
Vertex project(Vertex a,const Light& l,int face) {
    double x=a.x-l.p[0], y=a.y-l.p[1], z=a.z-l.p[2];
    switch(face) {
        case 0: return {-z,-y, x,a.u,a.v};
        case 1: return { z,-y,-x,a.u,a.v};
        case 2: return { x, z, y,a.u,a.v};
        case 3: return { x,-z,-y,a.u,a.v};
        case 4: return { x,-y, z,a.u,a.v};
        default:return {-x,-y,-z,a.u,a.v};
    }
}
double plane(const Vertex& a,int i) {
    switch (i) {
        case 0: return a.z-NEAR_Z;
        case 1: return FAR_Z-a.z;
        case 2: return a.z+a.x;
        case 3: return a.z-a.x;
        case 4: return a.z+a.y;
        default:return a.z-a.y;
    }
}
U code(const Vertex& a) {
    return (a.z<NEAR_Z) | ((a.z>FAR_Z)<<1) | ((a.x < -a.z)<<2) |
           ((a.x>a.z)<<3) | ((a.y < -a.z)<<4) | ((a.y>a.z)<<5);
}
Vertex lerpVertex(const Vertex& a,const Vertex& b,double t) {
    return {a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t,
            a.u+(b.u-a.u)*t,a.v+(b.v-a.v)*t};
}

// 256 subpixel positions at the fine level. The root samples are the
// interleaved even grid. Half-open edges give one owner to a shared edge.
struct P { int x,y; double w,u,v; };
P screen(Vertex a) {
    return {int(lround((1+a.x/a.z)*16384)),int(lround((1+a.y/a.z)*16384)),
            1/a.z,a.u/a.z,a.v/a.z};
}
int64_t edge(P a,P b,int x,int y) {
    return int64_t(b.x-a.x)*(y-a.y)-int64_t(b.y-a.y)*(x-a.x);
}
bool open(P a,P b) {
    return b.y>a.y || (b.y==a.y && b.x<a.x);
}
void raster(P a,P b,P c,const Material& m,double reach,vector<Hit>* rays) {
    int64_t area=edge(a,b,c.x,c.y);
    if (!area) return;
    if (area<0) {swap(b,c); area=-area;}
    int x0=min({a.x,b.x,c.x}),x1=max({a.x,b.x,c.x});
    int y0=min({a.y,b.y,c.y}),y1=max({a.y,b.y,c.y});
    for (int level=0;level<2;level++) {
        int n=N<<level,step=32768/n,start=step/2;
        int i0=(x0+start-1)/step,j0=(y0+start-1)/step;
        for (int j=j0; j<n && j*step+start<=y1; ++j)
        for (int i=i0; i<n && i*step+start<=x1; ++i) {
            int x=i*step+start,y=j*step+start;
            auto wa=edge(b,c,x,y),wb=edge(c,a,x,y),wc=edge(a,b,x,y);
            if (wa<open(b,c) || wb<open(c,a) || wc<open(a,b)) continue;
            double w=wa*a.w+wb*b.w+wc*c.w;
            double z=area/w;
            float depth=float(NEAR_Z*(FAR_Z-z)/((FAR_Z-NEAR_Z)*z));
            if (depth<=0) continue;
            double alpha=m.mode==0 ? 1 : m.sample((wa*a.u+wb*b.u+wc*c.u)/w,
                                                   (wa*a.v+wb*b.v+wc*c.v)/w);
            if ((m.mode==2 && alpha<m.cutoff) || (m.mode==1 && alpha<=.02)) continue;
            double px=x/16384.-1,py=y/16384.-1;
            bool inReach=z*z*(1+px*px+py*py)<=reach*reach;
            int mask=m.missing==1 ? WHITE :
                (RESOLVED|WHITE|CORE|(inReach?RANGE:0)|(m.overlay?AVATAR:WORLD));
            int sheets=m.mode!=1 ? 0 : (alpha<.98 ? mask : (mask&CORE));
            rays[(level?N*N:0)+j*n+i].push_back({depth,uint16_t(lround(z*65535./FAR_Z)),
                                                  uint8_t(mask^sheets),uint8_t(sheets),m.slot});
        }
    }
}
void triangle(Vertex a,Vertex b,Vertex c,U flags,const Material& m,double reach,vector<Hit>* rays) {
    if (!flags) { raster(screen(a),screen(b),screen(c),m,reach,rays); return; }
    Vertex temp[2][16]={{a,b,c}};
    int k=0,n=3;
    for (int i=0;i<6 && n>=3;++i) {
        if (!(flags&(1u<<i))) continue;
        auto src=temp[k],dest=temp[k^1];
        int count=0;
        Vertex prev=src[n-1];
        double v=plane(prev,i);
        for (int j=0;j<n;++j) {
            Vertex cur=src[j];
            double u=plane(cur,i);
            if ((u<0)!=(v<0)) dest[count++]=lerpVertex(prev,cur,v/(v-u));
            if (u>=0) dest[count++]=cur;
            v=u; prev=cur;
        }
        k^=1; n=count;
    }
    for (int i=2;i<n;i++) raster(screen(temp[k][0]),screen(temp[k][i-1]),screen(temp[k][i]),m,reach,rays);
}

void draw(const vector<Vertex>& v,const vector<U>& idx,const Material& m,const Light& l,Rays& rays) {
    if (m.slot==l.slot) return;
    vector<Vertex> p(v.size());
    vector<U> flags(v.size());
    for (int f=0;f<6;f++) {
        U outside=63;
        for (size_t j=0;j<v.size();j++) {
            p[j]=project(v[j],l,f);
            flags[j]=code(p[j]); outside&=flags[j];
        }
        if (outside) continue;
        for (size_t j=0;j<idx.size();j+=3) {
            U a=idx[j],b=idx[j+1],c=idx[j+2];
            if (flags[a]&flags[b]&flags[c]) continue;
            triangle(p[a],p[b],p[c],flags[a]|flags[b]|flags[c],m,l.reach,rays.data()+f*FACE);
        }
    }
}

void finish(Rays& rays) {
    vector<uint16_t> out(MODELS*FIELDS*PIXELS);
    vector<U> owners;
    for (int i=0;i<PIXELS;++i) {
        auto& hits=rays[i];
        if (hits.empty()) continue;
        sort(hits.begin(),hits.end(),[](Hit a,Hit b){
            return a.reverse!=b.reverse ? a.reverse>b.reverse : a.axial<b.axial;
        });
        for (int model=0;model<MODELS;model++) {
            owners.clear();
            int mask=1<<model,raw=0,distinct=0,packed=0,last=-1;
            float previous=0;
            // GREATER in reversed-Z against a completed opaque pass. Sheet
            // fragments never occlude each other, even at identical depths.
            float wall=0;
            for (auto h:hits) if (h.blocks&mask) {wall=h.reverse; break;}
            for (auto h:hits) {
                if (h.reverse<=wall) break;
                if (!(h.sheets&mask)) continue;
                ++raw;
                distinct+=previous!=h.reverse;
                packed+=last!=h.axial;
                if (find(owners.begin(),owners.end(),h.object)==owners.end()) owners.push_back(h.object);
                previous=h.reverse; last=h.axial;
            }
            if (raw>65535) exit(12);
            out[(model*FIELDS)*PIXELS+i]=uint16_t(raw);
            out[(model*FIELDS+1)*PIXELS+i]=uint16_t(distinct);
            out[(model*FIELDS+2)*PIXELS+i]=uint16_t(packed);
            out[(model*FIELDS+3)*PIXELS+i]=uint16_t(owners.size());
            out[(model*FIELDS+4)*PIXELS+i]=uint16_t(wall>0);
        }
    }
    if (fwrite(out.data(),sizeof(uint16_t),out.size(),stdout)!=out.size()) exit(13);
}
int main() {
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    U n,k; get(&n); get(&k);
    vector<Light> lights(n);
    vector<Rays> rays(n,Rays(PIXELS));
    for (auto& l:lights) {get(l.p,3); get(&l.reach); get(&l.slot);}
    for (U j=0;j<k;j++) {
        Material m;
        U sizes[2]; get(sizes,2);get(&m.slot);get(&m.mode);get(&m.missing);get(&m.overlay);
        get(&m.alpha);get(&m.cutoff);
        if (!m.missing) get(m.texture,4096);
        vector<Vertex> v(sizes[0]);vector<U> idx(sizes[1]);
        get(v.data(),v.size()); get(idx.data(),idx.size());
        for (U i=0;i<n;++i) draw(v,idx,m,lights[i],rays[i]);
    }
    for (auto& r:rays) finish(r);
}
