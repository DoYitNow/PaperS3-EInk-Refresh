#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { int x,y,width,height; } EpdRect;
#define RENDER_METHOD_I2S
static int min(int a, int b) { return a<b?a:b; }
static int max(int a, int b) { return a>b?a:b; }
/* DIFFERENCE_IMPLEMENTATION */
int main(void) {
    _Alignas(16) uint8_t before[32]={0}, after[32]={0}, diff[64], columns[16];
    bool dirty[2];
    for (int left=0; left<32; ++left) for (int right=left; right<32; ++right) {
        memset(after,0,sizeof after);
        after[left/2] |= 15<<(4*(left%2));
        after[16+right/2] |= 15<<(4*(right%2));
        EpdRect area=epd_difference_image_base(after,before,(EpdRect){0,0,32,2},
                                                32,2,diff,dirty,columns);
        assert(area.x==left && area.width==right-left+1 && area.y==0 && area.height==2);
        assert(diff[left]==0xf0 && diff[32+right]==0xf0 && dirty[0] && dirty[1]);
    }
    puts("PASS: both nibble parities on each edge of the dirty region");
}
