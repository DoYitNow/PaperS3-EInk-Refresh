#include "epd/BestFrame.h"
#include <papers3_typing.h>
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <utility>
#include <vector>

static void testTypingDamage() {
  for(unsigned from=0;from<256;++from) for(unsigned to=0;to<256;++to) {
    auto endpoint=[](unsigned gray) { return gray==0 || gray==15; };
    const uint8_t old=from,next=to;
    const auto damage=papers3::typingDamage(&next,&old,1,1);
    const bool expected=((from&15)==(to&15) || (endpoint(from&15) && endpoint(to&15))) &&
        ((from>>4)==(to>>4) || (endpoint(from>>4) && endpoint(to>>4)));
    assert(damage.binary==expected && damage.endRow==1 && damage.firstRow==(from==to?1:0));
  }
  const uint8_t old[10]={0x57,0xff,0x55,0,0x57,0,0x55,0xf0,0x57,0xff};
  uint8_t next[10];
  std::copy_n(old,10,next);
  next[3]=0x0f;next[7]=0;
  auto damage=papers3::typingDamage(next,old,2,5);
  assert(damage.firstRow==1 && damage.endRow==4 && damage.binary);
  next[4]=0x77;
  damage=papers3::typingDamage(next,old,2,5);
  assert(damage.firstRow==1 && damage.endRow==4 && !damage.binary);
}

static std::pair<int,int> logicalPoint(int x,int y,unsigned rotation) {
  switch(rotation) {
    case 0: return {x,y};
    case 1: return {y,959-x};
    case 2: return {959-x,539-y};
    case 3: return {539-y,x};
    case 4: return {x,539-y};
    case 5: return {y,x};
    case 6: return {959-x,y};
    default:return {539-y,959-x};
  }
}

int main() {
  testTypingDamage();
  constexpr size_t guard=37,nativeBytes=960*540/2;
  for(unsigned rotation=0;rotation<8;++rotation) {
    const int width=(rotation&1)?540:960,height=(rotation&1)?960:540;
    const size_t stride=width/2+7;
    std::vector<uint8_t> source(stride*height,0xaa),actual(nativeBytes+guard*2,0xcd),expected=actual;
    for(int y=0;y<height;++y) for(int x=0;x<width;++x) {
      // A non-symmetric pattern exposes reversed rows, transposition and nibble order.
      const uint8_t gray=((x*7+y*11+(x/13)*3+(y/17)*5)^((x+y)/19))&15;
      auto& byte=source[y*stride+x/2];
      if(x&1) byte=(byte&0xf0)|gray; else byte=(byte&15)|(gray<<4);
    }
    const auto original=source;
    for(int y=0;y<540;++y) for(int x=0;x<960;++x) {
      const auto pos=logicalPoint(x,y,rotation);
      const uint8_t byte=source[pos.second*stride+pos.first/2];
      const uint8_t gray=(pos.first&1)?byte&15:byte>>4;
      auto& native=expected[guard+y*480+x/2];
      // Native epdiy stores the even pixel in the low nibble.
      if(x&1) native=(native&15)|(gray<<4);else native=(native&0xf0)|gray;
    }
    assert(yit::epd::copyBestFrame(actual.data()+guard,source.data(),stride,width,height,rotation));
    assert(actual==expected && source==original);
    auto sliced=std::vector<uint8_t>(actual.size(),0xcd);
    assert(yit::epd::copyBestRows(sliced.data()+guard,source.data(),stride,width,height,rotation,108,height-48));
    for(int y=0;y<540;++y) for(int x=0;x<960;x+=2) {
      const int row=logicalPoint(x,y,rotation).second;
      const size_t at=guard+y*480+x/2;
      assert(sliced[at]==(row>=108 && row<height-48?expected[at]:0xcd));
    }
    assert(yit::epd::copyBestRows(sliced.data()+guard,source.data(),stride,width,height,rotation,0,108));
    assert(yit::epd::copyBestRows(sliced.data()+guard,source.data(),stride,width,height,rotation,height-48,height));
    assert(sliced==expected);
    assert(!yit::epd::copyBestRows(sliced.data()+guard,source.data(),stride,width,height,rotation,1,108));
    assert(!yit::epd::copyBestFrame(actual.data()+guard,source.data(),width/2-1,width,height,rotation));
    assert(!yit::epd::copyBestFrame(actual.data()+guard,source.data(),stride,height,width,rotation));
    assert(!yit::epd::copyBestFrame(nullptr,source.data(),stride,width,height,rotation));
    assert(!yit::epd::copyBestFrame(actual.data()+guard,nullptr,stride,width,height,rotation));
    assert(actual==expected);
  }
  std::array<uint8_t,1> tiny{};
  assert(!yit::epd::copyBestFrame(tiny.data(),tiny.data(),1,1,1,8));
  puts("PASS: all eight Best grayscale orientations, every pixel against independent coordinates, padded stride, nibble order, native body/overlay composition and guard ranges");
}
