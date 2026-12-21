#include "YitBestEPD.h"
#include <assert.h>
#include <stdio.h>

extern const uint8_t _binary_balanced_bin_start[];
extern const uint8_t _binary_typing_bin_start[];
extern const uint8_t _binary_typing_binary_bin_start[];

static int rows;
static bool consume(void *user, int scan, int row, const uint8_t *out, size_t n) {
    const YitFrame *f = user;
    assert(n == 2 && scan == rows/6 && row == rows%6);
    int p = scan;
    if (f->typing) {
        if (f->after[0] == 0xf0) p += 15;
    } else {
        p = scan == 39 ? 37 : scan - (f->reverse ? 2-row/2 : row/2);
        if (p >= 37 && scan != 39) p = -1;
    }
    const uint8_t *table = f->typing ? _binary_typing_bin_start : f->table;
    int code = p < 0 ? 0 : yit_pulse(table+p*64,15,f->after[0]&15);
    assert(out[0] == (row%2 ? 0 : code) && !out[1]);
    ++rows;
    return true;
}
static bool fail(void *user, int scan, int row, const uint8_t *out, size_t n) {
    (void)user; (void)out; (void)n;
    ++rows;
    return scan != 1 || row != 3;
}
static void test_stream(void) {
    uint8_t old[18], next[18], scratch[10];
    memset(old,255,sizeof old);
    memcpy(next,old,sizeof old);
    YitFrame f={old,next,_binary_balanced_bin_start,38*64,5,6,3,1,false,false,false};
    assert(yit_stream(&f,scratch,10,consume,&f)==YIT_SKIPPED && !rows);
    next[0]=next[6]=next[12]=0xf0;
    assert(yit_stream(&f,scratch,9,consume,&f)==YIT_INVALID);
    assert(yit_stream(&f,scratch,10,consume,&f)==YIT_SENT && rows==6*40);
    rows=0; f.reverse=true;
    assert(yit_stream(&f,scratch,10,consume,&f)==YIT_SENT && rows==6*40);
    rows=0; f.bands=1; f.typing=true; f.allowPrefixTrim=true;
    assert(yit_stream(&f,scratch,10,consume,&f)==YIT_SENT && rows==6*23);
    rows=0; next[0]=next[6]=next[12]=0xf7;
    assert(yit_stream(&f,scratch,10,consume,&f)==YIT_SENT && rows==6*38);
    rows=0;
    assert(yit_stream(&f,scratch,10,fail,&f)==YIT_FAILED && rows==10);
    assert(old[0]==255 && next[0]==0xf7);
}

int main(void) {
    test_stream();
    assert(yit_scan_count(38,12,2) == 43);
    assert(yit_scan_count(38,12,1) == 49);
    assert(yit_scan_count(38,12,12) == 38);
    assert(!yit_scan_count(38,12,0) && !yit_scan_count(0,1,1));
    assert(yit_band_phase(38,12,2,false,43,0) == -1);
    for (int n=1; n<=17; ++n) for (int g=1; g<=n; ++g)
    for (int rev=0; rev<=1; ++rev) for (int b=0; b<n; ++b) {
        int expected=0, scans=yit_scan_count(38,n,g);
        for (int s=0; s<scans; ++s) {
            int p=yit_band_phase(38,n,g,rev,s,b);
            if (p>=0) { assert(p==expected); ++expected; }
            if (s==scans-1) assert(p==37);
        }
        assert(expected==38);
    }
    const uint8_t *lut=_binary_balanced_bin_start;
    assert(yit_binary_prefix(lut,38)==15);
    for (int p=0; p<38; ++p) for (int a=0; a<16; ++a) for (int b=0; b<16; ++b) {
        const uint8_t before[]={a | (b<<4),0x45,0x9f}, after[]={b | (a<<4),0x45,0x20};
        uint8_t out[3]={255,255,255};
        const uint8_t mask[]={0xf3,0xff};
        for (int typing=0; typing<=1; ++typing) {
            const uint8_t *table=typing?_binary_typing_bin_start:lut;
            yit_render_row(out,before,after,5,lut+p*64,mask,typing);
            assert(out[2]==255 && (out[1]&252)==0);
            for (int x=0; x<5; ++x) {
                int from=(before[x/2]>>(4*(x%2)))&15;
                int to=(after[x/2]>>(4*(x%2)))&15;
                int i=256*p+16*to+from;
                int code=(table[i/4]>>(6-2*(i%4)))&3;
                assert(((out[x/4]>>(2*(x%4)))&3)==(x==1?0:code));
                if (typing && p>=15) assert(table[i/4]==_binary_typing_binary_bin_start[i/4-15*64]);
            }
        }
        yit_render_row(out,before,after,5,NULL,NULL,false);
        assert(out[0]==0 && out[1]==0 && out[2]==255);
    }
    assert(!yit_clean_due(false,9,0,24,1800,0,8000));
    assert(yit_clean_due(false,10,0,24,1800,0,8000));
    assert(!yit_clean_due(true,24,24,24,2500,59999,8000));
    assert(!yit_clean_due(true,24,24,24,2499,60000,8000));
    assert(!yit_clean_due(true,24,24,24,2500,60000,7999));
    assert(yit_clean_due(true,24,24,24,2500,60000,8000));
    puts("PASS: portable band order, packed rows, typing, masks, odd width, idle cleanup");
}
