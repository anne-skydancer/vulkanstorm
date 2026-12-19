// SPDX-License-Identifier: GPL-3.0-or-later
// Native guard against coverage_person.py using the captured M1 joint arrays.
// Run from experiments/llrender/proof with TEMP and TMP in .fixture-tmp/m01.
// g++ -std=c++20 -O2 -isystem ../../../build-vc180-m1/packages/include -I../../../indra/newview composite_person_test.cpp -o "$env:TEMP/person.exe"
// python -B -c "exec(open('composite_person_test.cpp').read().split('#if 0\n')[1].split('#endif')[0])" "$env:TEMP/person.exe" ../../../reports/llrender/observations/20261218-183044-room
#if 0
import subprocess, sys
from pathlib import Path
import coverage_person as cp
import numpy as np
from schedule_triangles import assignments

folder = Path(sys.argv[2])
rows = []
for tick,key,_,_ in assignments(folder):
    reader = cp.PoseReader((folder/'packets'/f'{tick}.m1').read_bytes(),key)
    cp.parse(reader)
    for mode in range(3):
        q = np.array([0,0,.6,.8],dtype='f4').astype(float)
        base = np.array([123.,48.,3576.]) if mode else np.zeros(3)
        if mode==2:
            base += cp.rotation(q)@np.array([.5,-.25,1.])
        root = cp.Joint(base,cp.rotation(q),np.ones(3),np.zeros(3))
        pose = {}
        rows.append(str(mode))
        for (name,parent,end),bone in zip(cp.hierarchy(),reader.pose,strict=True):
            prev = root if parent<0 else pose[cp.hierarchy()[parent][0]]
            pos = prev.p+prev.r@(prev.s*bone[2:5])
            rot = prev.r@cp.rotation(bone[5:9])
            scale = np.array(bone[9:])
            end = end.astype('f4').astype(float)
            pose[name] = cp.Joint(pos,rot,scale,pos+rot@(scale*end))
            rows.append(' '.join(map(str,('m'+name,parent,*bone[2:],*end))))
        v,t,_ = cp.build(pose)
        rows.extend((' '.join(map(str,v.ravel())), ' '.join(map(str,t.ravel()))))
subprocess.run([sys.argv[1]],input='\n'.join(rows),text=True,check=True)
#endif

#define LLCOMPOSITE_PERSON_FIXTURE
#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using U32 = std::uint32_t;
struct Vector { float mV[3]; };
struct Quaternion { float mQ[4]; };
struct Transform
{
    Vector p{}, s{{1,1,1}};
    Quaternion q{{0,0,0,1}};
    Transform* parent = nullptr;
    auto* getParent() const { return parent; }
    bool getScaleChildOffset() const { return true; }
    const auto& getPosition() const { return p; }
    const auto& getRotation() const { return q; }
    const auto& getScale() const { return s; }
    const auto& getWorldPosition() const { return p; }
    const auto& getWorldRotation() const { return q; }
};
struct Joint
{
    Transform x;
    Vector end{};
    int id = -1;
    std::string name;
    Joint* parent = nullptr;
    auto* getXform() { return &x; }
    auto* getParent() { return parent; }
    const auto& getEnd() const { return end; }
    const auto& getName() const { return name; }
    int getJointNum() const { return id; }
};
struct LLVOAvatar
{
    Joint root;
    std::vector<Joint*> bones;
    auto* getRootJoint() { return &root; }
    const auto& getSkeleton() { return bones; }
    bool isDead() const { return false; }
    bool isControlAvatar() const { return false; }
    bool isUIAvatar() const { return false; }
};
#include "llcompositeperson.h"

static void check(bool valid)
{
    if (!valid) throw std::runtime_error("composite person regression");
}

int main()
{
    using llcomposite::appendPerson;
    int mode, cases=0;
    while (std::cin>>mode)
    {
        LLVOAvatar avatar;
        Transform seat;
        avatar.root.x.q = {{0,0,.6f,.8f}};
        if (mode) avatar.root.x.p = {{123,48,3576}};
        if (mode==2)
        {
            seat = avatar.root.x;
            avatar.root.x.parent = &seat;
            avatar.root.x.p = {{.5f,-.25f,1.f}};
            avatar.root.x.q = {{0,0,0,1}};
        }
        std::array<Joint,133> joints;
        for (Joint& j : joints)
        {
            int parent;
            std::cin >> j.name >> parent;
            check(bool(std::cin));
            j.parent = parent<0 ? &avatar.root : avatar.bones.at(parent);
            j.x.parent = j.parent->getXform();
            j.id = int(avatar.bones.size());
            avatar.bones.push_back(&j);
            for (float& x : j.x.p.mV) std::cin >> x;
            for (float& x : j.x.q.mQ) std::cin >> x;
            for (float& x : j.x.s.mV) std::cin >> x;
            for (float& x : j.end.mV) std::cin >> x;
        }
        llcomposite::person::Vertices vertices{{1,2,3}};
        llcomposite::person::Indices indices{0,0,0};
        check(appendPerson(avatar,vertices,indices));
        check(vertices.size()==1911 && indices.size()==11163);
        for (unsigned i=1;i<vertices.size();++i)
            for (float x : vertices[i])
            {
                float expected;
                std::cin >> expected;
                check(std::cin && expected==x);
            }
        for (unsigned i=3;i<indices.size();++i)
        {
            U32 expected;
            std::cin >> expected;
            check(std::cin && indices[i]==expected+1);
        }
        check(appendPerson(avatar,vertices,indices));
        for (unsigned i=1;i<1911;++i) check(vertices[i+1910]==vertices[i]);
        for (unsigned i=3;i<11163;++i) check(indices[i+11160]==indices[i]+1910);
        const auto v = vertices;
        const auto t = indices;
        auto rejected = [&] {
            check(!appendPerson(avatar,vertices,indices) && vertices==v && indices==t);
        };
        avatar.bones[6] = nullptr;
        rejected();
        avatar.bones[6] = &joints[6];
        joints[8].x.s.mV[0] = std::numeric_limits<float>::quiet_NaN();
        rejected();
        joints[8].x.s.mV[0] = 1.f;
        joints[107].name = "invalid";
        rejected();
        joints[107].name = "mHipRight";
        // Collapsed right heel fails in the last shell, after emission.
        joints[110].x.p = {};
        rejected();
        ++cases;
    }
    check(cases>0 && std::cin.eof());
    std::cout << cases << " poses matched 1910 vertices and 11160 indices each, batch and rollback passed\n";
}
