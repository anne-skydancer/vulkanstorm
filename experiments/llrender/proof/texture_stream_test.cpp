// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/texture_stream.h"
#include <iostream>
#include <string>
#ifdef STREAM_GL
#include "../gl46/context_win32.h"
#include "../gl46/timeline.h"
#include "../gl46/upload_ring.h"
#endif

namespace
{
using namespace render;
using namespace render::texture;
#define check(...) do { if (!(__VA_ARGS__)) throw std::runtime_error("texture test line "+std::to_string(__LINE__)); } while (false)

constexpr Key key{7,1};
constexpr Request low{key,1,3,2,1,1,Space::srgb};
constexpr Request high{key,2,3,2,0,2,Space::srgb};
constexpr std::array<uint8_t,4> pixel{1,2,3,4};
void host()
{
    Stream s(2,32);
    auto invalid=low;
    invalid.levels=2;
    check(!s.request(invalid));
    invalid={key,3,UINT32_MAX,UINT32_MAX,0,1,Space::linear};
    check(!s.request(invalid));
    check(s.request(low) && s.accept(low,1,4,pixel) && !s.accept(low,1,4,pixel));
    check(!s.submit(low,{1,1},{2,1}) && !s.submit(low,{2,1},{1,1}));
    check(s.submit(low,{2,1},{2,1}) && !s.lookup(key));
    check(s.complete({2,1}).empty());
    check(s.request(high) && !s.request(low) && !s.accept(low,1,4,pixel));
    check(s.accept(high,1,4,pixel) && s.ready(high).empty() && !s.submit(high,{2,2},{2,2}));
    check(s.bytes()==32 && !s.request({{8,1},1,1,1,0,1,Space::linear}));
    std::vector<uint8_t> rows(27,8);
    invalid=high;
    invalid.space=Space::linear;
    check(!s.accept(invalid,0,15,rows) && !s.accept(high,2,15,rows));
    check(!s.accept(high,0,11,rows) && !s.accept(high,0,SIZE_MAX,rows) && !s.accept(high,0,16,rows));
    rows[12]=rows[14]=255;
    check(s.accept(high,0,15,rows));
    rows.clear();
    check(s.ready(high)[0]==std::vector<uint8_t>(24,8));
    check(!s.submit(high,{2,1},{2,2}) && s.submit(high,{2,2},{2,2}));
    check(s.pin(key,{2,5})->image==Handle{2,1});
    check(s.pin(key,{2,3})->image==Handle{2,1});
    check(s.complete({2,2}).empty() && s.lookup(key)->request==high && s.bytes()==32);
    check(!s.pin(key,{1,9}) && !s.pin(key,{2,2}));
    check(s.complete({2,4}).empty() && s.complete({2,5})==std::vector<Handle>{{2,1}});
    auto abandoned=low;
    abandoned.revision=3;
    check(s.request(abandoned) && s.cancel(abandoned) && !s.accept(abandoned,1,4,pixel));
    check(!s.request(abandoned) && s.lookup(key)->request==high);
    ++abandoned.revision;
    check(s.request(abandoned) && s.accept(abandoned,1,4,pixel) && s.submit(abandoned,{2,3},{2,6}));
    check(s.cancel(abandoned) && s.bytes()==32 && s.lookup(key)->request==high);
    check(s.complete({2,6})==std::vector<Handle>{{2,3}} && s.lookup(key)->request==high);
    check(s.evict(key) && s.complete({2,6})==std::vector<Handle>{{2,2}} && !s.bytes());
    ++abandoned.revision;
    check(s.request(abandoned) && s.accept(abandoned,1,4,pixel) && s.submit(abandoned,{2,4},{2,7}));
    auto next=low;
    ++next.recipient.generation;
    check(s.request(next) && !s.accept(abandoned,1,4,pixel) && !s.evict(key));
    check(s.complete({2,7})==std::vector<Handle>{{2,4}} && !s.lookup(next.recipient));
    check(s.evict(next.recipient) && s.bytes()==0);
    bool rejected=false;
    std::thread worker([&]{
        try { s.request(low); }
        catch (const std::logic_error&) { rejected=true; }
    });
    worker.join();
    check(rejected);
    try { s.complete({1,9}); check(false); } catch (const std::logic_error&) {}
    try { s.complete({2,6}); check(false); } catch (const std::logic_error&) {}
}
#ifdef STREAM_GL
void native(gl46::Context& gl,bool coherent)
{
    gl46::Timeline timeline(gl);
    gl46::UploadRing<gl46::Context> ring(gl,72,3,4,coherent);
    Stream stream(1,216);
    std::array<GLuint,4> images{};
    gl.CreateTextures(GL_TEXTURE_2D,4,images.data());
    for (unsigned i=0; i<4; ++i)
    {
        if (i==3)
        {
            check(!ring.begin(0) && ring.blockingSerial()==1);
            timeline.wait(3);
            check(stream.complete({1,3})==std::vector<Handle>{{1,1},{1,2}});
            glDeleteTextures(2,images.data());
            check(stream.pin(key,{1,5})->image==Handle{1,3});
        }
        const auto tex=images[i];
        const Request r{key,i+1,5,3,0,3,i%2 ? Space::linear : Space::srgb};
        check(stream.request(r));
        gl.TextureStorage2D(tex,3,r.space==Space::srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8,5,3);
        for (auto m:{2u,0u,1u})
        {
            const auto pitch=extent(r.width,m)*4+3;
            const auto height=extent(r.height,m);
            std::vector<uint8_t> pixels(pitch*height,255);
            for (unsigned y=0;y<height;++y)
                for (unsigned x=0;x<pitch-3;++x) pixels[y*pitch+x]=uint8_t(i*50+m*7+y*20+x);
            check(stream.accept(r,m,pitch,pixels));
        }
        check(ring.begin(timeline.completed()));
        std::vector<size_t> offsets;
        for (auto& level:stream.ready(r)) offsets.push_back(ring.push(level.data(),level.size()));
        ring.publish(GL_PIXEL_BUFFER_BARRIER_BIT);
        gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER,ring.buffer());
        glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
        for (unsigned m=0;m<3;++m)
            gl.TextureSubImage2D(tex,m,0,0,extent(r.width,m),extent(r.height,m),GL_RGBA,GL_UNSIGNED_BYTE,
                                 reinterpret_cast<const void*>(offsets.at(m)));
        gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
        timeline.submit();
        ring.seal(timeline.submitted());
        check(stream.submit(r,{1,i+1},{1,timeline.submitted()}));
    }
    timeline.wait(4);
    check(stream.complete({1,4}).empty() && stream.lookup(key)->image==Handle{1,4});
    for (unsigned i:{2u,3u})
        for (unsigned m=0;m<3;++m)
        {
            const auto row=extent(5,m)*4;
            std::vector<uint8_t> data(row*extent(3,m));
            gl.GetTextureImage(images[i],m,GL_RGBA,GL_UNSIGNED_BYTE,GLsizei(data.size()),data.data());
            for (unsigned n=0;n<data.size();++n)
                check(data[n]==uint8_t(i*50+m*7+(n/row)*20+n%row));
        }
    timeline.submit();
    timeline.wait(5);
    check(stream.complete({1,5})==std::vector<Handle>{{1,3}});
    glDeleteTextures(1,&images[2]);
    check(stream.evict(key) && stream.complete({1,5})==std::vector<Handle>{{1,4}});
    glDeleteTextures(1,&images[3]);
    check(ring.close(5) && !stream.bytes() && !gl.errors && glGetError()==GL_NO_ERROR);
}
#endif
}
int main()
{
    host();
    std::cout<<"host ok\n";
#ifdef STREAM_GL
    gl46::Context context;
    std::cout<<glGetString(GL_RENDERER)<<'\n'<<glGetString(GL_VERSION)<<'\n';
    native(context,false);
    native(context,true);
    std::cout<<"gl ok\n";
#endif
}
