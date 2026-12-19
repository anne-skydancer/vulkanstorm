// SPDX-License-Identifier: GPL-3.0-or-later
// Private CPU reference for point_rays.py. No projection or shadow atlas.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using Point = std::array<double,3>;
using Triangle = std::array<Point,3>;
using Index = uint32_t;
static_assert(sizeof(Triangle)==9*sizeof(double));
constexpr double inf = std::numeric_limits<double>::infinity();

struct Box {
    Point lo{inf,inf,inf}, hi{-inf,-inf,-inf};
    void add(const Point& p) {
        for (int i=0;i<3;i++) {
            lo[i]=std::min(lo[i],p[i]);
            hi[i]=std::max(hi[i],p[i]);
        }
    }
};

struct Ray {
    Point p,d,inv;
    int x,y,z;
    double first,last,nearPlane,floorPlane,sx,sy;
    Ray(const Point& lamp,const Point& floor):p(lamp),z(0) {
        for (int i=0;i<3;i++) {
            d[i]=floor[i]-lamp[i];
            inv[i]=d[i]==0 ? 0 : 1/d[i];
            if (std::abs(d[i])>=std::abs(d[z])) z=i;
        }
        // The near exclusion is a cube. The receiver offset is vertical.
        nearPlane=lamp[z]+std::copysign(.05,d[z]);
        floorPlane=floor[2]+.001;
        first=(nearPlane-lamp[z])/d[z];
        last=(floorPlane-lamp[2])/d[2];
        x=(z+1)%3;
        y=(z+2)%3;
        sx=d[x]/d[z];
        sy=d[y]/d[z];
    }
    bool reaches(const Box& box) const {
        double a=first,b=last;
        for (int i=0;i<3;i++) {
            if (d[i]==0) {
                if (p[i]<box.lo[i] || p[i]>box.hi[i]) return false;
                continue;
            }
            double l=(box.lo[i]-p[i])*inv[i],h=(box.hi[i]-p[i])*inv[i];
            a=std::max(a,std::min(l,h));
            b=std::min(b,std::max(l,h));
            if (a>b) return false;
        }
        return true;
    }
    std::array<double,2> shear(const Point& v) const {
        const double w=v[z]-p[z];
        return {v[x]-p[x]-sx*w,v[y]-p[y]-sy*w};
    }
    bool intersects(const Triangle& t) const {
        // Shear the ray onto its dominant axis. Reversed traversal of a
        // shared edge evaluates the same two products in opposite order.
        const auto a=shear(t[0]),b=shear(t[1]),c=shear(t[2]);
        const double u=b[0]*c[1]-b[1]*c[0];
        const double v=c[0]*a[1]-c[1]*a[0];
        const double w=a[0]*b[1]-a[1]*b[0];
        if ((u<0 || v<0 || w<0) && (u>0 || v>0 || w>0)) return false;
        const double det=u+v+w;
        if (det==0) return false;
        // Interpolate signed distances to the two clipping planes. Testing
        // rounded hit times instead can include faces lying on an endpoint.
        auto distance=[&](int axis,double plane) {
            double s=u*(t[0][axis]-plane)+v*(t[1][axis]-plane)+w*(t[2][axis]-plane);
            return det>0 ? s : -s;
        };
        return distance(2,floorPlane)>0 && distance(z,nearPlane)*d[z]>0;
    }
};

double centroidSum(const Triangle& t,int axis) {
    return t[0][axis]+t[1][axis]+t[2][axis];
}

struct Node {
    Box bounds;
    Index start=0,count=0,left=0,right=0;
    int axis=0;
};

struct Tree {
    std::vector<Triangle> triangles;
    std::vector<Node> nodes;
    Index build(Index begin,Index end) {
        Index index=Index(nodes.size());
        nodes.emplace_back();
        Node n;
        Box centers;
        for (Index i=begin;i<end;i++) {
            const auto& t=triangles[i];
            for (const auto& p:t) n.bounds.add(p);
            centers.add({centroidSum(t,0),centroidSum(t,1),centroidSum(t,2)});
        }
        // Round the bounds outwards so a grazing shared edge survives
        // independent divisions at an axis-aligned box corner.
        for (int i=0;i<3;i++) {
            n.bounds.lo[i]-=1e-9;
            n.bounds.hi[i]+=1e-9;
        }
        if (end-begin<=8) {
            n.start=begin;
            n.count=end-begin;
        } else {
            auto span=[&](int i) {return centers.hi[i]-centers.lo[i];};
            for (int i=1;i<3;i++) if (span(i)>span(n.axis)) n.axis=i;
            const Index mid=begin+(end-begin)/2;
            auto base=triangles.begin();
            std::nth_element(base+begin,base+mid,base+end,[axis=n.axis](const Triangle& a,const Triangle& b) {
                return centroidSum(a,axis)<centroidSum(b,axis);
            });
            n.left=build(begin,mid);
            n.right=build(mid,end);
        }
        nodes[index]=n;
        return index;
    }
    bool blocked(const Ray& r,Index index=0) const {
        const Node& n=nodes[index];
        if (!r.reaches(n.bounds)) return false;
        if (n.count) {
            for (Index i=n.start;i<n.start+n.count;i++)
                if (r.intersects(triangles[i])) return true;
            return false;
        }
        if (r.d[n.axis]<0) return blocked(r,n.right) || blocked(r,n.left);
        return blocked(r,n.left) || blocked(r,n.right);
    }
};

template<typename T> void readItems(T* items,size_t count) {
    if (std::fread(items,sizeof(T),count,stdin)!=count) std::exit(11);
}

using Offset = std::array<double,2>;
static_assert(sizeof(Offset)==2*sizeof(double) && sizeof(float)==4);

bool obstructed(const Tree& tree,const Point& lamp,const Point& floor) {
    if (lamp[2]<=floor[2]+.001) return false; // empty clipped segment
    const Ray ray(lamp,floor);
    return ray.first<ray.last && tree.blocked(ray);
}

float visibility(const Tree& tree,const Point& lamp,const Point& floor,
                 const std::vector<Offset>& disk) {
    // Householder reflection taking +Z to the unit light-to-receiver
    // direction d. Apply it to (u,v,0) to get an orthonormal disk. Since
    // d.z is negative, 1-d.z is bounded away from zero even at the poles.
    double x=floor[0]-lamp[0],y=floor[1]-lamp[1],z=floor[2]-lamp[2];
    const double inv=1/std::sqrt(x*x+y*y+z*z);
    x*=inv; y*=inv; z*=inv;
    const double k=1/(1-z);
    size_t hits=0;
    for (auto uv:disk) {
        double dz=x*uv[0]+y*uv[1];
        Point source{lamp[0]+(uv[0]-x*k*dz),lamp[1]+(uv[1]-y*k*dz),lamp[2]+dz};
        hits+=obstructed(tree,source,floor);
    }
    return float(double(disk.size()-hits)/disk.size());
}

template<typename T,typename Query>
int trace(const std::vector<Point>& lamps,const std::vector<Point>& receivers,Query query) {
    std::vector<T> result(lamps.size()*receivers.size());
    std::atomic<size_t> next{0};
    auto work=[&]() {
        constexpr size_t batch=128;
        for (;;) {
            size_t start=next.fetch_add(batch);
            if (start>=result.size()) return;
            for (size_t i=start;i<std::min(start+batch,result.size());i++)
                result[i]=query(lamps[i/receivers.size()],receivers[i%receivers.size()]);
        }
    };
    std::vector<std::thread> pool;
    unsigned threads=std::min<size_t>({16u,std::thread::hardware_concurrency(),(result.size()+127)/128});
    for (unsigned i=1;i<threads;i++) pool.emplace_back(work);
    work();
    for (auto& worker:pool) worker.join();
    return std::fwrite(result.data(),sizeof(T),result.size(),stdout)==result.size() ? 0 : 13;
}

int main(int argc,char** argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    const bool area=argc==2 && !std::strcmp(argv[1],"--area");
    if (!area && argc!=1) return 10;
    Index sizes[3];
    readItems(sizes,3);
    if (!sizes[0] || !sizes[1] || !sizes[2]) return 12;
    Tree tree;
    tree.triangles.resize(sizes[0]);
    std::vector<Point> lamps(sizes[1]),receivers(sizes[2]);
    readItems(tree.triangles.data(),tree.triangles.size());
    readItems(lamps.data(),lamps.size());
    readItems(receivers.data(),receivers.size());
    std::vector<Offset> disk;
    if (area) {
        Index count;
        readItems(&count,1);
        if (!count) return 12;
        disk.resize(count);
        readItems(disk.data(),count);
    }
    tree.build(0,sizes[0]);
    if (area)
        return trace<float>(lamps,receivers,[&](const Point& lamp,const Point& floor) {
            return visibility(tree,lamp,floor,disk);
        });
    return trace<uint8_t>(lamps,receivers,[&](const Point& lamp,const Point& floor) {
        return obstructed(tree,lamp,floor);
    });
}
