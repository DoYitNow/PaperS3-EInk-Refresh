#pragma once
#include <cstddef>
#include <cstdint>

namespace yit::epd {

inline constexpr size_t bestFrameBytes=960u*540/2;

// LGFX gray sprites store the even pixel in the high nibble. epdiy stores
// it in the low nibble. An even logical row range owns whole native bytes
// in both orientations, so header/footer strips can overlay a cached body.
inline bool copyBestRows(uint8_t* native,const uint8_t* source,size_t stride,
                         int width,int height,uint8_t rotation,int firstRow,int endRow) {
  if(!native || !source || rotation>7 ||
      width!=((rotation&1)?540:960) || height!=((rotation&1)?960:540) ||
      stride<size_t(width)/2 || stride>size_t(PTRDIFF_MAX)/size_t(height) ||
      firstRow<0 || endRow<firstRow || endRow>height || ((firstRow|endRow)&1)) return false;
  if(firstRow==endRow) return true;
  const bool transpose=rotation&1;
  const bool flipX=(0xc6&(1u<<rotation))!=0;
  const bool flipY=(0x9c&(1u<<rotation))!=0;
  if(!transpose) {
    const int first=flipY?height-endRow:firstRow;
    const int end=flipY?height-firstRow:endRow;
    for(int y=first;y<end;++y) {
      const auto* row=source+size_t(flipY?539-y:y)*stride;
      auto* out=native+size_t(y)*480;
      for(int pair=0;pair<480;++pair) {
        const uint8_t pixels=row[flipX?479-pair:pair];
        out[pair]=flipX?pixels:uint8_t((pixels>>4)|(pixels<<4));
      }
    }
    return true;
  }
  // Work on cache-sized tiles. A full-height column walk otherwise revisits
  // hundreds of separate PSRAM cache lines for each output row in portrait.
  constexpr int tile=32;
  const int first=flipX?height-endRow:firstRow;
  const int end=flipX?height-firstRow:endRow;
  const ptrdiff_t rowStep=flipX?-ptrdiff_t(stride):ptrdiff_t(stride);
  for(int top=0;top<540;top+=tile) {
    const int bottom=top+tile<540?top+tile:540;
    for(int left=first;left<end;left+=tile) {
      const int right=left+tile<end?left+tile:end;
      for(int y=top;y<bottom;y+=2) {
        const size_t column=size_t(flipY?539-y:y)/2;
        auto* upper=native+size_t(y+int(flipY))*480;
        auto* lower=native+size_t(y+int(!flipY))*480;
        ptrdiff_t offset=ptrdiff_t(flipX?959-left:left)*ptrdiff_t(stride)+ptrdiff_t(column);
        for(int pair=left/2;pair<right/2;++pair,offset+=2*rowStep) {
          const uint8_t a=source[offset],b=source[offset+rowStep];
          upper[pair]=uint8_t((a>>4)|(b&0xf0));
          lower[pair]=uint8_t((a&0x0f)|(b<<4));
        }
      }
    }
  }
  return true;
}

inline bool copyBestFrame(uint8_t* native,const uint8_t* source,size_t stride,
                          int width,int height,uint8_t rotation) {
  return copyBestRows(native,source,stride,width,height,rotation,0,height);
}

inline uint8_t nativeRotation(uint8_t rotation,uint8_t offset) {
  return ((rotation+offset)&3)|((rotation&4)^(offset&4));
}

} // namespace yit::epd
