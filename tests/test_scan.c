#include <assert.h>
#include "papers3_binary.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define IRAM_ATTR
#define pdFALSE 0
#define pdTRUE 1
#define pdMS_TO_TICKS(ms) (ms)
#define EPD_DRAW_SCAN_FAILED 0x800
#define ESP_LOGE(...) ((void)0)
#define SCAN_ALIGNMENT 64
#define DMA_CHUNK_BYTES 4032
#define DMA_DESCRIPTOR_BUFFER_OWNER_DMA 1
enum { width=960, height=540, rows=544, pitch=241, alignment=64,
       size=(rows*pitch+63)/64*64, count=(size+4031)/4032 };

typedef struct descriptor {
    struct {size_t size,length; int owner;} dw0;
    uint8_t *buffer;
    struct descriptor *next;
} dma_descriptor_t;
static dma_descriptor_t descriptors[2][count+1];
static _Alignas(64) uint8_t scan[2][size+alignment], snapshot[size+alignment];
static struct {uint8_t *scan_buffer[2]; int line_bytes,dummy_bytes; size_t scan_bytes,num_dma_nodes;
               dma_descriptor_t *dma_nodes[2];} lcd={{scan[0],scan[1]},240,1,size,count,{descriptors[0],descriptors[1]}};

typedef int BaseType_t;
enum { MODE_GC16=2, MODE_GL16=5, MODE_PACKING_1PPB_DIFFERENCE=64 };
typedef struct {int phases; const uint8_t *luts;} EpdWaveformPhases;
static uint8_t phase_bytes[44*64];
const uint8_t _binary_black_clean_bin_start[64]={0};
static EpdWaveformPhases waveform_phases={44,phase_bytes};
static const EpdWaveformPhases *ranges[]={&waveform_phases};
typedef struct {const EpdWaveformPhases **range_data;} Mode;
static Mode mode={ranges};
static Mode *modes[]={&mode};
typedef struct {Mode **mode_data;} Waveform;
static Waveform waveform={modes};
static _Alignas(16) uint8_t plan[241*height];
static bool bands;
static int frame;
static uint32_t wave[12][256];

typedef struct {int frame_done, error, current_frame, cycle_frames, lines_total, display_width;
    int display_height,mode,waveform_index,waveform_range; Waveform *waveform; uint8_t *binary_groups; int conversion_lut_size;
    bool *drawn_lines;
    uint8_t *scan_line,*conversion_lut,*line_mask;
    void (*lut_lookup_func)(const uint32_t *,uint8_t *,const uint8_t *,uint32_t);
    struct {int y;} area;
} RenderContext_t;
static _Alignas(16) uint8_t diff[height][width], mask[240], lut[1];
static _Alignas(16) uint8_t scratch[240];
static bool dirty[height], timeout;
static int phases, signaled, enabled, stops, active=-1, overlap_checks;
static int flush_failure=-1;
static uint32_t now;
static struct {uint32_t prepareUs, waitUs, scanUs, phases, binaryRows, totalRows, firstScanAtUs;} papers3_timing;
static uint32_t esp_timer_get_time(void){return ++now;}
static bool (*callback)(void *);
static void *callback_arg;
static bool late_completion;
static void epd_lcd_frame_done_cb(bool (*fn)(void *),void *arg){
    // VSYNC wins the callback lock just as the task cancels a timed-out scan.
    if (!fn && late_completion && callback) {
        late_completion=false;
        assert(callback(callback_arg));
    }
    callback=fn;
    callback_arg=arg;
}
static void xSemaphoreGiveFromISR(int sem,int *woken){ (void)sem;*woken=1;signaled=1; }
static void portYIELD_FROM_ISR(void){}
static int xSemaphoreTake(int sem,int ms){ (void)sem;assert(ms==0||ms==200);if(ms && active>=0 && !timeout) callback(callback_arg);int value=signaled;signaled=0;return value; }
static void epd_lcd_stop_frame(void){assert(active>=0);assert(!memcmp(snapshot,scan[active],sizeof(snapshot)));active=-1;++stops;}
static void epd_set_mode(int enable){enabled=enable;}
static void get_buffer_params(RenderContext_t *ctx,int *stride,const uint8_t **first,int *min_y,int *max_y,int *packing) {
    (void)ctx;*stride=width;*first=diff[0];*min_y=0;*max_y=height;*packing=1;
}
static bool inactive(int band){return bands && (frame < band/2 || (band+frame)%11==0);}
static uint8_t drive(int band,int value){
    if (inactive(band)) return 0;
    int phase=(value==0 || value==15 || value>=240) ? (frame%2 + frame/7) : frame;
    return ((value^(value>>4)) * (1+phase) + phase + band) & 3;
}
static const uint8_t* papers3_scan_lut(int band,const uint8_t *uniform) {
    if (!bands) return uniform;
    return inactive(band) ? NULL : (const uint8_t*)wave[band];
}
static void prepare_context_for_next_frame(RenderContext_t *ctx){
    frame=ctx->current_frame;
    for (int band=0;band<12;band++) for (int code=0;code<256;code++) wave[band][code]=drive(band,code);
    ctx->conversion_lut=(uint8_t*)wave[0];
}
static uint8_t expected_byte(int y,int x){
    int band=bands ? y/45 : 0;
    uint8_t out=0;
    for(int k=0;k<4;k++) out|=drive(band,diff[y][4*x+k])<<(2*k);
    return out;
}
static void lookup(const uint32_t *line,uint8_t *out,const uint8_t *wf,uint32_t w) {
    assert(w==width && ((uintptr_t)line%16)==0 && ((uintptr_t)out%16)==0);
    int y=((uintptr_t)line-(uintptr_t)diff)/width;
    for (int i=0;i<240;i++) out[i]=expected_byte(y,i);
}
static void epd_apply_line_mask_VE(uint8_t *out,const uint8_t *m,int bytes) {
    assert(((uintptr_t)out%16)==0 && ((uintptr_t)m%16)==0 && bytes%16==0);
    for(int i=0;i<bytes;i++) out[i]&=m[i];
}
static bool epd_lcd_flush_frame(int slot) {
    assert(slot!=active);
    if(active>=0) {assert(!memcmp(snapshot,scan[active],sizeof(snapshot)));++overlap_checks;}
    return flush_failure!=phases;
}
static bool epd_lcd_start_frame(int slot) {
    assert(active==-1 && slot==(phases&1));
    if (bands && !phases) {
        assert(papers3_timing.binaryRows>0 && papers3_timing.binaryRows<=90);
        for (int y=90;y<height;y++) assert(plan[240*height+y]==0);
    }
    active=slot;
    memcpy(snapshot,scan[slot],sizeof(snapshot));
    assert(enabled && callback);
    ++phases;
    for(int y=0;y<rows;y++) {
        assert(scan[slot][y*pitch]==0);
        for(int x=0;x<240;x++) {
            uint8_t expected=y<height && dirty[y] ? expected_byte(y,x) & mask[x] : 0;
            assert(scan[slot][y*pitch+x+1]==expected);
        }
    }
    for(int i=rows*pitch;i<size+alignment;i++) assert(scan[slot][i]==0);

    return true;
}

/* SCAN_IMPLEMENTATION */

int main(void) {
    uint8_t classes[256];
    papers3_binary_classes(classes, 255);
    for (int group=0;group<256;group++) {
        uint8_t bytes[4], slow, fast;
        for (int i=0;i<4;i++) {
            int code=(group>>(2*i))&3;
            bytes[i]=(code&1 ? 0x0f : 0) | (code&2 ? 0xf0 : 0);
        }
        uint32_t word;
        memcpy(&word,bytes,4);
        assert(papers3_binary_encode(bytes,classes,&slow) && slow==group);
        assert(papers3_binary_encode_word(word,&fast) && fast==slow);
        for (int i=0;i<4;i++) for (int gray=0;gray<256;gray++) {
            if (classes[gray]!=255) continue;
            uint32_t changed=(word&~(255u<<(8*i)))|((uint32_t)gray<<(8*i));
            assert(!papers3_binary_encode_word(changed,&fast));
        }
    }
    for(int slot=0;slot<2;slot++){
    mount_scan_nodes(slot);
    size_t offset=0;
    dma_descriptor_t *n=descriptors[slot];
    for(int i=0;i<count;i++,n=n->next) {
        assert(n==&descriptors[slot][i] && n->dw0.owner==DMA_DESCRIPTOR_BUFFER_OWNER_DMA);
        assert(n->buffer==scan[slot]+offset && n->dw0.size==n->dw0.length);
        assert(n->dw0.length%64==0 && n->dw0.length<=4092 && n->dw0.length>0);
        offset+=n->dw0.length;
    }
    assert(offset==size && n->next==n && n->buffer==scan[slot]+size && n->dw0.length==64);
    }
    for(int x=0;x<240;x++) mask[x]=(x*23)&255;
    for(int y=0;y<height;y++) {
        dirty[y]=y%7!=3;
        for(int x=0;x<width;x++) diff[y][x]=(x+17*y)&255;
    }
    RenderContext_t ctx={.frame_done=1,.cycle_frames=44,.lines_total=rows,.display_width=width,
        .drawn_lines=dirty,.scan_line=scratch,.conversion_lut=lut,.line_mask=mask,.lut_lookup_func=lookup};
    lcd_do_update(&ctx);
    assert(ctx.current_frame==44 && !ctx.error && !enabled && phases==44 && stops==44);
    assert(overlap_checks==43 && papers3_timing.phases==44 && papers3_timing.scanUs>0 && active==-1);
    assert(papers3_timing.firstScanAtUs>0 && papers3_timing.firstScanAtUs<scan_started);
    timeout=true;late_completion=true;ctx.current_frame=0;
    lcd_do_update(&ctx);
    assert(ctx.error==EPD_DRAW_SCAN_FAILED && !enabled && phases==45 && stops==45);
    assert(!late_completion && !signaled && callback==NULL);
    timeout=false;phases=0;flush_failure=1;ctx.current_frame=0;ctx.error=0;
    lcd_do_update(&ctx);
    assert(ctx.error==EPD_DRAW_SCAN_FAILED && phases==1 && active==-1 && stops==46);
    ctx.display_height=height;ctx.waveform=&waveform;ctx.binary_groups=plan;ctx.conversion_lut_size=1024;
    for(int scenario=0;scenario<4;scenario++){
        bool clean=scenario==2;
        bands=scenario==1;
        waveform_phases.luts=clean ? _binary_black_clean_bin_start : phase_bytes;
        ctx.mode=(scenario==3 ? MODE_GC16 : MODE_GL16)|MODE_PACKING_1PPB_DIFFERENCE;
        ctx.current_frame=ctx.error=phases=0;flush_failure=-1;
        ctx.cycle_frames=bands ? 43 : (scenario==3 ? 44 : 38);
        papers3_timing.binaryRows=papers3_timing.totalRows=0;
        int expected_binary=0;
        uint8_t codes[]={0,15,240,clean ? 254 : 255};
        for(int y=0;y<height;y++){
            for(int x=0;x<width;x++)
                diff[y][x]=codes[((x/4+y+scenario)>>(2*(x%4)))&3];
            if(y%4==1) diff[y][0]=0x7b;
            else if(y%4==2) diff[y][width-1]=clean ? 255 : 254;
            else if(dirty[y]) ++expected_binary;
        }
        lcd_do_update(&ctx);
        assert(!ctx.error && phases==ctx.cycle_frames && active==-1);
        assert(papers3_timing.binaryRows==(unsigned)expected_binary && papers3_timing.totalRows==height);
    }
    puts("PASS: normal, paired bands, clean FE / real FF, history, grayscale fallback, masked binary and gray rows, dummy bytes, 2 immutable DMA chains, VSYNC failure cleanup");
}
