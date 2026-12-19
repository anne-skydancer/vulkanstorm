// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/newview/llshadowbridge.h"
#include <cassert>
#include <iostream>

namespace
{
template<class T> struct Ref
{
    T* value = nullptr;
    T* get() const { return value; }
};
struct Drawable;
struct Object
{
    Ref<Drawable> mDrawable;
    bool dead=false;
    bool isDead() const { return dead; }
};
struct Group
{
    Drawable* current = nullptr;
    Group* getSpatialPartition() { return this; }
    Drawable* asBridge() { return current; }
};
struct Drawable
{
    bool proxy=false, dead=false, root=true, active=false;
    Ref<Object> object;
    Drawable* mDrawable=nullptr;
    Drawable* bridge=nullptr;
    Group* group=nullptr;
    bool isSpatialBridge() const { return proxy; }
    bool isDead() const { return dead; }
    bool isRoot() const { return root; }
    Ref<Object> getVObj() const { return object; }
    Drawable* getSpatialBridge() const { return bridge; }
    Group* getSpatialGroup() const { return group; }
};
}

int main()
{
    using namespace llprojectorpool;
    using namespace llshadowbridge;
    Drawable owner,bridge,child;
    Object object{{&owner}},other;
    Group group{&bridge};
    bridge.proxy=true;
    bridge.mDrawable=&owner;
    owner.bridge=&bridge;
    owner.object.value=&object;
    owner.group=&group;
    owner.active=true;
    auto resolve=[&] { return activityOwner(&bridge,&object,&object); };
    assert(resolve()==&owner && activityOwner(&child,&other,&object)==&child);
    assert(!activityOwner(&bridge,&object,&other));
    for (bool* dead : {&object.dead,&owner.dead,&bridge.dead})
    {
        *dead=true;
        assert(!resolve());
        *dead=false;
    }
    owner.root=false; assert(!resolve()); owner.root=true;
    owner.object.value=&other; assert(!resolve()); owner.object.value=&object;
    owner.group=nullptr; assert(!resolve()); owner.group=&group;
    group.current=nullptr; assert(!resolve()); group.current=&bridge;
    bridge.mDrawable=&child; assert(!resolve()); bridge.mDrawable=&owner;
    owner.bridge=nullptr; assert(!resolve()); owner.bridge=&bridge;
    object.mDrawable.value=nullptr; assert(!resolve()); object.mDrawable.value=&owner;
    for (ObjectFlags flags : {ObjectFlags{false,true},ObjectFlags{true,false}})
    {
        bool prior=false, old=false;
        unsigned pushed=0, oldPushed=0;
        for (int i=0; i<128; ++i)
        {
            auto* source=i%2 ? &bridge : &owner;
            auto* root=activityOwner(source,&object,&object);
            assert(root==&owner);
            pushed+=!skip(flags,flags,root->active,false,prior);
            oldPushed+=!skip(flags,flags,source->active,false,old);
        }
        assert(pushed==1 && oldPushed==128 && prior);
        assert(!skip(flags,flags,true,true,prior)); // active fixture
        assert(!skip(flags,flags,false,false,prior) && !prior); // re-entry
        assert(!skip(flags,flags,false,false,prior)); // stationary mover edited
        assert(!skip(flags,flags,true,false,prior) && prior); // real reactivation
        assert(skip(flags,flags,true,false,prior));
        assert(layerTransition({},flags)); // server transition remains independent
    }
    // Ordinary drawables must retain the old rule for all flag combinations.
    for (unsigned i=0;i<128;++i)
    {
        const ObjectFlags obj{bool(i&1),bool(i&2)}, root{bool(i&4),bool(i&8)};
        const bool active=i&16, fixture=i&32;
        bool history=i&64;
        const bool change=(i&15) && active!=history;
        const bool expected=!change && hookSkips(obj,root,active,fixture);
        const bool expectedHistory=change ? active : history;
        assert(skip(obj,root,active,fixture,history)==expected && history==expectedHistory);
    }
    std::cout << "Root and bridge events 128 -> 1 push. Fixtures, detached bridges, transitions and 128 ordinary states passed\n";
}
