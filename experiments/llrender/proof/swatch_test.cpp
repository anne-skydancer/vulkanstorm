// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/newview/render_extract/swatch_source.h"
#include <iostream>

using namespace render_extract;

int main()
{
    const auto require = [](bool ok,const char* why)
    {
        if (!ok) throw std::runtime_error(why);
    };
    SwatchCache<unsigned,2> store;
    SwatchRevision revision{37,1,2,2,4};
    auto read = [&]{ return revision; };
    Bytes source{1,2,3,4, 5,6,7,8, 9,10,11,12, 13,14,15,16};
    auto put = [&](unsigned id){
        store.replace(id,revision,source.data(),static_cast<int>(source.size()));
    };
    put(1);
    const auto* pixels=store.find(1,read);
    require(pixels && pixels->size()==swatchBytes,"missing RGBA");
    const auto sample = *pixels;
    for (Word y=0;y<swatchSide;++y)
        for (Word x=0;x<swatchSide;++x)
            for (Word channel=0;channel<4;++channel)
                require(sample[4*(y*swatchSide+x)+channel]==
                    source[4*(2*(y/(swatchSide/2))+x/(swatchSide/2))+channel],"row order or alpha");
    source[0]=50;
    require(store.find(1,read)->front()==1,"borrowed raw pixels");
    put(1);
    require(store.find(1,read)->front()==50 && sample.front()==1,"mutated sample on replacement");
    // Redundant uploads never publish. A failed or pending worker retires
    // the previous key before the GL metadata can change on that thread.
    store.forget(1);
    bool touched=false;
    require(!store.find(1,[&]{ touched=true; return revision; }) && !touched,"read from pending worker");
    put(1);
    ++revision.discard;
    require(!store.find(1,read),"stale mip level");
    --revision.discard;
    require(!store.find(1,read),"stale revision returned");
    put(1);
    ++revision.name;
    require(!store.find(1,read),"stale texture name");
    put(1);
    store.replace(1,revision,source.data(),15);
    require(!store.find(1,read),"short replacement");
    put(1);
    store.replace(1,revision,nullptr,16);
    require(!store.find(1,read),"null replacement");
    revision={32,0,128,64,3};
    source.resize(3*128*64);
    for (int i=0;i<128*64;++i) source[i*3]=static_cast<std::uint8_t>(i%128);
    put(1);
    auto rgb=store.find(1,read);
    require(rgb && rgb->front()==1 && (*rgb)[4*63]==127 && rgb->back()==255,"RGB centre and padding");
    put(2);
    require(store.find(1,read)!=nullptr,"missing recent image");
    put(3);
    require(!store.find(2,read) && store.find(1,read) && store.find(3,read),"eviction order");
    store.clear();
    require(!store.find(1,read) && !store.find(3,read),"retained past stop");
    std::cout << "PASS. RGB/RGBA sampling, ownership, stale revisions, upload retirement and capacity.\n";
}
